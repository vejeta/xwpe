#!/bin/sh
# check-cluster.sh -- what one character of a row is has one owner.
#
# A letter and the marks that follow it (an accent, a vowel sign) are one
# character to the user: one cell, one cursor step, one Delete.  The rule
# lives in we_utf8.h (the EUtf8Cluster functions and e_utf8_scalar_cols).
# Code that reads a row by code point, counts columns with wcwidth, tests
# UTF-8 lead or continuation bytes by hand, or does tab arithmetic of its own
# decides again what a character is, and one of those copies disagreeing is
# how a cursor ends up between a letter and its accent.  This script fails
# when a function outside the owner does any of that without being named in
# tests/cluster.allow, default-deny: a new function that does fails at once.
#
#   check-cluster.sh [--srcdir DIR] [--selftest] [--list]
#
# It reads every *.c and *.h of the top folder except we_utf8.h (the owner),
# the generated protocol files and config.h.  Tests are not scanned: a unit
# test computes its expectation with the same calls on purpose.  Comments,
# strings and character literals are blanked first.  The offences, by rule:
#   C1  a name the cluster rule retires: e_utf8_glyph_at, e_utf8_visual_step,
#       e_utf8_glyph_floor, e_put_wide_cell, e_t_cell_wchars;
#   C2  a call of wcwidth or wcswidth (the width of a code point comes from
#       e_utf8_scalar_cols), or of the C library's own decoder (mblen,
#       mbrlen, mbtowc, mbrtowc, mbstowcs, mbsrtowcs, mbsnrtowcs), which
#       counts code points by the locale instead;
#   C3  a read of a row by code point: e_utf8_seq_len, e_utf8_charlen,
#       e_utf8_char_before, e_utf8_to_codepoint, e_utf8_is_continuation,
#       e_utf8_scalar_is_valid, e_utf8_scalar_at, UTF8_IS_LEAD (ask
#       e_utf8_cluster_at or e_utf8_cluster_before instead, or say why the
#       site reads code points);
#   C4  a hand-written lead or continuation byte test (0xC0 against 0x80,
#       0xE0 against 0xC0 and the like);
#   C5  CELL_WIDE or CELL_WIDE_SPACER written, or WPE_CELL_CLUSTER_FIRST named,
#       outside the grid owner (we_grid.c, we_grid.h);
#   C6  column arithmetic with the tab width (% tabn, % f->ed->tabn, and the
#       next stop as (x / tabn + 1) * tabn), which
#       is the row walker's own (we_rowread.h, exempt as we_utf8.h is for the
#       rules above).
#   C7  a line of the allow file that no longer matches anything, or another
#       number of lines than ALLOW_MAX below.
#
# tests/cluster.allow, one line per function and rule:
#
#   RULE file:function  reason, and the pass that moves it
#
# The file only shrinks: ALLOW_MAX is the number of lines it has, exactly, so
# deleting a line also lowers it, a new line needs a reviewed change of this
# script, and a stale line is an error.
#
# Canaries (--selftest, and at the start of every run): a planted copy of the
# sources with one offence of each rule, a stale allow line, one line too
# many, one too few, and the legal lines (comment, string, the owner header);
# a scan that does not name every offence, or names a legal line, fails as
# blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
SELFTEST=0
LIST=0
BAD=1
# The number of lines tests/cluster.allow has.  Lower it when a line goes;
# raising it is a reviewed change of this script.
ALLOW_LIMIT=35
ALLOW_MAX=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    --list) LIST=1 ;;
    *) echo "check-cluster: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

BLANK_C=$(cat "$SRCDIR/tests/blank-c.awk")

