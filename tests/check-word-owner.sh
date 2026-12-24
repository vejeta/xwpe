#!/bin/sh
# check-word-owner.sh -- one owner of what a character of a word is.
#
# wpe_word_at (we_rowfind.c) says it for the word keys, Mark Word, the double
# click and Whole Words of Find: a letter of any script is a letter.  A test of
# one byte (isalnum, isalpha, iswalnum, isalnum1 ...) takes half of an "n" with
# a tilde for a blank, and a key then deletes a part of the user's word.
#
# So every such test in the editor's sources is named in tests/word-owner.allow
# with its count and what it reads instead of a word of a text: a name of a
# programming language, a keyword, a drive letter.
#
#   check-word-owner.sh [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}
ALLOW=$HERE/word-owner.allow
WORK=$(mktemp -d "${TMPDIR:-/tmp}/word-owner.XXXXXX") || exit 1
trap 'rm -rf "$WORK"' EXIT

# scan DIR: "file count" for every source of DIR that tests a byte.
scan() {
  for f in "$1"/we_*.c "$1"/we_*.h "$1"/edit.h; do
    [ -f "$f" ] || continue
    awk -v name="$(basename "$f")" '
      { line = $0
        while (match(line, /(^|[^A-Za-z0-9_])(isw?alnum1?|isw?alpha1?)[ \t]*\(/)) {
          n++
          line = substr(line, RSTART + RLENGTH)
        } }
      END { if (n) print name, n }' "$f"
  done
}

# judge DIR ALLOWFILE: 0 when every file has the count the list says.
judge() {
  scan "$1" > "$WORK/found"
  awk '
    FNR == NR { if ($0 !~ /^[ \t]*(#|$)/) { want[$1] = $2; if (NF < 3) { print "no reason given: " $1; bad = 1 } } next }
    { seen[$1] = 1
      if (!($1 in want)) { print $1 ": " $2 " test(s) of one byte for a letter; a word of a text is read by wpe_word_at"; bad = 1 }
      else if ($2 > want[$1]) { print $1 ": " $2 " tests of one byte for a letter, " want[$1] " allowed"; bad = 1 }
      else if ($2 < want[$1]) { print $1 ": " $2 " tests left, " want[$1] " in the list: lower it"; bad = 1 } }
    END { for (f in want) if (!(f in seen)) { print f ": none left, take it off the list"; bad = 1 }
          exit bad }' "$2" "$WORK/found"
}

# The scanner finds what it is for, and only that.
mkdir "$WORK/c"
cat > "$WORK/c/we_one.c" <<'EOF'
int f(int c) { return isalnum(c) || iswalpha (c); }
int g(int c) { return isalnum1(c); }
EOF
echo 'int h(int c) { return my_isalnum(c) + isalnums + isdigit(c); }' > "$WORK/c/we_two.c"
echo 'we_one.c 3 a name of a language' > "$WORK/right"
echo 'we_one.c 2 a name of a language' > "$WORK/more"
echo 'we_one.c 4 a name of a language' > "$WORK/less"
echo 'we_one.c 3' > "$WORK/noreason"
: > "$WORK/empty"
judge "$WORK/c" "$WORK/right" > /dev/null || { echo "check-word-owner: SELFTEST a clean tree is reported"; exit 1; }
for l in more less noreason empty; do
  if judge "$WORK/c" "$WORK/$l" > /dev/null; then
    echo "check-word-owner: SELFTEST blind to the list '$l'"
    exit 1
  fi
done
[ "$1" = "--selftest" ] && { echo "check-word-owner selftest: ok"; exit 0; }

if judge "$SRCDIR" "$ALLOW"; then
  echo "check-word-owner: ok"
  exit 0
fi
echo "check-word-owner: FAIL"
exit 1
