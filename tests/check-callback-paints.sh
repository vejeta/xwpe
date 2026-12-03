#!/bin/sh
# check-callback-paints.sh -- code the editor runs on its own does not paint.
#
# A callback runs when a child ends, a descriptor is readable, a timer is
# due or an answer arrives, and the user may be in the middle of a drawn box
# at that moment.  Content a callback puts on the screen by itself lands on
# the box.  The one door is the paint owner (we_paint.c): a callback asks
# wpe_paint_request or wpe_paint_show with a replay, and the owner runs the
# replay when nothing is drawn over the screen.  This script fails the build
# when a function a callback can reach calls a primitive that draws, outside
# the door.
#
#   check-callback-paints.sh [--strict] [--list] [--allow FILE] [--srcdir DIR]
#                            [--selftest]
#
# The source is scanned (comments and the contents of literals blanked with
# tests/blank-c.awk, one function at a time), so a macro or a wrapper cannot
# hide a call.
#
#  Roots: every function whose address is taken, outside a call of it: given
#         as an argument (e_fd_watch, wpe_fd_add, wpe_timer_add, the *_set
#         hooks, the answer callbacks of the language client and of the
#         assistant), assigned, or stored in a table.  Nothing keeps a list
#         of registrations, so a new registration is a root the day it is
#         written.  The replay argument of wpe_paint_request and
#         wpe_paint_show is not a root: it is the door.  A function that is
#         called only from the key loop is exempted with a `root` line of
#         the allow file, with the reason.
#  Edges: a call by name, and a call through a member (x.m(), x->m(), or
#         (*x->m)()), which reaches every function stored under that member
#         name anywhere, in a designated initialiser or by an assignment
#         .m = / ->m = at run time.  The replay argument of the door is not
#         an edge.
#  Fails: a function a root reaches calls a primitive of PRIMS below.  The
#         message names the root, the chain and the line.
#
# The allow file (tests/callback-paints.allow), `|` separated:
#
#   site|file|function|primitive|count|pass|reason
#       the function is reached from a callback and calls the primitive
#       count times.  The count may only fall; a line that matches nothing
#       is an error, so the file shrinks as the sites move onto the owner.
#       The pass is the one that moves the site (M2 to M5), or `keep` for a
#       permanent exception with its reason.
#   root|function|reason
#       the function's address is taken but it is not a callback.
#
# --strict ignores every site line whose pass is not `keep` (the goal).
# --list prints what was found as allow-file lines to start from.
#
# What it cannot see: a pointer kept in a local and called later, and a
# positional initialiser (the member has no name, so the function is a root
# but not an edge under a member).  The run-time half of the same rule is the
# "paint stray" line of the owner's trace, which the box rows assert absent.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

STRICT=0
LIST=0
SELFTEST=0
ALLOW=
SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --strict) STRICT=1 ;;
    --list) LIST=1 ;;
    --selftest) SELFTEST=1 ;;
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-callback-paints: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/callback-paints.allow

. "$HERE/workdir.sh"
work_dir callback-paints $BAD

# The primitives that draw on the screen or flush it.
PRIMS='e_schirm e_rep_win_tree ini_repaint e_switch_window e_refresh_editor_bars e_repaint_desk e_ed_rahmen e_firstl e_pr_str e_pr_uul e_pr_line e_zlsplt e_std_rahmen e_open_view e_close_view e_edit e_close_window e_pr_char e_pt_col e_refresh e_u_refresh'
# The door: the first argument of these is a replay, not a callback.
DOOR='wpe_paint_request wpe_paint_show'
# Files that are the owner or a display: they draw by right.
NOT_SCANNED='we_paint.c we_layout.c we_term.c we_xterm.c WeXterm.c we_wayland.c we_xbackbuf.c we_grid.c we_render_cairo.c we_render_glyphs.c we_xcells.c'
# The menu tables: a function named there runs because the user chose its
# item, from the menu bar's key path, so its address there makes no callback.
MENU_FILES='we_menus.c'
# The desk's own hook that the owner calls, by name prefix.
HOOK_PREFIX=e_paint_

BLANK_C=$(cat "$HERE/blank-c.awk")

# source_files DIR - the files the scan reads: every we_*.c of DIR that is
# not the owner or a display.
source_files() {
  for f in "$1"/we_*.c; do
    b=${f##*/}
    case " $NOT_SCANNED " in
      *" $b "*) continue ;;
    esac
    echo "$f"
  done
}

