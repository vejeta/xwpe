#!/bin/sh
# check-symbols-languages.sh -- every language the editor highlights has a
# line in the symbols table, and the scan names no language.
#
# The scan of a file's symbols (we_symbols.c) reads what it knows of a
# language from the language's syntax rule, so a language added to
# syntax_def needs no change in the editor.  Two things keep that true.
#
#  F2  Every group of the shipped syntax_def has one line in
#      tests/symbols/languages.tsv, and every line has a group.  The groups
#      are the ones the editor's own loader reads (a text search of the file
#      would count the Fortran operator lines as groups).  tests/test_symbols
#      does the reading and the comparing; this script runs it on the real
#      files and then on two planted ones, which it must refuse by name: a
#      syntax_def with a group no line names, and a table with a line no
#      group has.
#
#  F4  The scan holds no language and no file name.  The object of
#      we_symbols.c imports no lookup of the extension table or of a window's
#      file name and no string comparison of its own (words are compared by
#      one helper that takes the rule's case), and the source has no string
#      that starts with a dot.  Each rule is shown on a planted object or
#      file that it must name.
#
#   check-symbols-languages.sh [--srcdir DIR] [--test PROGRAM] [--object FILE]
#
# Environment (set by `make check`): srcdir.
# Exit: 0 clean, 1 a rule is broken or blind, 77 no usable nm.

SRCDIR=${srcdir:-.}
TESTPROG=
OBJECT=
HERE=$(dirname "$0")
BAD=1
SKIP=77
NMTOOL=${NM:-nm}

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift 2 ;;
    --test) TESTPROG=$2; shift 2 ;;
    --object) OBJECT=$2; shift 2 ;;
    *) echo "check-symbols-languages: unknown argument $1" >&2; exit 2 ;;
  esac
done
[ -n "$TESTPROG" ] || TESTPROG=./test_symbols
[ -n "$OBJECT" ] || OBJECT=we_symbols.o

. "$HERE/objsyms.sh"
. "$HERE/workdir.sh"
. "$HERE/compiler.sh"
work_dir symbols-languages $BAD

problem() { echo "$*" >> "$WORK/problems"; }
: > "$WORK/problems"

SYNTAX=$SRCDIR/syntax_def
TSV=$SRCDIR/tests/symbols/languages.tsv
SOURCE=$SRCDIR/we_symbols.c

# What a name in an object's imports must not be: a lookup of the extension
# table, a file name helper of a window, or a string comparison.  Reading the
# list as one egrep pattern per word keeps each rule easy to extend.
F4_IMPORTS='^(WpeSyntaxDef|e_add_synt_tl|e_set_synt_tl|e_ext_of|e_getfilename|e_basename|strcmp|strncmp|strcasecmp|strncasecmp|strcoll|strstr|strcasestr|fnmatch)$'

# --- F2: the table against the groups -------------------------------------

if [ ! -x "$TESTPROG" ]; then
  problem "F2: $TESTPROG was not built (make check builds it)"
else
  XWPE_LIB=$SRCDIR "$TESTPROG" LANGUAGES "$TSV" "$SRCDIR" > "$WORK/f2.out" 2>&1 ||
    { problem "F2: the table does not match the groups of $SYNTAX"; cat "$WORK/f2.out" >> "$WORK/problems"; }

  # Canary 1: a group no line names, added at the end of a copy of the file:
  # one extension, one reserved word, no long operator, and the rule's
  # characters as the file's other groups spell them.
  mkdir "$WORK/lib" || exit $BAD
  cp "$SYNTAX" "$WORK/lib/syntax_def" || exit $BAD
  cat >> "$WORK/lib/syntax_def" <<'EOF'