# The awk program: prints "RULE<TAB>file<TAB>function<TAB>line<TAB>text" for
# every offence of the files it is given.
SCAN='
function track(code,   m, pre, fn) {
  if (macro_done) { func_now = "-"; macro_done = 0 }
  if (inmacro) { inmacro = (code ~ /\\[ \t]*$/); macro_done = !inmacro; return }
  if (code ~ /^[ \t]*#[ \t]*define[ \t]+[A-Za-z_]/) {
    m = code
    sub(/^[ \t]*#[ \t]*define[ \t]+/, "", m)
    match(m, /^[A-Za-z0-9_]+/)
    func_now = substr(m, 1, RLENGTH)
    inmacro = (code ~ /\\[ \t]*$/)
    macro_done = !inmacro
    return
  }
  if (code ~ /^[ \t]*#/) return
  if (code ~ /^[A-Za-z_]/ && code ~ /\(/ && code ~ /;[ \t]*$/) func_now = "-"
  if (code ~ /^[A-Za-z_]/ && code ~ /\(/ && code !~ /;[ \t]*$/ &&
      code !~ /^(if|while|for|switch|return|else|do|typedef)[ \t(]/) {
    pre = code
    sub(/\(.*/, "", pre)
    if (match(pre, /[A-Za-z_][A-Za-z0-9_]*[ \t]*$/)) {
      fn = substr(pre, RSTART, RLENGTH)
      gsub(/[ \t]/, "", fn)
      func_now = fn
    }
  }
}
function hit(rule, code) {
  gsub(/[ \t]+/, " ", code)
  printf "%s\t%s\t%s\t%d\t%s\n", rule, FILENAME, func_now, FNR, substr(code, 1, 70)
}
FNR == 1 { blank_incom = 0; inmacro = 0; macro_done = 0; func_now = "-" }
{
  code = blank_c($0, 2)
  track(code)
  if (code ~ /(^|[^A-Za-z0-9_])(e_utf8_glyph_at|e_utf8_visual_step|e_utf8_glyph_floor|e_put_wide_cell|e_t_cell_wchars)([^A-Za-z0-9_]|$)/)
    hit("C1", code)
  if (code ~ /(^|[^A-Za-z0-9_])(wcs?width|mbr?len|mbr?towc|mbs(n?r)?towcs)[ \t]*\(/)
    hit("C2", code)
  if (code ~ /(^|[^A-Za-z0-9_])(e_utf8_seq_len|e_utf8_charlen|e_utf8_char_before|e_utf8_to_codepoint|e_utf8_is_continuation|e_utf8_scalar_is_valid|e_utf8_scalar_at|UTF8_IS_LEAD)([^A-Za-z0-9_]|$)/)
    hit("C3", code)
  if (code ~ /&[ \t]*0[xX][cC]0[ \t]*\)[ \t]*[!=]=[ \t]*0[xX]80/ ||
      code ~ /&[ \t]*0[xX][eE]0[ \t]*\)[ \t]*[!=]=[ \t]*0[xX][cC]0/ ||
      code ~ /&[ \t]*0[xX][fF]0[ \t]*\)[ \t]*[!=]=[ \t]*0[xX][eE]0/ ||
      code ~ /&[ \t]*0[xX][fF]8[ \t]*\)[ \t]*[!=]=[ \t]*0[xX][fF]0/ ||
      code ~ /(>=|<)[ \t]*0[xX][cC]0([^0-9A-Za-z_]|$)/)
    hit("C4", code)
  if (FILENAME !~ /we_grid\.[ch]$/) {
    if (code ~ /(^|[^A-Za-z0-9_])CELL_WIDE(_SPACER)?([^A-Za-z0-9_]|$)/ &&
        (code ~ /\|=/ || code ~ /&=/ || code ~ /flags[ \t]*=[^=]/ || code ~ /e_pr_[a-z_]*\(/))
      hit("C5", code)
    if (code ~ /(^|[^A-Za-z0-9_])WPE_CELL_CLUSTER_FIRST([^A-Za-z0-9_]|$)/)
      hit("C5", code)
  }
  if (FILENAME !~ /we_rowread\.h$/ &&
      (code ~ /%[ \t]*[A-Za-z0-9_>.()-]*tabn/ ||
       code ~ /\/[ \t]*[A-Za-z0-9_>.()-]*tabn/))
    hit("C6", code)
}
'

# files FOLDER: every source the scan reads, one per line.
files() {
  for f in "$1"/*.c "$1"/*.h; do
    [ -f "$f" ] || continue
    case $f in
      */we_utf8.h|*-protocol.c|*-protocol.h|*/config.h) continue ;;
    esac
    printf '%s\n' "$f"
  done
}

# run_scan LIST: the offences of the files of LIST, one per line, the file
# name reduced to its base name.
run_scan() {
  awk "$BLANK_C$SCAN" $1 | awk -F '\t' 'BEGIN { OFS = "\t" } { n = split($2, p, "/"); $2 = p[n]; print }'
}

# judge ALLOWFILE FOUND: the offences not covered by a line of ALLOWFILE, a
# stale allow line, and a file with another number of lines than ALLOW_MAX
# (fewer lines leave a slot a new line could take unseen).
judge() {
  printf '%s\n' "$2" | awk -F '\t' -v allow="$1" -v max="$ALLOW_MAX" '
    BEGIN {
      while ((getline line < allow) > 0) {
        if (line ~ /^[ \t]*#/ || line ~ /^[ \t]*$/) continue
        split(line, f, " ")
        if (f[1] !~ /^C[1-6]$/ || f[2] !~ /^[^:]+:[^ ]+$/ || f[3] == "") {
          print "bad line in the allow file: " line; continue
        }
        na++; akey[f[1] " " f[2]] = 1; aline[f[1] " " f[2]] = line
      }
    }
    NF < 5 { next }
    {
      key = $1 " " $2 ":" $3
      if (key in akey) { used[key] = 1; next }
      print $1 ": " $2 ":" $4 " in " $3 ": " $5
    }
    END {
      for (k in akey) if (!(k in used)) print "stale allow line, delete it: " aline[k]
      if (na > max) print "the allow file has " na " lines, ALLOW_MAX is " max ": it only shrinks"
      if (na < max) print "the allow file has " na " lines, ALLOW_MAX is " max ": lower ALLOW_LIMIT to " na
    }'
}

# plant FOLDER: a copy of the scan's inputs with one offence of each rule and
# the legal lines the scan must leave alone.
plant() {
  mkdir -p "$1/tests"
  cp "$SRCDIR/tests/blank-c.awk" "$1/tests/"
  {
    printf '/* a comment names e_utf8_seq_len and wcwidth(c) and 0xC0 */\n'
    printf 'static int legal_string(void)\n{\n return puts("e_utf8_seq_len(s, n) wcwidth(c)");\n}\n'
    printf 'static int planted_c1(void)\n{\n return e_utf8_glyph_at(0, 0, 0, 0);\n}\n'
    printf 'static int planted_c2(int c)\n{\n return wcwidth(c);\n}\n'
    printf 'static int planted_c2_mb(const char *s)\n{\n return mbrtowc(0, s, 4, 0);\n}\n'
    printf 'static int planted_c3(const unsigned char *s)\n{\n return e_utf8_seq_len(s, 4);\n}\n'
    printf 'static int planted_scalar_c3(const unsigned char *s, int *cp)\n{\n return e_utf8_scalar_at(s, 4, cp);\n}\n'
    printf 'static int planted_c4(int c)\n{\n return (c & 0xC0) == 0x80;\n}\n'
    printf 'static int planted_c4_lead(int c)\n{\n return c >= 0xC0;\n}\n'
    printf 'static void planted_c5(int n)\n{\n schirm[n].flags |= CELL_WIDE;\n}\n'
    printf 'static int planted_c6(int j, int tabn)\n{\n return j %% tabn;\n}\n'
    printf 'static int planted_c6_stop(int x, int tabn)\n{\n return (x / tabn + 1) * tabn;\n}\n'
    printf 'static int legal_half_tab(int tabn)\n{\n return tabn / 2;\n}\n'
    printf '#define PLANTED_C3(s) \\\n  e_utf8_charlen(s)\n'
    printf 'static int legal_read(int c)\n{\n return c & 0xFF;\n}\n'
  } > "$1/we_planted.c"
  printf 'static int owner_only(const unsigned char *s)\n{\n return e_utf8_seq_len(s, 4) + wcwidth(0);\n}\n' > "$1/we_utf8.h"
  printf 'static int walker_only(int col, int tabn)\n{\n return tabn - col %% tabn;\n}\n' > "$1/we_rowread.h"
  {
    printf 'C3 we_planted.c:planted_c3  covered, so not named\n'
    printf 'C3 we_planted.c:no_such_function  stale\n'
  } > "$1/tests/cluster.allow"
}

selftest() {
  . "$(dirname "$0")/workdir.sh"
  work_dir cluster 1
  plant "$WORK"
  found=$(run_scan "$(files "$WORK")")
  printf '%s\n' "$found" > "$WORK/found.txt"
  missing=0
  for want in "C1	we_planted.c	planted_c1" "C2	we_planted.c	planted_c2" \
              "C3	we_planted.c	planted_c3" "C4	we_planted.c	planted_c4	" \
              "C4	we_planted.c	planted_c4_lead" "C5	we_planted.c	planted_c5" \
              "C6	we_planted.c	planted_c6	" "C6	we_planted.c	planted_c6_stop" \
              "C3	we_planted.c	PLANTED_C3" \
              "C2	we_planted.c	planted_c2_mb" "C3	we_planted.c	planted_scalar_c3"; do
    if ! grep -q -- "$want" "$WORK/found.txt"; then
      echo "check-cluster: SELFTEST FAILED, not named: $want"
      missing=1
    fi
  done
  for legal in legal_string legal_read legal_half_tab owner_only walker_only; do
    if grep -q -- "$legal" "$WORK/found.txt"; then
      echo "check-cluster: SELFTEST FAILED, a legal line was named: $legal"
      missing=1
    fi
  done
  ALLOW_MAX=1
  verdict=$(judge "$WORK/tests/cluster.allow" "$found")
  printf '%s\n' "$verdict" > "$WORK/verdict.txt"
  if grep -q planted_c3 "$WORK/verdict.txt"; then
    echo "check-cluster: SELFTEST FAILED, an allowed function was named"
    missing=1
  fi
  for want in "stale allow line, delete it: C3 we_planted.c:no_such_function" \
              "ALLOW_MAX is 1" "C2: we_planted.c"; do
    if ! grep -q -- "$want" "$WORK/verdict.txt"; then
      echo "check-cluster: SELFTEST FAILED, the verdict lacks: $want"
      missing=1
    fi
  done
  ALLOW_MAX=3
  verdict=$(judge "$WORK/tests/cluster.allow" "$found")
  printf '%s\n' "$verdict" > "$WORK/verdict-short.txt"
  if ! grep -q -- "lower ALLOW_LIMIT to 2" "$WORK/verdict-short.txt"; then
    echo "check-cluster: SELFTEST FAILED, a deleted line left a free slot unseen"
    cat "$WORK/verdict-short.txt"
    missing=1
  fi
  if [ $missing -ne 0 ]; then
    cat "$WORK/found.txt" "$WORK/verdict.txt"
    exit 1
  fi
  echo "check-cluster: selftest ok ($(wc -l < "$WORK/found.txt" | tr -d ' ') planted offences named)"
}

selftest
if [ $SELFTEST -eq 1 ]; then
  exit 0
fi

FOUND=$(run_scan "$(files "$SRCDIR")")
if [ $LIST -eq 1 ]; then
  printf '%s\n' "$FOUND" | awk -F '\t' 'NF >= 5 { k = $1 " " $2 ":" $3; if (!(k in s)) { s[k] = 1; print k "  reason" } }' | sort
  exit 0
fi
ALLOW_MAX=$ALLOW_LIMIT
OFFENDERS=$(judge "$SRCDIR/tests/cluster.allow" "$FOUND")
if [ -n "$OFFENDERS" ]; then
  echo "check-cluster: a character of a row is decided outside the cluster owner (we_utf8.h):"
  echo "$OFFENDERS"
  echo "ask e_utf8_cluster_at or e_utf8_cluster_before, or say why this site reads code points"
  exit 1
fi
echo "check-cluster: ok, the cluster rule is read through its owner"
