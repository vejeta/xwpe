#!/bin/sh
# check-test-seams.sh -- the seams a test arms through the environment have
# one owner.
#
# A test of the running editor asks for a fault or a crash through
# XWPE_TEST_FAULT and XWPE_TEST_CRASH, and the editor honours them only when
# the harness also sets XWPE_TEST_SEAMS=1.  One file (we_testseam.c) reads
# the three variables, with one strict parser and one table of fault names.
# A second reader is how a typo in a fault used to arm nothing, and how a
# stray variable in a user's shell once changed what the editor did.
#
#   check-test-seams.sh [--srcdir DIR] [--selftest]
#
# Rules:
#  1. A string literal that holds XWPE_TEST_FAULT, XWPE_TEST_CRASH or
#     XWPE_TEST_SEAMS occurs, in the product sources (*.c and *.h of the top
#     folder), only in we_testseam.c and we_testseam.h.  So does the bare
#     token (a stringified macro argument).  Adjacent literals are joined
#     first, so "XWPE_TEST_" "FAULT" is the same name.
#  2. A string literal that holds XWPE_TEST in any other product source is
#     counted per file against the baseline below, which is what remains to
#     be moved to the owner.  A count above the baseline fails, and a count
#     below it fails too until the baseline is lowered in the same change.
#     A new private test variable cannot be added outside the owner.
#  3. Each id of WPE_TEST_FAULTS (read from we_testseam.h, the script holds no
#     list of its own) is used as WPE_TEST_FAULT_<ID> in exactly one product
#     file besides the owner, and its name has a row under tests/: the name
#     followed by ":" and a digit or %d in a test file, or the quoted name in
#     a test file that builds its values with "%s:%d".  The two files of the
#     owner's own rows do not count.
#  4. wpe_test_crash_wanted is called from one function, e_t_test_crash_hook;
#     wpe_test_seams_begin from one per program, e_test_seams_start (the editor)
#     and face_test_seams_start (xwpe-contain); wpe_test_seams_begin_from
#     from none outside the owner (test programs are not product sources).
#  5. we_testseam.c does not call atoi, atol, atoll or sscanf, calls strtol
#     only with an end pointer, and calls getenv only inside
#     wpe_test_seams_begin.
#  6. Under tests/, the name XWPE_TEST_SEAMS occurs only in the files of the
#     harness and of the owner's own rows: no other row sets the guard for
#     itself.
#  7. The name XWPE_TEST_FAIL, the variable the steps a test makes fail used
#     to be read from, occurs in no product source at all (a string literal,
#     joined or split, or the bare token).  A step that fails is a row of
#     WPE_TEST_FAULTS, asked through wpe_test_fault_count, so a copy of the old
#     variable in a user's shell changes nothing.
#  8. In we_main.c the run's seams are begun before the read owner notes the
#     descriptors of the start.  That owner learns this system's pipes from the
#     probe it makes there, and a probe made before the seams are read keeps
#     this system's answer, so a seam that plays a system whose pipes differ
#     (read-probe-pipe-fails, read-pipe-ends-untold, read-no-pipe-identity)
#     would be armed too late to be heard.
#
# Comments are blanked, and literals are kept, because the rules are about
# literals.  Functions are found by brace depth, one line at a time.
#
# Canaries (--selftest, and always at the start of a run): an offender per
# rule and a clean use of each; a scanner that does not name every offender,
# or names a clean one, fails the script as blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-test-seams: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir test-seams $BAD

LC_ALL=C
export LC_ALL
# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$(dirname "$0")/blank-c.awk")

# Rule 2's baseline: the product files that still name an XWPE_TEST variable
# of their own, and how many times.  The passes that move them to the owner
# lower these to nothing.
BASELINE="we_ai_ui.c 2
we_ai_ws.c 3
we_dap_sync.c 1
we_testdump.c 1"

# The files that may hold XWPE_TEST_SEAMS under tests/ (rule 6).
GUARD_FILES="tests/gui_owner.py
tests/test_gui_owner.py
tests/test_test_seams.py
tests/x11/test_test_seams.py
tests/x11/test_palette_display.py
tests/test_testseam.c"

