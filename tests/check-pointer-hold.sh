#!/bin/sh
# check-pointer-hold.sh -- waiting for the pointer while a button is held has
# one owner.
#
# A loop that follows the pointer with a button down used to poll it with a
# call that never waited in the editor's fd loop (e_mshit, a bare fk_mouse):
# nothing the loop serves ran meanwhile, so the request to end the editor, a
# child's end and a reply waited for the release, and the loop spun.  The one
# owner of that wait is we_hold.c (e_hold_begin, e_hold_next, e_hold_end,
# e_hold_until_release): it sleeps in the loop through the display's
# fk_u_hold_wait and reads the pointer's level through fk_mouse, once a turn.
#
#   check-pointer-hold.sh [--allow FILE] [--srcdir DIR] [--nm NM] [--list]
#                         [--selftest] [OBJECT...]
#
# Scope: the top-level *.c, never tests/.  Comments and literals are blanked
# (tests/blank-c.awk).  A function starts at a line in column 0 that holds "("
# and does not end in ";".
#
#  a. e_mshit: a count per file in the allow file; the count may only fall.
#     The loops that still use it are moved by the passes that follow; a new
#     `while (e_mshit())` is a finding.
#  b. fk_mouse called: only from the functions the allow file names, with a
#     count that may only fall.  Default deny: a loop that reads the level
#     itself is a finding, and the owner's level read is the one in we_hold.c.
#  c. fk_x_mouse, fk_w_mouse, fk_t_mouse, WpeGpmMouse, XQueryPointer,
#     Gpm_GetSnapshot and Gpm_GetEvent: only in the file and the functions the
#     allow file names.
#  d. fk_mouse taken as a value: any use that is not a call, an assignment of
#     a display's function, or its declaration.
#  e. fk_u_hold_wait called anywhere but we_hold.c; assigned only by the
#     displays.
#  f. E_T_READ_POLL: a count in we_term.c that may only fall, to none when the
#     last loop that needs its pace has moved.
#  g. Second net, from `nm -u` of the editor's objects: an object that imports
#     fk_mouse, e_mshit or fk_u_hold_wait and is not listed in the allow file
#     is a finding, whatever macro built the name.
#
# The allow file, tests/pointer-hold.allow, has lines
#   mshit|file|count
#   call|file|function|count             fk_mouse called
#   backend|token|file|function|count
#   poll|file|count                      E_T_READ_POLL
#   import|symbol|object ...             the objects that may import it
# A line that matches nothing, or whose count is above what is found, is
# stale: the file shrinks as the loops move to the owner.
#
# Canaries (--selftest): each is a changed copy of a source file or a
# tiny object, and the check must report it.
#
# Environment (set by `make check`): NM, ONE_OWNER_OBJECTS, srcdir.
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(cd "$(dirname "$0")" && pwd)
BAD=1
ALLOW=
SELFTEST=0
LIST=0
NMTOOL=${NM:-nm}
OBJECTS=

. "$HERE/objsyms.sh"
. "$HERE/workdir.sh"

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --nm) shift; NMTOOL=$1 ;;
    --list) LIST=1 ;;
    --selftest) SELFTEST=1 ;;
    -*) echo "check-pointer-hold: unknown argument $1" >&2; exit $BAD ;;
    *) OBJECTS="$OBJECTS $1" ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/pointer-hold.allow
[ $SELFTEST -eq 1 ] || [ $LIST -eq 1 ] || [ -n "$OBJECTS" ] || OBJECTS=$ONE_OWNER_OBJECTS

work_dir pointer-hold $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# The display primitives of the pointer, which only a display's own file and
# the functions the allow file names may use.
BACKEND_TOKENS='fk_x_mouse fk_w_mouse fk_t_mouse WpeGpmMouse XQueryPointer Gpm_GetSnapshot Gpm_GetEvent'