.plantedext
1
word
0
~^()[]{}<>+-/*%=|&!.?:,; /* */ // NULL "'#\\  -1 -1 1000
EOF
  "$TESTPROG" LANGUAGES "$TSV" "$WORK/lib" > "$WORK/f2.planted-group" 2>&1
  if [ $? -eq 0 ]; then
    problem "F2 canary: a group with no line was not refused (the check is blind)"
  elif ! grep -q 'plantedext' "$WORK/f2.planted-group"; then
    problem "F2 canary: the refusal of a group with no line does not name it"
  fi

  # Canary 2: a line no group has.
  { cat "$TSV"; echo ".planted-line|c.src|MAXN||"; } > "$WORK/tsv.planted"
  cp "$SRCDIR"/tests/symbols/*.src "$WORK/" 2>/dev/null
  "$TESTPROG" LANGUAGES "$WORK/tsv.planted" "$SRCDIR" > "$WORK/f2.planted-line" 2>&1
  if [ $? -eq 0 ]; then
    problem "F2 canary: a line with no group was not refused (the check is blind)"
  elif ! grep -q 'planted-line' "$WORK/f2.planted-line"; then
    problem "F2 canary: the refusal of a line with no group does not name it"
  fi
fi

# --- F4: the scan names no language ---------------------------------------

# check_imports: read `nm -u` output, print each import the scan must not have.
check_imports() {
  nm_undefined_names | sed 's/@.*//' | grep -E "$F4_IMPORTS"
}

# check_literals FILE: print each string literal of FILE that starts with a dot.
check_literals() {
  grep -nE '"\.[A-Za-z0-9]' "$1"
}

if command -v "$NMTOOL" >/dev/null 2>&1; then
  if [ ! -f "$OBJECT" ]; then
    problem "F4: $OBJECT was not built"
  else
    "$NMTOOL" -u "$OBJECT" | check_imports > "$WORK/f4.imports"
    [ -s "$WORK/f4.imports" ] &&
      problem "F4: $OBJECT imports $(tr '\n' ' ' < "$WORK/f4.imports"): a lookup by language or a comparison of its own"
    # Blindness: the same filter must see a planted import and the object must
    # have been read at all (it imports its allocator).
    printf '                 U WpeSyntaxDef\n                 U strcmp\n' | check_imports > "$WORK/f4.canary"
    grep -qx WpeSyntaxDef "$WORK/f4.canary" && grep -qx strcmp "$WORK/f4.canary" ||
      problem "F4 canary: a planted WpeSyntaxDef or strcmp import is not named (the import filter is blind)"
    "$NMTOOL" -u "$OBJECT" | nm_undefined_names | grep -qx malloc ||
      problem "F4 canary: malloc is not among the imports of $OBJECT (wrong nm, or an object that was not read)"
  fi
else
  echo "check-symbols-languages: no nm ($NMTOOL), the import rule is skipped"
fi

if [ ! -f "$SOURCE" ]; then
  problem "F4: $SOURCE is missing"
else
  check_literals "$SOURCE" > "$WORK/f4.literals"
  [ -s "$WORK/f4.literals" ] &&
    problem "F4: $SOURCE holds a string that starts with a dot: $(tr '\n' ' ' < "$WORK/f4.literals")"
  printf 'static const char *x = ".c";\n' > "$WORK/planted.c"
  check_literals "$WORK/planted.c" | grep -q '"\.c"' ||
    problem "F4 canary: a planted \".c\" is not named (the literal rule is blind)"
fi

# --- F1: one owner, shown on a planted second importer --------------------

# check-one-owner.sh holds the rule (we_symbols.o alone asks the server for a
# file's outline); here it is shown to see a second importer by name.
test_cc_require
printf 'extern int e_lsp_file_symbols_ask(void);\nint planted(void) { return e_lsp_file_symbols_ask(); }\n' > "$WORK/planted_owner.c"
if test_cc -c -o "$WORK/we_planted.o" "$WORK/planted_owner.c" 2>/dev/null; then
  sh "$HERE/check-one-owner.sh" --srcdir "$SRCDIR" "$WORK/we_planted.o" > "$WORK/f1.out" 2>&1
  grep -q 'e_lsp_file_symbols_ask' "$WORK/f1.out" ||
    problem "F1 canary: a planted second importer of e_lsp_file_symbols_ask is not named by check-one-owner.sh"
else
  problem "F1 canary: the planted importer did not compile"
fi

if [ -s "$WORK/problems" ]; then
  echo "check-symbols-languages: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-symbols-languages: ok"
exit 0