# exempt_roots - the functions the allow file says are not callbacks.
exempt_roots() {
  awk -F'|' '$1 == "root" { printf "%s ", $2 }' "$1"
}

# scan FILES... - write the facts of the call graph, tab separated:
#   ROOT TAB function TAB file:line      a callback (address taken)
#   SITE TAB file TAB function TAB primitive TAB count TAB line TAB root TAB chain
#                                        a function a root reaches calls a primitive
# EXEMPT is the list of exempted roots, in the variable of that name.
scan() {
  awk -v prims="$PRIMS" -v door="$DOOR" -v exempt="$EXEMPT" \
      -v hook="$HOOK_PREFIX" -v menufiles="$MENU_FILES" "$BLANK_C"'
    BEGIN {
      n = split(prims, a, " "); for (i = 1; i <= n; i++) isprim[a[i]] = 1
      n = split(door, a, " "); for (i = 1; i <= n; i++) isdoor[a[i]] = 1
      n = split(exempt, a, " "); for (i = 1; i <= n; i++) isexempt[a[i]] = 1
      n = split(menufiles, a, " "); for (i = 1; i <= n; i++) menufile[a[i]] = 1
    }
    FNR == 1 { blank_incom = 0; depth = 0; mode = ""; pend = 0; cont = 0; door_next = 0; bfn = "" }

    # base_name - the file name without its folder.
    function base_name(path,   k, parts) {
      k = split(path, parts, "/")
      return parts[k]
    }

    # header_name - the function a header line defines.
    function header_name(l,   head, parts, k) {
      head = l
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }

    # is_header - a line from column 0 with a "(" that does not end a statement.
    function is_header(l) {
      return (l ~ /^[A-Za-z_]/ && l ~ /\(/ && l !~ /;[ \t]*$/ &&
              l !~ /^(typedef|struct|union|enum|extern)[ \t]/)
    }

    # add_edge - one edge of the graph, kept once.
    function add_edge(from, to) {
      if ((from SUBSEP to) in edge) return
      edge[from, to] = 1
      adjn[from]++
      adjv[from, adjn[from]] = to
    }

    # note_member_assign - the text before a token says it is stored under a
    # member: ".m = tok" or "->m = tok".
    function note_member_assign(before, tok,   m) {
      if (match(before, /(\.|->)[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*=[ \t]*&?[ \t]*$/)) {
        m = substr(before, RSTART, RLENGTH)
        sub(/^(\.|->)[ \t]*/, "", m)
        sub(/[ \t]*=[ \t]*&?[ \t]*$/, "", m)
        if (!((m SUBSEP tok) in memset)) {
          memset[m, tok] = 1
          memn[m]++
          memv[m, memn[m]] = tok
        }
      }
    }

    # note_prim - a call of a primitive from the current function.
    function note_prim(tok) {
      if (bfn == "" || skip_body) return
      here = base_name(FILENAME)
      if (!((bfn SUBSEP here SUBSEP tok) in pcount)) {
        pn[bfn]++
        pfile[bfn, pn[bfn]] = here
        pprim[bfn, pn[bfn]] = tok
        pline[bfn, here, tok] = FNR
      }
      pcount[bfn, here, tok]++
    }

    # scan_tokens - the identifiers of one line: calls, member calls, and
    # names that are not called (an address taken).
    function scan_tokens(l,   rest, before, tok, next_text, isdoorarg, off, pre) {
      rest = l; off = 0; pre = ""
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
        tok = substr(rest, RSTART, RLENGTH)
        before = pre substr(rest, 1, RSTART - 1)
        next_text = substr(rest, RSTART + RLENGTH)
        pre = before tok
        rest = next_text
        if (before ~ /[0-9]$/) continue
        isdoorarg = door_next; door_next = 0
        if (before ~ /(\.|->)[ \t]*$/) {
          if (bfn != "" && !skip_body && next_text ~ /^[ \t]*\)?[ \t]*\(/)
            memcall[bfn, tok] = 1
          continue
        }
        note_member_assign(before, tok)
        if (isdoorarg) continue
        if (next_text ~ /^[ \t]*\(/) {
          if (isdoor[tok]) door_next = 1
          if (tok in isprim) note_prim(tok)
          else if (bfn != "" && !skip_body && tok != bfn) add_edge(bfn, tok)
          continue
        }
        if (tok == "e_u_refresh") { note_prim(tok); continue }
        if (!(tok in addr) && !(base_name(FILENAME) in menufile)) addr[tok] = FILENAME ":" FNR
      }
    }

    {
      line = blank_c($0, 0)
      if (cont) { cont = ($0 ~ /\\[ \t]*$/); next }
      if (line ~ /^[ \t]*#/) { cont = ($0 ~ /\\[ \t]*$/); next }

      if (mode == "" && depth == 0) {
        if (is_header(line)) { fn = header_name(line); pend = 1 }
        else if (pend && line ~ /\)[ \t]*;[ \t]*$/) pend = 0
        else if (!pend && line ~ /(^|[^=!<>+*\/%&|^-])=([^=]|$)/) mode = "init"
      }
      if (mode == "" && pend && index(line, "{") > 0) {
        mode = "body"; bfn = fn; pend = 0
        skip_body = (bfn in isprim) || (substr(bfn, 1, length(hook)) == hook)
        if (!skip_body) { defs[bfn] = 1; deffile[bfn] = FILENAME }
      }

      if (mode == "body" || mode == "init") scan_tokens(line)

      o = gsub(/\{/, "{", line); c = gsub(/\}/, "}", line)
      depth += o - c
      if (depth < 0) depth = 0
      if (mode == "body" && depth == 0 && (o > 0 || c > 0)) { mode = ""; bfn = ""; skip_body = 0 }
      else if (mode == "init" && depth == 0 && line ~ /;[ \t]*$/) mode = ""
    }

    END {
      # Edges through members: a call of x->m() reaches whatever is stored
      # under m anywhere.
      for (key in memcall) {
        split(key, kp, SUBSEP)
        for (i = 1; i <= memn[kp[2]]; i++)
          if (memv[kp[2], i] in defs) add_edge(kp[1], memv[kp[2], i])
      }
      # The roots: a defined function whose address is taken.
      nq = 0
      for (name in addr) {
        if (!(name in defs) || (name in isprim)) continue
        printf "ROOT\t%s\t%s\n", name, addr[name]
        if (name in isexempt) continue
        queue[++nq] = name; root[name] = name; parent[name] = ""
      }
      head = 1
      while (head <= nq) {
        f = queue[head++]
        for (i = 1; i <= adjn[f]; i++) {
          g = adjv[f, i]
          if (g in root || !(g in defs)) continue
          root[g] = root[f]; parent[g] = f; queue[++nq] = g
        }
      }
      for (h = 1; h <= nq; h++) {
        f = queue[h]
        chain = f; p = parent[f]
        while (p != "") { chain = p " > " chain; p = parent[p] }
        for (i = 1; i <= pn[f]; i++)
          printf "SITE\t%s\t%s\t%s\t%d\t%d\t%s\t%s\n", pfile[f, i], f, pprim[f, i],
                 pcount[f, pfile[f, i], pprim[f, i]], pline[f, pfile[f, i], pprim[f, i]],
                 root[f], chain
      }
    }
  ' "$@"
}

# judge FACTS - compare the facts with the allow file.  Offences and stale
# lines are written to stdout, one per line, starting with a letter.
judge() {
  awk -F'\t' -v allow="$ALLOW" -v strict="$STRICT" '
    BEGIN {
      while ((getline line < allow) > 0) {
        if (line ~ /^[ \t]*(#|$)/) continue
        n = split(line, p, "|")
        if (p[1] == "site") {
          key = p[2] "|" p[3] "|" p[4]
          allowed[key] = p[5] + 0; apass[key] = p[6]; areason[key] = p[7]
          if (p[7] == "") print "A: no reason: " line
          if (strict + 0 && p[6] != "keep") strictbad[key] = 1
        } else if (p[1] == "root") {
          rootline[p[2]] = 1
          if (p[3] == "") print "A: no reason: " line
        } else print "A: unknown line: " line
      }
    }
    $1 == "ROOT" { isroot[$2] = 1; next }
    $1 == "SITE" {
      key = $2 "|" $3 "|" $4
      seen[key] = $5 + 0
      if (strict + 0 && !(key in strictbad) && (key in allowed)) { }
      if (!(key in allowed) || (strict + 0 && key in strictbad))
        print "V: " $7 " > " $8 ": " $2 ":" $6 " " $3 " calls " $4 " x" $5 " from a callback"
      else if ($5 + 0 > allowed[key])
        print "V: " $2 ":" $6 " " $3 " calls " $4 " x" $5 ", allowed " allowed[key] " (reached from " $7 ")"
      next
    }
    END {
      for (key in allowed)
        if (!(key in seen)) print "S: stale site line, matches nothing: " key
        else if (seen[key] < allowed[key]) print "S: " key " is down to " seen[key] ", allowed " allowed[key] ": lower the count"
      for (name in rootline)
        if (!(name in isroot)) print "S: stale root line, not a callback: " name
      nroot = 0
      for (name in isroot) nroot++
      if (nroot < 20) print "B: blind: only " nroot " callbacks found"
    }
  ' "$1"
}

# list_sites FACTS - the sites as allow lines.
list_sites() {
  awk -F'\t' '
    $1 == "SITE" { printf "site|%s|%s|%s|%d|M?|reached from %s\n", $2, $3, $4, $5, $7 }
  ' "$1" | sort
}

# plant NAME TEXT - a planted source in its own folder.
plant() {
  mkdir -p "$WORK/plant.$1"
  printf '%s\n' "$2" > "$WORK/plant.$1/we_plant.c"
}

# canary NAME WANT TEXT - scan a planted source with no allow file: WANT is
# "named" (the planted function must be an offence) or "silent".
canary() {
  plant "$1" "$3"
  EXEMPT=
  scan "$WORK/plant.$1/we_plant.c" > "$WORK/plant.$1/facts"
  if [ "$2" = named ]; then
    grep -q 'SITE.*planted_painter' "$WORK/plant.$1/facts" || {
      echo "check-callback-paints: canary $1: the planted painter was not named" >&2
      CANARY_BAD=1
    }
  else
    if grep -q 'SITE' "$WORK/plant.$1/facts"; then
      echo "check-callback-paints: canary $1: a replay of the door was named" >&2
      CANARY_BAD=1
    fi
  fi
}

# run_canaries - the scanner is tried on planted sources at the start of
# every run: a scanner gone blind fails the build instead of passing all it
# looks at.
run_canaries() {
  CANARY_BAD=0
  canary direct named 'static void planted_painter(void *d) { e_schirm(0, 0); }
void start(void) { e_fd_watch(3, 1, planted_painter, 0, "x"); }'
  canary chain named 'static void planted_painter(void) { e_pr_char(0, 0, 0, 0, 0); }
static void middle(void) { planted_painter(); }
static void cb(void *d) { middle(); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary table named 'static void planted_painter(void) { e_schirm(0, 0); }
static void cb(void *d) { planted_painter(); }
static const struct { const char *n; void (*f)(void *); } tab[] = {
  { "a", cb },
};'
  canary member named 'struct ops { void (*stopped)(void); };
static void planted_painter(void) { e_edit(0); }
static void setup(struct ops *o) { o->stopped = planted_painter; }
static void cb(void *d) { struct ops *o = d; o->stopped(); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary designated named 'struct ops { void (*stopped)(void); };
static void planted_painter(void) { e_refresh_editor_bars(0); }
static struct ops table = { .stopped = planted_painter };
static void cb(void *d) { table.stopped(); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary hook named 'static void planted_painter(void) { e_pr_char(0, 0, 0, 0, 0); }
void start(void) { wpe_loop_owed_set(planted_painter); }'
  canary door silent 'static void replay(void *d) { e_schirm(0, 0); }
static void cb(void *d) { wpe_paint_request(replay, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary showdoor silent 'static void replay(void *d) { e_schirm(0, 0); }
static void cb(void *d) { wpe_paint_show(replay, 0, "x"); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary prototype silent 'static void planted_painter(void);
void unrelated(void) { planted_painter(); }'
  [ "$CANARY_BAD" = 0 ]
}

if ! run_canaries; then
  echo "check-callback-paints: FAIL (a canary)" >&2
  exit $BAD
fi
if [ "$SELFTEST" = 1 ]; then
  echo "check-callback-paints: ok (9 canaries)"
  exit 0
fi

EXEMPT=$(exempt_roots "$ALLOW" 2>/dev/null)
FILES=$(source_files "$SRCDIR")
# shellcheck disable=SC2086
scan $FILES > "$WORK/facts"

if [ "$LIST" = 1 ]; then
  list_sites "$WORK/facts"
  exit 0
fi

judge "$WORK/facts" > "$WORK/problems"
if [ -s "$WORK/problems" ]; then
  echo "check-callback-paints: FAIL"
  sort "$WORK/problems"
  exit $BAD
fi
echo "check-callback-paints: ok ($(grep -c '^ROOT' "$WORK/facts") callbacks, 9 canaries)"
exit 0