# scan FILE... - one line per fact about the product sources:
#   "file:line: rN function token"   an offender of rule 1, 4 or 5
#   "COUNT file n"                   rule 2's count for a file outside the owner
scan() {
  awk "$BLANK_C"'
    function note(rule, fn, tok) {
      print file ":" FNR ": " rule " " ((fn == "") ? "-" : fn) " " tok
    }
    # join(s) - s with adjacent string literals made one: "a" "b" -> "ab".
    function join(s) {
      while (match(s, /"[ \t]*"/)) s = substr(s, 1, RSTART - 1) substr(s, RSTART + RLENGTH)
      return s
    }
    # hits(s, re) - how many times re occurs in s, not overlapping.
    function hits(s, re,   n) {
      n = 0
      while (match(s, re)) { n++; s = substr(s, RSTART + RLENGTH) }
      return n
    }
    # funcname(seg) - the name before the last "(" of a definition head.
    function funcname(seg,   name) {
      if (!match(seg, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) return ""
      name = substr(seg, RSTART, RLENGTH)
      sub(/[ \t]*\($/, "", name)
      return name
    }
    function enter(line,   before, t, opens, closes) {
      if (depth == 0 && index(line, "{")) {
        before = line
        sub(/\{.*$/, "", before)
        head = head " " before
        curfn = funcname(head)
        head = ""
      }
      t = line; opens = gsub(/\{/, "", t)
      t = line; closes = gsub(/\}/, "", t)
      return depth + opens - closes
    }
    function leave(newdepth) {
      depth = newdepth
      if (depth <= 0) { depth = 0; curfn = "" }
    }
    function note_head(line) {
      if (depth != 0 || index(line, "{")) return
      head = head " " line
      if (index(line, ";")) head = ""
    }
    function in_owner() { return (base == "we_testseam.c" || base == "we_testseam.h") }
    # structure(s) - s with the contents of its literals dropped, for braces
    # and names.
    function structure(s) {
      gsub(/"([^"\\]|\\.)*"/, "\"\"", s)
      gsub(/\047([^\047\\]|\\.)*\047/, "\047\047", s)
      return s
    }
    # name_uses(line, structural) - rules 4 and 5 on one line.
    function name_uses(st,   t, n, parts, k, id) {
      if (!(index(st, "wpe_test_") || index(st, "atoi") || index(st, "atol") ||
            index(st, "sscanf") || index(st, "strto") || index(st, "getenv"))) return
      t = st
      gsub(/[^A-Za-z0-9_]+/, " ", t)
      n = split(t, parts, " ")
      for (k = 1; k <= n; k++) {
        id = parts[k]
        if (!in_owner()) {
          if (id == "wpe_test_crash_wanted" && curfn != "e_t_test_crash_hook") note("r4", curfn, id)
          if (id == "wpe_test_seams_begin" && curfn != "e_test_seams_start" && curfn != "face_test_seams_start") note("r4", curfn, id)
          if (id == "wpe_test_seams_begin_from") note("r4", curfn, id)
        } else if (base == "we_testseam.c") {
          if (id == "atoi" || id == "atol" || id == "atoll" || id == "sscanf") note("r5", curfn, id)
          if (id == "getenv" && curfn != "wpe_test_seams_begin") note("r5", curfn, "getenv-outside-begin")
        }
      }
      if (base == "we_testseam.c" && st ~ /strtoull?[ \t]*\([^,)]*,[ \t]*(NULL|0)[ \t]*[,)]/) note("r5", curfn, "strtol-without-an-end-pointer")
      if (base == "we_testseam.c" && st ~ /strtoll?[ \t]*\([^,)]*,[ \t]*(NULL|0)[ \t]*[,)]/) note("r5", curfn, "strtol-without-an-end-pointer")
    }
    # name_literals(kept, prev) - rules 1 and 2 on one line and the join of
    # it with the line before.
    function name_literals(kept, prev,   j, jp, j2, own, extra, oldown, oldextra) {
      j = join(kept); jp = join(prev); j2 = join(prev " " kept)
      own = hits(j, "XWPE_TEST_(FAULT|CRASH|SEAMS)")
      extra = hits(j2, "XWPE_TEST_(FAULT|CRASH|SEAMS)") - hits(jp, "XWPE_TEST_(FAULT|CRASH|SEAMS)") - own
      if (own > 0 || extra > 0) note("r1", curfn, "XWPE_TEST-variable")
      oldown = hits(j, "XWPE_TEST_FAIL")
      oldextra = hits(j2, "XWPE_TEST_FAIL") - hits(jp, "XWPE_TEST_FAIL") - oldown
      if (oldown > 0 || oldextra > 0) note("r7", curfn, "XWPE_TEST_FAIL")
      count += hits(j, "XWPE_TEST") + ((hits(j2, "XWPE_TEST") - hits(jp, "XWPE_TEST") - hits(j, "XWPE_TEST") > 0) ? 1 : 0)
    }
    function finish() {
      if (file == "" || in_owner()) return
      if (count > 0) print "COUNT " base " " count
    }
    FNR == 1 {
      finish()
      file = FILENAME; base = file; sub(/^.*\//, "", base)
      blank_incom = 0; depth = 0; head = ""; curfn = ""; prev = ""; count = 0
    }
    {
      kept = blank_c($0, 1)
      st = structure(kept)
      if (st ~ /^[ \t]*#/) {
        newdepth = depth
      } else {
        note_head(st)
        newdepth = enter(st)
      }
      if (!in_owner() && (index(kept, "XWPE_") || index(prev, "XWPE_"))) name_literals(kept, prev)
      prev = kept
      name_uses(st)
      leave(newdepth)
    }
    END { finish() }' "$@"
}

