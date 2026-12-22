#!/bin/sh
# check-key-docs.sh -- a key a document names is a key of one of the styles.
#
# The key table (we_bindings.c) is what tools/keymap-texi prints with --dump.
# A document that names a key in a marked form, @kbd{...} in a Texinfo
# chapter or a backtick span in a Markdown page, must name a key that the
# Borland or the Modern style binds, or one the table cannot list and
# tests/check-key-docs.allow names with its reason.  A key that no style has
# is how a guide goes on promising Ctrl-Up for a page up after the key was
# never bound.
#
# Read: docs/chapters/*.texi except the three generated files, docs/xwpe.texi,
# README.md, BUILDING.md, HACKING*.md, ROADMAP.md, docs/*.md, docs/install/*.md.
# A name is compared as the table spells it: Page Up is PgUp, Delete is Del,
# Insert is Ins, ^X is Ctrl-X, and a letter after a prefix key is a capital
# (Alt-A a is Alt-A A).  A name with a Texinfo command inside it
# (Alt-@var{letter}) names a family and is not compared.  An Alt-letter that
# opens a menu, with or without the letter of an item of that menu, is read
# from docs/chapters/menus-generated.texi.
#
#   check-key-docs.sh [--srcdir DIR] [--self-test] [--list]
#
# The scanner proves itself first on a fixture: a key no style has, in each
# marked form, must be reported; a good name, an allowed name, a family and a
# menu chord must not be; a table that came out empty fails.  --self-test runs
# only that; --list prints every name found with its place.
#
# Environment (set by `make check`): KEYMAP_TEXI, srcdir.
# Exit: 0 clean, 1 an unknown key or a blind scanner, 77 the tool is not built.

SRCDIR=${srcdir:-.}
TOOL=${KEYMAP_TEXI:-./tools/keymap-texi}
SELFTEST_ONLY=0
LIST=0
BAD=1
SKIP=77

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --self-test) SELFTEST_ONLY=1 ;;
    --list) LIST=1 ;;
    *) echo "check-key-docs: unknown argument $1"; exit $BAD ;;
  esac
  shift
done

if [ ! -x "$TOOL" ]; then
  echo "check-key-docs: SKIP, $TOOL is not built"
  exit $SKIP
fi

. "$(dirname "$0")/workdir.sh"
work_dir keydocs $BAD

ALLOW=$SRCDIR/tests/check-key-docs.allow
MENUS=$SRCDIR/docs/chapters/menus-generated.texi

# The names of both styles, one per line, a range (Alt-1..9) written out.
"$TOOL" --dump borland > "$WORK/dump-b" || exit $BAD
"$TOOL" --dump modern > "$WORK/dump-m" || exit $BAD
cat "$WORK/dump-b" "$WORK/dump-m" | awk -F' [|] ' '
  BEGIN { for (i = 32; i < 127; i++) ord[sprintf("%c", i)] = i }
  { k = $3; if (k == "") next
    if (match(k, /\.\.[^ ]$/) && length(k) > 4) {
      first = substr(k, RSTART - 1, 1); last = substr(k, RSTART + 2, 1)
      stem = substr(k, 1, RSTART - 2)
      for (i = ord[first]; i <= ord[last]; i++) print stem sprintf("%c", i)
    } else print k }' | sort -u > "$WORK/valid"

# The allowed names, "name | reason" (comment lines start with #).
if [ -f "$ALLOW" ]; then
  grep -v '^[ 	]*#' "$ALLOW" | awk -F' [|] ' 'NF >= 2 && $1 != "" { print $1 }' | sort -u > "$WORK/allowed"
else
  : > "$WORK/allowed"
fi

# The menus: "Letter|item letter" for each item, and the menu letters.
if [ -f "$MENUS" ]; then
  awk '
    /^@subheading .* menu/ { name = $2; key = substr(name, 1, 1); if (name == "System") key = "#"; next }
    /^@item .*@tab @kbd[{][^}]*[}]/ && name != "" {
      line = $0; sub(/^@item [^@]*@tab @kbd[{]/, "", line); sub(/[}].*$/, "", line)
      if (length(line) == 1) print key "|" toupper(line)
    }
  ' "$MENUS" | sort -u > "$WORK/menuitems"
  awk -F'|' '{ print $1 }' "$WORK/menuitems" | sort -u > "$WORK/menukeys"
