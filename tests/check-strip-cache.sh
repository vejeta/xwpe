#!/bin/sh
# check-strip-cache.sh -- tests/strip-cache.sh blanks a source once and says the same as blank_c.
#
#   check-strip-cache.sh
#
# The checks that read the whole tree ask tests/strip-cache.sh for a source with its
# comments blanked, so that each file is read character by character once for every
# check of a run and not once for every ask (a system whose awk is slow for each
# character took more than a check is given).  What it must keep:
#
#  1. The text is what blank_c makes of the file, in each mode, line for line.
#  2. A second ask for the same file and mode runs no awk: counted by a stand-in
#     awk on the PATH, never by a clock.  A file with other bytes is its own entry.
#  3. Eight asks at once for one file all read the same text and leave one entry
#     and no half-written one (make -j runs checks side by side).
#  4. A script that is run alone, with no XWPE_STRIP_CACHE, keeps its entries in its
#     work folder and makes none anywhere else.
#  5. Canary: a copy of the helper that never reuses an entry fails row 2.
#
# Exit: 0 clean, 1 a row failed.

HERE=$(dirname "$0")
BAD=1
. "$HERE/workdir.sh"
work_dir strip-cache $BAD
FAILED=0

fail() {
  echo "FAIL: $*"
  FAILED=1
}

REAL_AWK=$(command -v awk)
BLANK_C=$(cat "$HERE/blank-c.awk")
CACHE=$WORK/cache
mkdir -p "$WORK/bin" "$WORK/own"

# A stand-in awk that says it ran, then is the real one.
cat > "$WORK/bin/awk" <<EOF
#!/bin/sh
echo run >> "$WORK/awk.count"
exec "$REAL_AWK" "\$@"
EOF
chmod +x "$WORK/bin/awk"

cat > "$WORK/a.c" <<'EOF'
/* a comment
   over two lines */
int main(void) { /* x */ return puts("a /* not */ b"); } // end
char c = '"'; const char *s = "it's // not a comment";
EOF
cat > "$WORK/b.c" <<'EOF'
int other(void) { return 0; /* different bytes */ }
EOF

counted() {
  if [ -f "$WORK/awk.count" ]; then wc -l < "$WORK/awk.count" | tr -d ' '; else echo 0; fi
}

# Row 1: the text, in each mode.
for mode in 0 1 2; do
  want=$("$REAL_AWK" "$BLANK_C"' BEGIN { blank_incom = 0 } { print blank_c($0, mode) }' mode="$mode" "$WORK/a.c")
  got=$(XWPE_STRIP_CACHE=$CACHE; export XWPE_STRIP_CACHE; . "$HERE/strip-cache.sh"; strip_cached "$mode" "$WORK/a.c")
  [ "$got" = "$want" ] || fail "row 1: mode $mode of a.c is not what blank_c makes of it"
done

# Row 2: a second ask runs nothing; other bytes are another entry.
ask() {
  (XWPE_STRIP_CACHE=$1; export XWPE_STRIP_CACHE; PATH=$WORK/bin:$PATH; export PATH
   . "${2:-$HERE/strip-cache.sh}"; strip_cached "$3" "$4")
}
rm -rf "$CACHE" "$WORK/awk.count"
ask "$CACHE" "" 1 "$WORK/a.c" > "$WORK/first.txt"
first=$(counted)
ask "$CACHE" "" 1 "$WORK/a.c" > "$WORK/second.txt"
[ "$(counted)" = "$first" ] || fail "row 2: a second ask for the same file and mode ran awk again"
cmp -s "$WORK/first.txt" "$WORK/second.txt" || fail "row 2: the second ask said something else"
ask "$CACHE" "" 2 "$WORK/a.c" > /dev/null
[ "$(counted)" -gt "$first" ] || fail "row 2: another mode was answered from the entry of the first"
before=$(counted)
ask "$CACHE" "" 1 "$WORK/b.c" > /dev/null
[ "$(counted)" -gt "$before" ] || fail "row 2: a file with other bytes was answered from another file's entry"

# Row 3: eight asks at once.
rm -rf "$CACHE"
for n in 1 2 3 4 5 6 7 8; do
  ask "$CACHE" "" 1 "$WORK/a.c" > "$WORK/par$n.txt" &
done
wait
for n in 2 3 4 5 6 7 8; do
  cmp -s "$WORK/par1.txt" "$WORK/par$n.txt" || fail "row 3: ask $n at once said something else"
done
cmp -s "$WORK/par1.txt" "$WORK/first.txt" || fail "row 3: asks at once differ from a single ask"
entries=$(ls "$CACHE" | wc -l | tr -d ' ')
[ "$entries" = 1 ] || fail "row 3: $entries files left in the cache after eight asks for one file: $(ls "$CACHE" | tr '\n' ' ')"

# Row 4: alone, the entries are in the work folder.
(unset XWPE_STRIP_CACHE; WORK=$WORK/own; export WORK; . "$HERE/strip-cache.sh"; strip_cached 1 "$WORK/../a.c" > /dev/null 2>&1; strip_cached 1 "$WORK/a.c" > /dev/null 2>&1)
[ -d "$WORK/own/strip-cache" ] || fail "row 4: a script run alone made no cache of its own"

# Row 5: the canary, a helper that never reuses an entry.
sed 's/if \[ ! -f "\$STRIP_PATH" \]; then/if true; then/' "$HERE/strip-cache.sh" > "$WORK/never.sh"
if cmp -s "$WORK/never.sh" "$HERE/strip-cache.sh"; then
  fail "row 5: the canary could not be made from the helper (its test of an entry changed)"
else
  rm -rf "$CACHE" "$WORK/awk.count"
  ask "$CACHE" "$WORK/never.sh" 1 "$WORK/a.c" > /dev/null
  one=$(counted)
  ask "$CACHE" "$WORK/never.sh" 1 "$WORK/a.c" > /dev/null
  if [ "$(counted)" = "$one" ]; then
    fail "row 5: a helper that never reuses an entry was not named by row 2 (the row is blind)"
  fi
fi

if [ "$FAILED" -eq 0 ]; then
  echo "check-strip-cache: ok (5 rows)"
  exit 0
fi
exit $BAD