# scan_files FILE... - the facts of the sources, one record a use, tab
# separated:
#   USE kind token file function count
# kind: mshit, call (fk_mouse called), value (fk_mouse not called), backend,
# holdcall (fk_u_hold_wait called), holdset (assigned), poll (E_T_READ_POLL).
scan_files() {
  awk -v backend="$BACKEND_TOKENS" "$BLANK_C"'
    BEGIN { n = split(backend, a, " "); for (i = 1; i <= n; i++) isb[a[i]] = 1 }
    FNR == 1 { blank_incom = 0; fn = ""; base = FILENAME; sub(/.*\//, "", base) }
    function header_name(l,   head, parts, k) {
      head = l
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }
    function note(kind, tok) { cnt[kind SUBSEP tok SUBSEP base SUBSEP fn]++ }
    function tokens(l,   rest, tok, after, before, pre) {
      rest = l; pre = ""
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
        tok = substr(rest, RSTART, RLENGTH)
        before = pre substr(rest, 1, RSTART - 1)
        after = substr(rest, RSTART + RLENGTH)
        pre = before tok
        rest = after
        if (before ~ /[0-9A-Za-z_]$/) continue
        if (tok == "e_mshit") note("mshit", tok)
        else if (tok == "E_T_READ_POLL") { if (base == "we_term.c" && l !~ /^#[ \t]*define/) note("poll", tok) }
        else if (tok == "fk_mouse") {
          if (after ~ /^[ \t]*\(/) note("call", tok)
          else if (after ~ /^[ \t]*=[^=]/ ) note("set", tok)
          else if (after ~ /^[ \t]*\)[ \t]*\(/ && before ~ /\*[ \t]*$/) note("decl", tok)
          else note("value", tok)
        }
        else if (tok == "fk_u_hold_wait") {
          if (after ~ /^[ \t]*\(/) note("holdcall", tok)
          else if (after ~ /^[ \t]*=[^=]/ ) note("holdset", tok)
          else if (after ~ /^[ \t]*\)[ \t]*\(/ || before ~ /\(\*[ \t]*$/) note("decl", tok)
          else note("holdvalue", tok)
        }
        else if (tok in isb) note("backend", tok)
      }
    }
    {
      l = blank_c($0, 0)
      if (l ~ /^[A-Za-z_]/ && l ~ /\(/ && l !~ /;[ \t]*$/ && l !~ /^(typedef|struct|union|enum|extern)[ \t]/)
        fn = header_name(l)
      saved_fn = fn
      # a declaration at column 0 belongs to no function
      if (l ~ /^[A-Za-z_]/ && l ~ /;[ \t]*$/) fn = "(file)"
      tokens(l)
      fn = saved_fn
    }
    END { for (k in cnt) { split(k, p, SUBSEP); printf "USE\t%s\t%s\t%s\t%s\t%d\n", p[1], p[2], p[3], p[4], cnt[k] } }
  ' "$@"
}

# facts DIR - the facts of every top-level source of DIR, into $WORK/facts.
facts() {
  set -- "$1"/*.c
  scan_files "$@" | sort > "$WORK/facts"
}

# allow_has KEY... - not used by name: the allow file is read by the checks.

# check_counts - the rules a, b, c, d, e, f against the facts and the allow file.
check_counts() {
  awk -F'|' -v facts="$WORK/facts" '
    BEGIN {
      while ((getline line < facts) > 0) {
        split(line, f, "\t")
        kind = f[2]; tok = f[3]; file = f[4]; fn = f[5]; n = f[6]
        found[kind, tok, file, fn] += n
        seen[kind, tok, file, fn] = 1
        perfile[kind, file] += n
      }
    }
    $1 == "mshit" { lim_file["mshit", $2] = $3; next }
    $1 == "call" { lim["call", "fk_mouse", $2, $3] = $4; next }
    $1 == "backend" { lim["backend", $2, $3, $4] = $5; next }
    $1 == "poll" { lim_file["poll", $2] = $3; next }
    END {
      for (key in found) {
        split(key, p, SUBSEP)
        kind = p[1]; tok = p[2]; file = p[3]; fn = p[4]
        if (kind == "mshit") continue
        if (kind == "poll") continue
        if (kind == "call" || kind == "backend") {
          if (!(key in lim)) { printf "%s %s used in %s:%s, which the allow file does not name (%d)\n", kind, tok, file, fn, found[key]; continue }
          if (found[key] > lim[key]) printf "%s %s used %d times in %s:%s, the allow file says %d\n", kind, tok, found[key], file, fn, lim[key]
          continue
        }
        if (kind == "value") { printf "fk_mouse taken as a value in %s:%s (%d)\n", file, fn, found[key]; continue }
        if (kind == "holdvalue") {
          if (file != "we_hold.c") printf "fk_u_hold_wait taken as a value in %s:%s\n", file, fn
          continue
        }
        if (kind == "holdcall") {
          if (file != "we_hold.c") printf "fk_u_hold_wait called in %s:%s, only we_hold.c waits\n", file, fn
          continue
        }
        if (kind == "set") {
          if (file !~ /^(we_xterm|we_wayland|we_term|WeXterm)\.c$/) printf "fk_mouse assigned in %s:%s, only a display does\n", file, fn
          continue
        }
        if (kind == "holdset") {
          if (file !~ /^(we_xterm|we_wayland|we_term|WeXterm)\.c$/) printf "fk_u_hold_wait assigned in %s:%s, only a display does\n", file, fn
        }
      }
      for (key in lim) {
        split(key, p, SUBSEP)
        if (!(key in found)) printf "stale allow line: %s %s %s:%s matches nothing\n", p[1], p[2], p[3], p[4]
        else if (found[key] < lim[key]) printf "stale allow line: %s %s %s:%s says %d, found %d: lower it\n", p[1], p[2], p[3], p[4], lim[key], found[key]
      }
      for (key in perfile) {
        split(key, p, SUBSEP)
        kind = p[1]; file = p[2]
        if (kind != "mshit" && kind != "poll") continue
        tok = (kind == "mshit") ? "e_mshit" : "E_T_READ_POLL"
        if (!((kind, file) in lim_file)) { printf "%s used %d times in %s, the allow file names none\n", tok, perfile[key], file; continue }
        if (perfile[key] > lim_file[kind, file]) printf "%s used %d times in %s, the allow file says %d\n", tok, perfile[key], file, lim_file[kind, file]
        else if (perfile[key] < lim_file[kind, file]) printf "stale allow line: %s in %s says %d, found %d: lower it\n", kind, file, lim_file[kind, file], perfile[key]
      }
      for (key in lim_file) {
        split(key, p, SUBSEP)
        if (!(key in perfile)) printf "stale allow line: %s in %s matches nothing\n", p[1], p[2]
      }
    }
  ' "$ALLOW" | sed 's/^/pointer-hold: /' >> "$WORK/problems"
}

# check_imports OBJECT... - rule g: who imports the owner-only symbols.
check_imports() {
  for sym in fk_mouse e_mshit fk_u_hold_wait; do
    allowed=" $(awk -F'|' -v s="$sym" '$1 == "import" && $2 == s { print $3 }' "$ALLOW" | tr '\n' ' ') "
    for obj in "$@"; do
      [ -f "$obj" ] || continue
      names=$("$NMTOOL" -u "$obj" 2>/dev/null | nm_undefined_names | tr '\n' ' ')
      case " $names " in
        *" $sym "*|*" _$sym "*)
          base=${obj##*/}
          case "$allowed" in
            *" $base "*) ;;
            *) problem "pointer-hold: $base imports $sym and is not in the allow file" ;;
          esac ;;
      esac
    done
  done
  # a listed object that no longer imports the symbol is stale
  awk -F'|' '$1 == "import" { print $2 "|" $3 }' "$ALLOW" | while IFS='|' read -r sym objs; do
    for want in $objs; do
      for obj in "$@"; do
        [ "${obj##*/}" = "$want" ] || continue
        names=$("$NMTOOL" -u "$obj" 2>/dev/null | nm_undefined_names | tr '\n' ' ')
        case " $names " in
          *" $sym "*|*" _$sym "*) ;;
          *) problem "pointer-hold: stale allow line: $want no longer imports $sym" ;;
        esac
      done
    done
  done
}

run_checks() {
  facts "$SRCDIR"
  [ -s "$WORK/facts" ] || problem "pointer-hold: the scan found nothing in $SRCDIR (a blind scanner)"
  check_counts
  [ -z "$OBJECTS" ] || check_imports $OBJECTS
}

if [ $LIST -eq 1 ]; then
  facts "$SRCDIR"
  awk -F'\t' '
    $2 == "mshit" { m[$4] += $6 }
    $2 == "call" { printf "call|%s|%s|%d\n", $4, $5, $6 }
    $2 == "backend" { printf "backend|%s|%s|%s|%d\n", $3, $4, $5, $6 }
    $2 == "poll" { p[$4] += $6 }
    END { for (f in m) printf "mshit|%s|%d\n", f, m[f]; for (f in p) printf "poll|%s|%d\n", f, p[f] }
  ' "$WORK/facts"
  exit 0
fi

# ---- canaries -------------------------------------------------------------

# canary NAME FILE EDIT - run the check on a copy of the sources where FILE
# has a line appended by EDIT; it must be reported.
canary_source() {
  name=$1; file=$2; addition=$3
  mkdir -p "$WORK/canary/$name"
  for f in "$SRCDIR"/*.c; do cp "$f" "$WORK/canary/$name/"; done
  printf '%s\n' "$addition" >> "$WORK/canary/$name/$file"
  facts "$WORK/canary/$name"
  mv "$WORK/problems" "$WORK/problems.main"
  : > "$WORK/problems"
  check_counts
  if [ -s "$WORK/problems" ]; then :; else
    echo "check-pointer-hold: canary $name was not reported" >> "$WORK/problems.main"
  fi
  mv "$WORK/problems.main" "$WORK/problems"
  rm -rf "$WORK/canary/$name"
}

selftest() {
  canary_source mshit-loop we_mouse.c 'static void canary_a(void) { while (e_mshit()) ; }'
  canary_source fk-mouse-loop we_prog.c 'static void canary_b(int *g) { for (;; fk_mouse(g)) ; }'
  canary_source fk-mouse-value we_prog.c 'static int (*canary_c)(int *) = fk_mouse;'
  canary_source hold-wait-call we_prog.c 'static void canary_d(void) { fk_u_hold_wait(10); }'
  canary_source backend-call we_prog.c 'static void canary_e(int *g) { fk_x_mouse(g); }'
  canary_source x11-level-read we_xterm.c 'static int canary_h(void) { return XQueryPointer(0, 0, 0, 0, 0, 0, 0, 0, 0); }'
  canary_source read-poll we_term.c 'static int canary_f(void) { return e_t_read_key(E_T_READ_POLL); }'
  # the object net: an object that builds the name with a macro
  mkdir -p "$WORK/canary/obj"
  printf '#define P(a, b) a##b\nint (*fk_mouse)(int *);\nvoid canary_g(int *g) { P(fk_, mouse)(g); }\n' > "$WORK/canary/obj/c.c"
  printf '#define P(a, b) a##b\nextern int (*fk_mouse)(int *);\nvoid canary_g(int *g) { P(fk_, mouse)(g); }\n' > "$WORK/canary/obj/c.c"
  if ${CC:-cc} -c -o "$WORK/canary/obj/c.o" "$WORK/canary/obj/c.c" 2>/dev/null; then
    mv "$WORK/problems" "$WORK/problems.main"
    : > "$WORK/problems"
    check_imports "$WORK/canary/obj/c.o"
    if [ ! -s "$WORK/problems" ]; then
      echo "check-pointer-hold: canary macro-built fk_mouse call was not reported" >> "$WORK/problems.main"
    fi
    mv "$WORK/problems.main" "$WORK/problems"
  else
    echo "check-pointer-hold: SKIP the object canary (no C compiler)"
  fi
}

if [ $SELFTEST -eq 1 ]; then
  facts "$SRCDIR"
  selftest
else
  run_checks
  selftest
fi

if [ -s "$WORK/problems" ]; then
  cat "$WORK/problems" >&2
  echo "check-pointer-hold: FAIL" >&2
  exit $BAD
fi
echo "check-pointer-hold: ok"
exit 0