# used_ids FILE... - "file ID" for each WPE_TEST_FAULT_<ID> token in the code
# of the files (comments and literals do not count).
used_ids() {
  awk "$BLANK_C"'
    FNR == 1 { blank_incom = 0; base = FILENAME; sub(/^.*\//, "", base) }
    {
      line = blank_c($0, 0)
      if (!index(line, "WPE_TEST_FAULT_")) next
      gsub(/[^A-Za-z0-9_]+/, " ", line)
      n = split(line, parts, " ")
      for (k = 1; k <= n; k++)
        if (parts[k] ~ /^WPE_TEST_FAULT_[A-Z0-9_]+$/) print base " " substr(parts[k], 16)
    }' "$@"
}

# table_of HEADER - "ID name" for each row of WPE_TEST_FAULTS.
table_of() {
  awk '
    /^ X\([A-Z0-9_]+, "[a-z0-9-]+"/ {
      match($0, /^ X\([A-Z0-9_]+, "[a-z0-9-]+"/)
      row = substr($0, RSTART + 3, RLENGTH - 3)
      split(row, p, ", \"")
      sub(/"$/, "", p[2])
      print p[1] " " p[2]
    }' "$1"
}

# has_row NAME TESTFILE... - success when a test file holds a row for NAME.
has_row() {
  hr_name=$1
  shift
  [ $# -gt 0 ] || return 1
  grep -Eqs "[\"' ,]$hr_name:([0-9]|%d)" "$@" && return 0
  for hr_file in "$@"; do
    grep -qs '%s:%d' "$hr_file" && grep -qs "\"$hr_name\"" "$hr_file" && return 0
    # A C unit test arms bare words through tests/seam_arm.h, which adds ":1".
    grep -qs 'seam_arm\.h' "$hr_file" && grep -Eqs "[\"',]$hr_name[\",]" "$hr_file" && return 0
  done
  return 1
}

# rule3 HEADER USED TESTLIST - "r3 ID what" for each id that breaks rule 3.
# USED is used_ids' output, TESTLIST a file with one test file per line.
rule3() {
  r3_files=$(cat "$3")
  table_of "$1" | while read -r r3_id r3_name; do
    r3_n=$(awk -v id="$r3_id" '$2 == id { print $1 }' "$2" | sort -u | grep -vc -e '^we_testseam\.[ch]$')
    [ "$r3_n" -eq 1 ] || echo "r3 $r3_id used-in-$r3_n-files-wanted-1"
    # shellcheck disable=SC2086
    has_row "$r3_name" $r3_files || echo "r3 $r3_id no-row-for-$r3_name"
  done
}

# rule6 FILE... - "r6 file" for each file that holds the guard's name and is
# not one of the files allowed to.
rule6() {
  for r6_file in "$@"; do
    grep -qs 'XWPE_TEST_SEAMS' "$r6_file" || continue
    r6_rel=${r6_file#"$SRCDIR"/}
    printf '%s\n' "$GUARD_FILES" | grep -qx -e "$r6_rel" || echo "r6 $r6_rel"
  done
}

# rule8 FILE - "r8 what" when a run notes the descriptors it was started with
# before it begins the seams, or when one of the two calls is not there.
# Comments and literal contents are dropped first: the rule is about the calls.
rule8() {
  awk "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    {
      line = blank_c($0, 0)
      if (seams == 0 && line !~ /^static[ \t]/ && line ~ /e_test_seams_start[ \t]*\(/)
        seams = FNR
      if (note == 0 && line ~ /wpe_read_note_start[ \t]*\(/)
        note = FNR
    }
    END {
      if (seams == 0 || note == 0)
        print "r8 a-call-is-missing seams-at-" seams " note-at-" note
      else if (note < seams)
        print "r8 start-descriptors-noted-first seams-at-" seams " note-at-" note
    }' "$1"
}

# planted NAME CODE - the scan of CODE in a file called NAME.
planted() {
  mkdir -p "$WORK/plant"
  printf '%s\n' "$2" > "$WORK/plant/$1"
  scan "$WORK/plant/$1"
}

# canary FILE CODE EXPECT - EXPECT is a pattern a line of the scan must
# match, or none for code the scan must not name at all.
canary() {
  got=$(planted "$1" "$2")
  if [ "$3" = none ]; then
    if [ -n "$got" ]; then
      echo "canary $1: a use that is fine was named: $got"
      return 1
    fi
    return 0
  fi
  if ! printf '%s\n' "$got" | grep -Eq "$3"; then
    echo "canary $1: a planted offender was not found (wanted $3, got: $got)"
    return 1
  fi
  return 0
}

# plant_rule3 USEDTEXT TESTBODY - make a header, the used list and one test
# file under $WORK/r3 and print rule 3's findings.
plant_rule3() {
  rm -rf "$WORK/r3"
  mkdir -p "$WORK/r3"
  printf '%s\n' ' X(ALPHA, "alpha", 1, WPE_SEAM_ALWAYS, "a") \' ' X(BETA_ONE, "beta-one", 0, WPE_SEAM_ALWAYS, "b")' > "$WORK/r3/header"
  printf '%s\n' "$1" > "$WORK/r3/used"
  printf '%s\n' "$2" > "$WORK/r3/test_row.py"
  echo "$WORK/r3/test_row.py" > "$WORK/r3/list"
  rule3 "$WORK/r3/header" "$WORK/r3/used" "$WORK/r3/list"
}

# canary3 USEDTEXT TESTBODY EXPECT - as canary, for rule 3.
canary3() {
  got=$(plant_rule3 "$2" "$3")
  if [ "$4" = none ]; then
    if [ -n "$got" ]; then
      echo "canary3 $1: a clean table was named: $got"
      return 1
    fi
    return 0
  fi
  if ! printf '%s\n' "$got" | grep -Eq "$4"; then
    echo "canary3 $1: a planted offender was not found (wanted $4, got: $got)"
    return 1
  fi
  return 0
}

blind=0
# rule 1: a name in a literal, a macro argument, and a joined pair of literals
canary we_edit.c 'static void f(void) { getenv("XWPE_TEST_FAULT"); }' ' r1 f XWPE_TEST-variable' || blind=1
canary we_term.c '#define NAME "XWPE_TEST_CRASH"
static void f(void) { }' ' r1 - XWPE_TEST-variable' || blind=1
canary we_edit.c 'static void f(void) { getenv("XWPE_TEST_" "FAULT"); }' ' r1 f XWPE_TEST-variable' || blind=1
canary we_edit.c 'static void f(void) { getenv("XWPE_TEST_"
   "SEAMS"); }' ' r1 f XWPE_TEST-variable' || blind=1
canary we_edit.c '#define STR(x) #x
static const char *n = STR(XWPE_TEST_CRASH);' ' r1 - XWPE_TEST-variable' || blind=1
# rule 7: the old step variable, read, named in a macro, split in two literals
canary we_child.c 'static int f(void) { return getenv("XWPE_TEST_FAIL") != 0; }' ' r7 f XWPE_TEST_FAIL' || blind=1
canary we_fileop.c '#define FAIL_ENV "XWPE_TEST_FAIL"
static void f(void) { }' ' r7 - XWPE_TEST_FAIL' || blind=1
canary we_write.c 'static int f(void) { return getenv("XWPE_TEST_" "FAIL") != 0; }' ' r7 f XWPE_TEST_FAIL' || blind=1
canary we_write.c 'static int f(void) { return getenv("XWPE_TEST_"
   "FAIL") != 0; }' ' r7 f XWPE_TEST_FAIL' || blind=1
canary we_read.c '#define STR(x) #x
static const char *n = STR(XWPE_TEST_FAIL);' ' r7 - XWPE_TEST_FAIL' || blind=1
# rule 2: a private variable is counted, also when its name is split
canary we_new.c 'static void f(void) { getenv("XWPE_TEST_NEW"); }' 'COUNT we_new.c 1' || blind=1
canary we_new.c 'static void f(void) { getenv("XWPE_TEST_" "NEW"); getenv("XWPE_TEST" "_OTHER"); }' 'COUNT we_new.c 2' || blind=1
canary we_new.c 'static void f(void) { getenv("XWPE_" "TEST_NEW"); }' 'COUNT we_new.c 1' || blind=1
# rule 4: the crash, the begin and the begin_from outside their places
canary we_edit.c 'static void other(void) { if (wpe_test_crash_wanted()) return; }' ' r4 other wpe_test_crash_wanted' || blind=1
canary we_edit.c 'static int other(void) { return wpe_test_seams_begin("x"); }' ' r4 other wpe_test_seams_begin' || blind=1
canary we_edit.c 'static int other(void) { return wpe_test_seams_begin_from("x", 0, 0, 0); }' ' r4 other wpe_test_seams_begin_from' || blind=1
# rule 5: a private number reader, an end pointer left out, a second getenv
canary we_testseam.c 'static int f(const char *s) { return atoi(s); }' ' r5 f atoi' || blind=1
canary we_testseam.c 'static long f(const char *s) { return strtol(s, NULL, 10); }' ' r5 f strtol-without-an-end-pointer' || blind=1
canary we_testseam.c 'static long f(const char *s, char **e) { return strtol(s, 0, 10); }' ' r5 f strtol-without-an-end-pointer' || blind=1
canary we_testseam.c 'static const char *f(void) { return getenv("HOME"); }' ' r5 f getenv-outside-begin' || blind=1
canary we_testseam.c 'static int f(const char *s) { int n; sscanf(s, "%d", &n); return n; }' ' r5 f sscanf' || blind=1
# rule 3: an id used nowhere, an id used twice, a name with no row
canary3 unused 'we_x.c OTHER' 'x = "alpha:1" "beta-one:1"' 'r3 ALPHA used-in-0-files' || blind=1
canary3 twice 'we_x.c ALPHA
we_y.c ALPHA
we_x.c BETA_ONE' '"alpha:1" "beta-one:2"' 'r3 ALPHA used-in-2-files' || blind=1
canary3 norow 'we_x.c ALPHA
we_y.c BETA_ONE' 'x = "alpha:1"' 'r3 BETA_ONE no-row-for-beta-one' || blind=1
canary3 owner 'we_testseam.c ALPHA
we_x.c ALPHA
we_y.c BETA_ONE' 'x = "alpha:%d"
y = "beta-one:3"' none || blind=1
canary3 generic 'we_x.c ALPHA
we_y.c BETA_ONE' 'x = "alpha:%d"
y = "%s:%d" % ("beta-one", 3)' none || blind=1
canary3 quoted 'we_x.c ALPHA
we_y.c BETA_ONE' 'x = "alpha:1"
y = "beta-one"' 'r3 BETA_ONE no-row-for-beta-one' || blind=1
canary3 bare 'we_x.c ALPHA
we_y.c BETA_ONE' '#include "seam_arm.h"
 hooks_on("alpha,beta-one");' none || blind=1
canary3 barenoinclude 'we_x.c ALPHA
we_y.c BETA_ONE' ' hooks_on("alpha,beta-one");' 'r3 ALPHA no-row-for-alpha' || blind=1
canary3 list 'we_x.c ALPHA
we_y.c BETA_ONE' 'x = "alpha:1,beta-one:1"' none || blind=1
# rule 6: the guard's name in a row that is not allowed to hold it
mkdir -p "$WORK/r6/tests"
printf '%s\n' 'env = {"XWPE_TEST_SEAMS": "1"}' > "$WORK/r6/tests/test_other.py"
printf '%s\n' 'env = {"XWPE_TEST_SEAMS": "1"}' > "$WORK/r6/tests/gui_owner.py"
printf '%s\n' 'env = {"XWPE_TEST_FAULT": "1"}' > "$WORK/r6/tests/test_fine.py"
SRCDIR_REAL=$SRCDIR
SRCDIR=$WORK/r6
got=$(rule6 "$WORK/r6/tests/test_other.py" "$WORK/r6/tests/gui_owner.py" "$WORK/r6/tests/test_fine.py")
SRCDIR=$SRCDIR_REAL
if [ "$got" != "r6 tests/test_other.py" ]; then
  echo "canary r6: wanted only tests/test_other.py, got: $got"
  blind=1
fi
# rule 8: the start descriptors noted first, a run in the right order, and a
# file that lost one of the two calls
mkdir -p "$WORK/r8"
printf '%s\n' 'static int e_test_seams_start(const char *p) { return 0; }' \
  'int main(void) {' ' wpe_read_note_start();' ' return e_test_seams_start("wpe");' '}' \
  > "$WORK/r8/we_main.c"
got=$(rule8 "$WORK/r8/we_main.c")
if [ "$got" != "r8 start-descriptors-noted-first seams-at-4 note-at-3" ]; then
  echo "canary r8: wanted the noted-first finding, got: $got"
  blind=1
fi
printf '%s\n' 'static int e_test_seams_start(const char *p) { return 0; }' \
  'int main(void) {' ' if (e_test_seams_start("wpe") != 0) return 2;' \
  ' wpe_read_note_start();' ' return 0;' '}' > "$WORK/r8/we_main.c"
got=$(rule8 "$WORK/r8/we_main.c")
if [ -n "$got" ]; then
  echo "canary r8: a run in the right order was named: $got"
  blind=1
fi
printf '%s\n' 'int main(void) { wpe_read_note_start(); return 0; }' > "$WORK/r8/we_main.c"
got=$(rule8 "$WORK/r8/we_main.c")
case $got in
  'r8 a-call-is-missing'*) ;;
  *) echo "canary r8: wanted the missing-call finding, got: $got"; blind=1 ;;
esac
# clean uses: nothing named
canary we_edit.c 'void f(void) { /* XWPE_TEST_FAULT and XWPE_TEST_CRASH */ }' none || blind=1
canary we_edit.c 'void f(void) { int xwpe_test_fault = 0; wpe_test_fault_count(1); }' none || blind=1
canary we_child.c 'static int f(void) { return wpe_test_fault_count(WPE_TEST_FAULT_OPENPTY) != 0; }' none || blind=1
canary we_term.c 'static void e_t_test_crash_hook(void)
{
 if (wpe_test_crash_wanted())
  raise(11);
}' none || blind=1
canary we_main.c 'static int e_test_seams_start(const char *p)
{
 return wpe_test_seams_begin(p);
}' none || blind=1
canary we_contain_face.c 'static int face_test_seams_start(void)
{
 return wpe_test_seams_begin("xwpe-contain");
}' none || blind=1
canary we_contain_face.c 'int wpe_face_main(void)
{
 return wpe_test_seams_begin("xwpe-contain");
}' 'r4 wpe_face_main' || blind=1
canary we_testseam.c 'int wpe_test_seams_begin(const char *p)
{
 return use(getenv("XWPE_TEST_SEAMS"), getenv("XWPE_TEST_FAULT"));
}
static int g(const char *s, char **end) { return (int)strtol(s, end, 10); }' none || blind=1
canary we_testseam.h '#define SEAM_FAULT_VAR "XWPE_TEST_FAULT"' none || blind=1
if [ $blind -ne 0 ]; then
  echo "check-test-seams: the scanner is blind"
  exit $BAD
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-test-seams: canaries ok"
  exit 0
fi

files=$(ls "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null | grep -v -e '-protocol\.[ch]$')
if [ -z "$files" ]; then
  echo "check-test-seams: no sources under $SRCDIR" >&2
  exit $BAD
fi
if [ ! -f "$SRCDIR/we_testseam.c" ] || [ ! -f "$SRCDIR/we_testseam.h" ]; then
  echo "check-test-seams: the owner we_testseam.c is not under $SRCDIR" >&2
  exit $BAD
fi
status=0
# shellcheck disable=SC2086
found=$(scan $files)
offenders=$(printf '%s\n' "$found" | grep -v -e '^COUNT ' -e '^$')
if [ -n "$offenders" ]; then
  echo "check-test-seams: a test variable is read or a seam is called outside the owner:"
  printf '%s\n' "$offenders"
  status=1
fi
# Rule 2: the counts against the baseline, both ways.
printf '%s\n' "$found" | awk '/^COUNT / { sub(/^COUNT /, ""); print }' | sort > "$WORK/counts"
printf '%s\n' "$BASELINE" | sort > "$WORK/baseline"
if ! diff "$WORK/baseline" "$WORK/counts" > "$WORK/counts.diff"; then
  echo "check-test-seams: private test variables are not the baseline (file count; < is the baseline, > is now):"
  cat "$WORK/counts.diff"
  status=1
fi
# Rule 3 and 6 over the tests.
find "$SRCDIR/tests" -name .venv -prune -o -name __pycache__ -prune -o -type f \
  \( -name '*.py' -o -name '*.c' -o -name seam_arm.h \) -print | sort > "$WORK/tests.all"
grep -v -e '/test_testseam\.c$' -e '/test_test_seams\.py$' "$WORK/tests.all" > "$WORK/tests.rows"
# shellcheck disable=SC2086
used_ids $files > "$WORK/used"
found3=$(rule3 "$SRCDIR/we_testseam.h" "$WORK/used" "$WORK/tests.rows")
if [ -n "$found3" ]; then
  echo "check-test-seams: a fault has no seam, two seams or no row:"
  printf '%s\n' "$found3"
  status=1
fi
# shellcheck disable=SC2046
found6=$(rule6 $(cat "$WORK/tests.all"))
if [ -n "$found6" ]; then
  echo "check-test-seams: a row names the guard, which only the harness sets:"
  printf '%s\n' "$found6"
  status=1
fi
# Rule 8 over the start of a run.
if [ ! -f "$SRCDIR/we_main.c" ]; then
  echo "check-test-seams: the start of a run, we_main.c, is not under $SRCDIR" >&2
  exit $BAD
fi
found8=$(rule8 "$SRCDIR/we_main.c")
if [ -n "$found8" ]; then
  echo "check-test-seams: a run notes its start descriptors before its seams are begun:"
  printf '%s\n' "$found8"
  status=1
fi
if [ $status -eq 0 ]; then
  echo "check-test-seams: clean"
fi
exit $status