else
  : > "$WORK/menuitems"; : > "$WORK/menukeys"
fi

# names FILE...: "file:line:name" for each key name in a marked form.
names() {
  awk '
    function add(s) { print FILENAME ":" FNR ":" s }
    function pick(s,    t, rest, key, two) {
      t = s
      gsub(/^[ 	]+|[ 	]+$/, "", t)
      if (t ~ /@/) return
      if (t !~ /^((Ctrl|Alt|Shift|Sun|Cmd|Option)[- ][^ ]|F[0-9]+( |$)|\^[A-Za-z])/) return
      if (t ~ /^(Ctrl|Alt|Shift|Sun|Cmd|Option)-?$/) return
      add(t)
    }
    FILENAME ~ /[.]texi$/ {
      line = $0
      while (match(line, /@kbd\{[^{}]*\}/)) {
        pick(substr(line, RSTART + 5, RLENGTH - 6))
        line = substr(line, RSTART + RLENGTH)   # linear: one line of a page
      }
      next
    }
    {
      line = $0
      while (match(line, /`[^`]+`/)) {
        span = substr(line, RSTART + 1, RLENGTH - 2)
        line = substr(line, RSTART + RLENGTH)   # linear: one line of a page
        # the key at the front of the span: a key, then perhaps one character
        if (span ~ /^(Ctrl|Alt|Shift)-[^ ]+ [^ ]( |$)/) { split(span, w, " "); span = w[1] " " w[2] }
        else if (span ~ /^Sun [A-Z][a-z]+( |$)/) { split(span, w, " "); span = w[1] " " w[2] }
        else if (span ~ /^[^ ]+( |$)/) { split(span, w, " "); span = w[1] }
        pick(span)
      }
    }' "$@"
}

# help_names FILE: "file:line:name" for each key the help text lists in its
# key tables: a line that starts with Ctrl, Alt or Shift and has its key name
# before the first run of two blanks (Ctrl K  B, Alt F9, Ctrl Page Up, Ctrl
# right arrow).  The words are joined as the table spells them.  A line of
# prose has more than four words before its first double blank and is skipped.
help_names() {
  awk '
    function add(s) { print FILENAME ":" FNR ":" s }
    /^ +(Ctrl|Alt|Shift)[ -]/ {
      line = $0; sub(/^ +/, "", line)
      cut = index(line, "  ")
      if (cut > 0) {
        tail = substr(line, cut); sub(/^ +/, "", tail)   # linear: one line of the help
        line = substr(line, 1, cut - 1)
        # a chord is written with two blanks before its letter: Ctrl K  B
        if (line ~ /^(Ctrl|Alt) [KOGQA]$/ && tail ~ /^[A-Za-z0-9?,.]( |$)/) line = line " " substr(tail, 1, 1)
      }
      gsub(/[ \t]+$/, "", line)
      if (line ~ /[<>(+]/) next
      n = split(line, w, /[ -]+/)
      if (n < 2 || n > 4) next
      mods = ""; i = 1
      while (i <= n && (w[i] == "Ctrl" || w[i] == "Alt" || w[i] == "Shift")) { mods = mods w[i] "-"; i++ }
      if (i > n) next
      rest = w[i]
      for (j = i + 1; j <= n; j++) rest = rest " " w[j]
      if (rest == "right arrow") rest = "Right"
      else if (rest == "left arrow") rest = "Left"
      else if (rest == "up arrow") rest = "Up"
      else if (rest == "down arrow") rest = "Down"
      add(mods rest)
    }' "$@"
}

# Is NAME a key some style has?  Prints nothing when it is, else the name.
# Reads names on stdin as "place:name" and prints "place: name" for the unknown.
unknown() {
  awk -v VALID="$WORK/valid" -v ALLOWED="$WORK/allowed" -v MENUITEMS="$WORK/menuitems" -v MENUKEYS="$WORK/menukeys" '
    BEGIN {
      while ((getline l < VALID) > 0) valid[l] = 1
      while ((getline l < ALLOWED) > 0) allowed[l] = 1
      while ((getline l < MENUITEMS) > 0) item[l] = 1
      while ((getline l < MENUKEYS) > 0) menukey[l] = 1
    }
    function norm(k) {
      sub(/^\^/, "Ctrl-", k)
      gsub(/Page Up/, "PgUp", k); gsub(/Page Down/, "PgDn", k)
      sub(/-Delete$/, "-Del", k); sub(/-Insert$/, "-Ins", k); sub(/-Return$/, "-Enter", k)
      sub(/-Break$/, "-Brk", k)
      if (k ~ / [a-z]$/) k = substr(k, 1, length(k) - 1) toupper(substr(k, length(k)))
      return k
    }
    function known(k,    m, c) {
      if (k in valid || k in allowed) return 1
      if (k ~ /^Alt-[^ ]$/) { m = substr(k, 5, 1); if (m in menukey) return 1 }
      if (k ~ /^Alt-[^ ] [^ ]$/) {
        m = substr(k, 5, 1); c = substr(k, 7, 1)
        if ((m "|" c) in item) return 1
      }
      return 0
    }
    {
      i = match($0, /:[0-9]+:/)
      place = substr($0, 1, RSTART + RLENGTH - 2)
      name = substr($0, RSTART + RLENGTH)
      k = norm(name)
      if (!known(k)) print place ": " name
    }'
}

# The scanner on a fixture: one bad name in each marked form, and names that
# must pass.  A miss is a blind scanner.
self_test() {
  FX=$WORK/fixture
  mkdir -p "$FX"
  printf '%s\n' \
    '@kbd{Ctrl-F13} is no key.' \
    '@kbd{F1}, @kbd{Ctrl-Page Up}, @kbd{Alt-F S}, @kbd{Alt-A a}, @kbd{Alt-1}, @kbd{Alt-@var{letter}} are fine.' \
    '@kbd{Alt-F Z} is no item of the File menu.' \
    '@kbd{Ctrl-Zzz} is no key.' > "$FX/bad.texi"
  printf '%s\n' \
    'Press `Alt-Zq` or `F9`, then `Ctrl-U to undo`, or `^S`, and `Ctrl-Up`.' \
    'A `word` and `Alt-X Quit` and `Alt-Q ?` are not a finding when allowed.' > "$FX/bad.md"
  printf '%s\n' 'Alt-Q ? | the LSP menu, a row without a name' > "$WORK/allowed-fixture"
  names "$FX/bad.texi" "$FX/bad.md" > "$FX/found"
  cp "$WORK/allowed" "$WORK/allowed-real"
  cat "$WORK/allowed-real" "$WORK/allowed-fixture" | awk -F' [|] ' '{print $1}' | sort -u > "$WORK/allowed"
  unknown < "$FX/found" > "$FX/reported"
  cp "$WORK/allowed-real" "$WORK/allowed"
  fails=0
  for want in 'bad.texi:1: Ctrl-F13' 'bad.texi:3: Alt-F Z' 'bad.texi:4: Ctrl-Zzz' 'bad.md:1: Alt-Zq' 'bad.md:1: Ctrl-Up'; do
    if ! sed 's|^.*/||' "$FX/reported" | grep -qxF "$want"; then
      echo "check-key-docs: FAIL, canary: the scanner did not report \"$want\""
      fails=1
    fi
  done
  if [ "$(wc -l < "$FX/reported")" -ne 5 ]; then
    echo "check-key-docs: FAIL, canary: a name that is a key was reported:"
    cat "$FX/reported"
    fails=1
  fi
  printf '%s\n' \
    '          Ctrl up arrow' \
    '          Page Up             move the cursor one window up' \
    '          Ctrl Page Up' \
    '          Ctrl K  B      Set the beginning mark' \
    '          Ctrl K  Q      A chord of no style' \
    '          Alt F9' \
    '          Shift F4  Put all windows' \
    '     Alt-X - is realized by pressing <ESC> X.' > "$FX/help.txt"
  help_names "$FX/help.txt" > "$FX/help-found"
  unknown < "$FX/help-found" | sed 's|^.*/||' > "$FX/help-reported"
  if [ "$(cat "$FX/help-reported" | tr '\n' ',')" != "help.txt:1: Ctrl-Up,help.txt:5: Ctrl-K Q,help.txt:7: Shift-F4," ]; then
    echo "check-key-docs: FAIL, canary: the help text's key table was not read as it must be:"
    cat "$FX/help-reported"
    fails=1
  fi
  if ! grep -qx 'Ctrl-Shift-P' "$WORK/valid" || ! grep -qx 'F1' "$WORK/valid" || ! grep -qx 'Alt-5' "$WORK/valid"; then
    echo "check-key-docs: FAIL, canary: the table's names were not read"
    fails=1
  fi
  if ! grep -q '^F|S$' "$WORK/menuitems"; then
    echo "check-key-docs: FAIL, canary: the menus' letters were not read"
    fails=1
  fi
  return $fails
}

# menu_letters FILE...: "file:line: Alt-F D" for each "@item D -- Name" under a
# "@subsection ... menu (@kbd{Alt-F})" heading whose letter is no item of that
# menu in the generated menu table.
menu_letters() {
  awk -v MENUITEMS="$WORK/menuitems" '
    BEGIN { while ((getline l < MENUITEMS) > 0) item[l] = 1 }
    /^@subsection .*[Mm]enu \(@kbd[{]Alt-.[}]\)/ {
      key = $0; sub(/^.*@kbd[{]Alt-/, "", key); key = substr(key, 1, 1); next }
    /^@(sub)?section / { key = "" }
    /^@item [A-Z#] -- / && key != "" {
      c = substr($0, 7, 1)
      if (!((key "|" c) in item)) print FILENAME ":" FNR ": Alt-" key " " c " (" $0 ")"
    }' "$@"
}

# The menu-letter rule on the fixture: a letter that is no item of its menu.
menu_self_test() {
  printf '%s\n' \
    '@subsection File menu (@kbd{Alt-F})' \
    '@item S -- Save' \
    '@item Z -- Nothing' \
    '@subsection Debug menu (@kbd{Alt-D})' \
    '@item G -- Goto cursor' > "$WORK/fixture/menu.texi"
  menu_letters "$WORK/fixture/menu.texi" > "$WORK/fixture/menu-found"
  if [ "$(wc -l < "$WORK/fixture/menu-found")" -ne 2 ] || ! grep -q 'Alt-F Z' "$WORK/fixture/menu-found" \
     || ! grep -q 'Alt-D G' "$WORK/fixture/menu-found"; then
    echo "check-key-docs: FAIL, canary: the menu letters of a chapter were not checked:"
    cat "$WORK/fixture/menu-found"
    return 1
  fi
  return 0
}

# notes_missing CHANGES NOTES: each key of the list of keys the Modern style
# changed (the @item @kbd{KEY} rows of CHANGES) that the Keys entry of the
# release notes NOTES does not name.  The entry runs from the line "* Keys."
# to the next line that starts a bullet.  Delete is also read as Del.
notes_missing() {
  awk '
    FNR == NR && /^@item @kbd[{]/ { k = $0; sub(/^@item @kbd[{]/, "", k); sub(/[}].*$/, "", k); keys[++n] = k; next }
    FNR == NR { next }
    /^\* Keys[.]/ { in_keys = 1; next }
    /^\* / { in_keys = 0 }
    in_keys { text = text " " $0 }
    END {
      for (i = 1; i <= n; i++) {
        k = keys[i]; alt = k; sub(/Del$/, "Delete", alt)
        if (index(text, k " ") == 0 && index(text, k ",") == 0 && index(text, alt " ") == 0 && index(text, k "\n") == 0 && index(text, alt ",") == 0)
          print k
      }
    }' "$1" "$2"
}

# The rule on a fixture: a changed key the notes do not name is reported.
notes_self_test() {
  printf '%s\n' '@item @kbd{Ctrl-F13} @tab was @tab now' '@item @kbd{F2} @tab was @tab now' > "$WORK/fixture/changes.texi"
  printf '%s\n' '* Keys.  Notes.' '    - F2 was the file manager.' '' '* Other.' '  Ctrl-F13 here is not in the entry.' > "$WORK/fixture/notes"
  if [ "$(notes_missing "$WORK/fixture/changes.texi" "$WORK/fixture/notes")" != "Ctrl-F13" ]; then
    echo "check-key-docs: FAIL, canary: a changed key missing from the release notes was not reported"
    return 1
  fi
  return 0
}

self_test || exit $BAD
menu_self_test || exit $BAD
notes_self_test || exit $BAD
[ "$SELFTEST_ONLY" = 1 ] && { echo "check-key-docs: the self-test passed"; exit 0; }

FILES=
for f in "$SRCDIR"/docs/chapters/*.texi "$SRCDIR"/docs/xwpe.texi \
         "$SRCDIR"/README.md "$SRCDIR"/BUILDING.md "$SRCDIR"/HACKING*.md "$SRCDIR"/ROADMAP.md \
         "$SRCDIR"/docs/*.md "$SRCDIR"/docs/install/*.md; do
  case $f in
    */keys-generated.texi|*/keys-modern-changes.texi|*/menus-generated.texi) continue ;;
  esac
  [ -f "$f" ] && FILES="$FILES $f"
done
if [ -z "$FILES" ]; then
  echo "check-key-docs: FAIL, no document found under $SRCDIR"
  exit $BAD
fi
# shellcheck disable=SC2086
{
  names $FILES
  [ -f "$SRCDIR/help.xwpe_eng" ] && help_names "$SRCDIR/help.xwpe_eng"
} | sed "s|^$SRCDIR/||" > "$WORK/names"
if [ "$LIST" = 1 ]; then
  cat "$WORK/names"
  exit 0
fi
if [ ! -s "$WORK/names" ]; then
  echo "check-key-docs: FAIL, no key name found in any document"
  exit $BAD
fi
unknown < "$WORK/names" > "$WORK/unknown"
if [ -f "$SRCDIR/CHANGELOG" ] && [ -f "$SRCDIR/docs/chapters/keys-modern-changes.texi" ]; then
  notes_missing "$SRCDIR/docs/chapters/keys-modern-changes.texi" "$SRCDIR/CHANGELOG" > "$WORK/notes-missing"
  if [ -s "$WORK/notes-missing" ]; then
    echo "check-key-docs: FAIL, the release notes' Keys entry (CHANGELOG) does not name a key the Modern style changed:"
    cat "$WORK/notes-missing"
    exit $BAD
  fi
fi
menu_letters "$SRCDIR/docs/chapters/interface.texi" > "$WORK/menu-letters"
if [ -s "$WORK/menu-letters" ]; then
  echo "check-key-docs: FAIL, docs/chapters/interface.texi lists a menu item with a letter the menu does not have:"
  cat "$WORK/menu-letters"
  echo "The letters are those of docs/chapters/menus-generated.texi."
  exit $BAD
fi

# An allow line that names a key no document uses is stale.
stale=0
while IFS= read -r a; do
  [ -z "$a" ] && continue
  if ! awk -v A="$a" '{ n = $0; sub(/^[^:]*:[0-9]+:/, "", n); sub(/^\^/, "Ctrl-", n)
         gsub(/Page Up/, "PgUp", n); gsub(/Page Down/, "PgDn", n)
         sub(/-Delete$/, "-Del", n); sub(/-Insert$/, "-Ins", n); sub(/-Return$/, "-Enter", n)
         if (n ~ / [a-z]$/) n = substr(n, 1, length(n) - 1) toupper(substr(n, length(n)))
         if (n == A) found = 1 } END { exit !found }' "$WORK/names"; then
    echo "check-key-docs: FAIL, tests/check-key-docs.allow names \"$a\", which no document uses"
    stale=1
  fi
done < "$WORK/allowed"

if [ -s "$WORK/unknown" ]; then
  echo "check-key-docs: FAIL, a document names a key that neither style has:"
  cat "$WORK/unknown"
  echo "Fix the document, or name the key with its reason in tests/check-key-docs.allow."
  exit $BAD
fi
[ "$stale" = 0 ] || exit $BAD
echo "check-key-docs: OK, $(wc -l < "$WORK/names") key names read, all keys of a style"
exit 0
