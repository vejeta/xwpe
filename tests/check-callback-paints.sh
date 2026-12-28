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
#                            [--selftest] [--roots FUNCTION]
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
# Three rules read the same graph:
#
#  Paint  (site lines): a function a callback reaches calls a primitive that
#         draws.  The walk stops at a primitive: its body is the owner's.
#  K1     (reader lines): a function a callback reaches calls a key reader of
#         READERS below.  Work that reads keys starts in the handling of the
#         user's own key and at the key loop's turn, never from a callback.
#  K2     (replay lines): a function a paint replay (the first argument of
#         wpe_paint_request or wpe_paint_show) reaches calls a key reader.  A
#         replay draws and returns; moving a box into one is no fix.
#
# K1 and K2 walk through the paint primitives and into their bodies: a
# painter is no wall for "does it read a key", the readers are the only
# leaves.  The walk is a reverse walk from each function that calls a reader,
# over the reversed edges, counting the distinct roots it reaches (callback
# roots for K1, replay roots for K2).  A new callback that reaches an allowed
# reader raises the number and fails.
#
# The turn door: the first argument of wpe_paint_at_turn is the key loop's
# work, run between two keys with nothing on the screen.  Like a function
# named in the menu tables it is neither a root nor an edge, for every rule.
# Until the owner has that function nothing calls it and the rule is idle.
#
# The scanner reads the first branch of every #if/#ifdef group and blanks
# the #elif and #else branches up to their #endif: counting the braces of
# both branches left a function with a brace opened in each branch open to
# the end of the file, and the definitions after it unseen.
#
# The allow file (tests/callback-paints.allow), `|` separated:
#
#   site|file|function|primitive|count|pass|reason
#       the function is reached from a callback and calls the primitive
#       count times.  The count may only fall; a line that matches nothing
#       is an error, so the file shrinks as the sites move onto the owner.
#       The pass is the one that moves the site (M2 to M5), or `keep` for a
#       permanent exception with its reason.
#   reader|file|function|reader|count|roots|pass|reason
#   replay|file|function|reader|count|roots|pass|reason
#       K1 and K2.  count is the number of calls of the reader in the
#       function, roots the number of distinct callback roots (K1) or replay
#       roots (K2) that reach it.  Count and roots may only fall, a line that
#       matches nothing is an error.  `roots` may be `*`: the count is
#       counted and the roots are not.  That is the ONE KNOWN HOLE of the
#       rules: the error box family (e_error_read_answer, e_opt_getch,
#       e_schreib_leiste_lines, e_schreib_zif) is reached through e_error,
#       and almost every window opener reaches e_error through its
#       low-memory path, so a roots ratchet on it would refuse every future
#       replay that opens a window.  A new callback that reaches the error
#       box is not seen until the owner of that class closes the hole.
#   root|function|reason
#       the function's address is taken but it is not a callback.
#
# READERS leaves out wpe_paint_take_key on purpose.  It takes a key that is
# already typed and opens nothing, so it cannot put a box under a callback;
# its callers are the Esc that ends a long command (we_unix.c) and the File
# Manager's wait (we_fl_unix.c).
#
# --strict ignores every site, reader and replay line whose pass is not
# `keep` (the goal).
# --list prints what was found as allow-file lines to start from.
# --roots FUNCTION prints every callback root and every replay root that
# reaches FUNCTION, each with one chain (root > ... > FUNCTION).  A function
# whose callers have all been moved behind a key door prints nothing.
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
ROOTS_OF=
# The canaries the script plants: a count below it means one was removed.
CANARIES_WANTED=30
SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --strict) STRICT=1 ;;
    --list) LIST=1 ;;
    --selftest) SELFTEST=1 ;;
    --roots) shift; ROOTS_OF=$1 ;;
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
PRIMS='e_schirm e_rep_win_tree ini_repaint e_switch_window e_refresh_editor_bars e_repaint_desk e_ed_rahmen e_firstl e_pr_str e_pr_str_inside e_pr_uul e_pr_line e_zlsplt e_std_rahmen e_open_view e_close_view e_edit e_close_window e_pr_char e_pt_col e_refresh e_u_refresh e_pr_text e_put_cluster_cell'
# The door: the first argument of these is a replay, not a callback.
DOOR='wpe_paint_request wpe_paint_show e_d_paint_stop'
# The key doors: the first argument is work that reads keys, which the owner
# runs at the user's key and at the key loop's turn only (the turn's two
# requests, the key gate, the editor's end).  It is neither a root nor an
# edge, for every rule.
KEY_DOORS='wpe_paint_at_turn wpe_paint_at_every_turn wpe_paint_key_work wpe_paint_end_work'
# The key readers: the owner's reads, and the raw one of the display table.
READERS='wpe_paint_modal_getch wpe_paint_window_getch wpe_paint_panel_getch wpe_paint_letter_getch wpe_paint_loop_key wpe_paint_loop_user_key wpe_paint_ask_key wpe_paint_box_key wpe_paint_keys_wait_key e_getch'
# Files that are the owner or a display: they draw by right.
NOT_SCANNED='we_paint.c we_layout.c we_term.c we_xterm.c WeXterm.c we_wayland.c we_xbackbuf.c we_grid.c we_render_cairo.c we_render_glyphs.c we_xcells.c'
# The menu tables: a function named there runs because the user chose its
# item, from the menu bar's key path, so its address there makes no callback.
MENU_FILES='we_menus.c'
# The dialog button door: a function given to it is the action of a button,
# run by the dialog's own key loop when the user chooses the button, so its
# address there makes no callback (the way a menu table's makes none).
BUTTON_DOORS='e_add_bttstr'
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
#   READ TAB file TAB function TAB reader TAB count TAB line TAB k1roots TAB k2roots TAB k1root TAB k2root
#                                        a function calls a key reader, and
#                                        k1roots callbacks (K1) and k2roots
#                                        replays (K2) reach it; the named
#                                        roots are one example of each
# EXEMPT is the list of exempted roots, in the variable of that name.
scan() {
  awk -v prims="$PRIMS" -v door="$DOOR" -v exempt="$EXEMPT" \
      -v turndoor="$KEY_DOORS" -v readers="$READERS" -v rootsof="$ROOTS_OF" \
      -v hook="$HOOK_PREFIX" -v menufiles="$MENU_FILES" \
      -v buttondoors="$BUTTON_DOORS" "$BLANK_C"'
    BEGIN {
      n = split(buttondoors, a, " "); for (i = 1; i <= n; i++) isbutton[a[i]] = 1
      n = split(prims, a, " "); for (i = 1; i <= n; i++) isprim[a[i]] = 1
      n = split(door, a, " "); for (i = 1; i <= n; i++) isdoor[a[i]] = 1
      n = split(turndoor, a, " "); for (i = 1; i <= n; i++) isturn[a[i]] = 1
      n = split(readers, a, " "); for (i = 1; i <= n; i++) isreader[a[i]] = 1
      n = split(exempt, a, " "); for (i = 1; i <= n; i++) isexempt[a[i]] = 1
      n = split(menufiles, a, " "); for (i = 1; i <= n; i++) menufile[a[i]] = 1
    }
    FNR == 1 {
      blank_incom = 0; depth = 0; mode = ""; pend = 0; cont = 0; door_next = 0; bfn = ""
      btn_active = 0; btn_depth = 0; btn_opened = 0
      pp_depth = 0; pp_skipping = 0; delete pp_off
    }

    # pp_note - one preprocessor line.  Only the first branch of each #if
    # group is read: the #elif and #else branches, up to their #endif, are
    # skipped, so a brace opened in both branches is counted once.
    function pp_note(l,   d) {
      d = l
      sub(/^[ \t]*#[ \t]*/, "", d)
      sub(/[^A-Za-z].*$/, "", d)
      if (d == "if" || d == "ifdef" || d == "ifndef") {
        pp_depth++; pp_off[pp_depth] = 0
      } else if (d == "elif" || d == "else") {
        if (pp_depth > 0 && !pp_off[pp_depth]) { pp_off[pp_depth] = 1; pp_skipping++ }
      } else if (d == "endif") {
        if (pp_depth > 0) {
          if (pp_off[pp_depth]) pp_skipping--
          pp_depth--
        }
      }
    }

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

    # note_param - the one parameter a function takes: the last name of its
    # header line, "box" of "void set(Type box)".
    function note_param(name, l,   p) {
      p = l
      if (!sub(/\)[^)]*$/, "", p)) return
      if (!sub(/^.*\(/, "", p)) return
      if (p ~ /,/) return
      if (match(p, /[A-Za-z_][A-Za-z0-9_]*[ \t]*$/)) {
        p = substr(p, RSTART, RLENGTH); sub(/[ \t]+$/, "", p)
        hdrparam[name] = p
      }
    }

    # note_slot - a hook setter keeps its parameter in a variable: the line
    # "V = param;" of a function with that one parameter makes V a slot of
    # the setter.  A call of V runs what the setter was given.
    function note_slot(l,   v, w) {
      if (bfn == "" || !(bfn in hdrparam)) return
      if (!match(l, /^[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*=[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*;[ \t]*$/)) return
      v = l; sub(/[ \t]*=.*$/, "", v); sub(/^[ \t]*/, "", v)
      w = l; sub(/^[^=]*=[ \t]*/, "", w); sub(/[ \t]*;[ \t]*$/, "", w)
      if (w == hdrparam[bfn]) slotof[v] = bfn
    }

    # add_edge - one edge of the graph, kept once.
    function add_edge(from, to) {
      if ((from SUBSEP to) in edge) return
      edge[from, to] = 1
      adjn[from]++
      adjv[from, adjn[from]] = to
    }

    # add_redge - one edge of the reader graph, kept once, with its reverse.
    # This graph has every call, also into and out of the primitives.
    function add_redge(from, to) {
      if ((from SUBSEP to) in redge) return
      redge[from, to] = 1
      radjn[to]++
      radjv[to, radjn[to]] = from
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

    # note_setter_arg - the text before a token says it is the one argument of
    # a call "S(tok)" or "S(&tok)": kept, so that when S proves to be a hook
    # setter the function is known to be what its slot runs.
    function note_setter_arg(before, tok, after,   s) {
      if (after !~ /^[ \t]*\)/) return
      if (!match(before, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\([ \t]*&?[ \t]*$/)) return
      s = substr(before, RSTART, RLENGTH)
      sub(/[ \t]*\(.*$/, "", s)
      if (!((s SUBSEP tok) in setarg)) {
        setarg[s, tok] = 1
        setargn[s]++
        setargv[s, setargn[s]] = tok
      }
    }

    # slot_edges - a call of a slot variable reaches what its setter was given.
    function slot_edges(   key, kp, i, nk, s) {
      nk = 0
      for (key in edge) {
        split(key, kp, SUBSEP)
        if (kp[2] in slotof) { nk++; slot_from[nk] = kp[1]; slot_to[nk] = kp[2] }
      }
      for (key = 1; key <= nk; key++) {
        s = slotof[slot_to[key]]
        for (i = 1; i <= setargn[s]; i++) {
          add_edge(slot_from[key], setargv[s, i])
          add_redge(slot_from[key], setargv[s, i])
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

    # note_reader - a call of a key reader from the current function.
    function note_reader(tok) {
      if (bfn == "" || skip_hook) return
      here = base_name(FILENAME)
      if (!((bfn SUBSEP here SUBSEP tok) in rcount)) {
        rn[bfn]++
        rfile[bfn, rn[bfn]] = here
        rread[bfn, rn[bfn]] = tok
        rline[bfn, here, tok] = FNR
      }
      rcount[bfn, here, tok]++
    }

    # scan_tokens - the identifiers of one line: calls, member calls, and
    # names that are not called (an address taken).
    # btn_parens - how far the parentheses of TEXT open (+) or close (-) a call.
    function btn_parens(text,   t, o, c) {
      t = text; o = gsub(/\(/, "", t)
      t = text; c = gsub(/\)/, "", t)
      return o - c
    }

    # btn_follow - the text before a token, while the arguments of a call of a
    # button door are being read: the call ends when its parentheses balance.
    function btn_follow(text) {
      if (!btn_active) return
      btn_depth += btn_parens(text)
      if (btn_depth > 0) btn_opened = 1
      else if (btn_opened) btn_active = 0
    }

    function scan_tokens(l,   rest, before, tok, next_text, doorkind, off, pre) {
      rest = l; off = 0; pre = ""
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
        tok = substr(rest, RSTART, RLENGTH)
        before = pre substr(rest, 1, RSTART - 1)
        btn_follow(substr(rest, 1, RSTART - 1))
        next_text = substr(rest, RSTART + RLENGTH)
        pre = before tok
        rest = next_text
        if (before ~ /[0-9]$/) continue
        doorkind = door_next; door_next = 0
        if (before ~ /(\.|->)[ \t]*$/) {
          if (bfn != "" && next_text ~ /^[ \t]*\)?[ \t]*\(/) {
            if (!skip_body) memcall[bfn, tok] = 1
            if (!skip_hook) rmemcall[bfn, tok] = 1
          }
          continue
        }
        note_member_assign(before, tok)
        note_setter_arg(before, tok, next_text)
        if (doorkind) {
          if (doorkind == 1 && !(tok in replay)) replay[tok] = 1
          continue
        }
        if (next_text ~ /^[ \t]*\(/) {
          if (isbutton[tok]) { btn_active = 1; btn_depth = 0; btn_opened = 0 }
          if (isdoor[tok]) door_next = 1
          else if (isturn[tok]) door_next = 2
          if (tok in isprim) note_prim(tok)
          else if (bfn != "" && !skip_body && tok != bfn) add_edge(bfn, tok)
          if (tok in isreader) note_reader(tok)
          else if (bfn != "" && !skip_hook && tok != bfn) add_redge(bfn, tok)
          continue
        }
        if (tok == "e_u_refresh") { note_prim(tok); continue }
        if (!(tok in addr) && !(base_name(FILENAME) in menufile) && !btn_active) addr[tok] = FILENAME ":" FNR
      }
      btn_follow(rest)          # the end of the line: a call may close here
    }

    {
      line = blank_c($0, 0)
      if (cont) { cont = ($0 ~ /\\[ \t]*$/); next }
      if (line ~ /^[ \t]*#/) { pp_note(line); cont = ($0 ~ /\\[ \t]*$/); next }
      if (pp_skipping > 0) next

      if (mode == "" && depth == 0) {
        if (is_header(line)) { fn = header_name(line); pend = 1; note_param(fn, line) }
        else if (pend && line ~ /\)[ \t]*;[ \t]*$/) pend = 0
        else if (!pend && line ~ /(^|[^=!<>+*\/%&|^-])=([^=]|$)/) mode = "init"
      }
      if (mode == "" && pend && index(line, "{") > 0) {
        mode = "body"; bfn = fn; pend = 0
        skip_hook = (substr(bfn, 1, length(hook)) == hook)
        skip_body = (bfn in isprim) || skip_hook
        if (!skip_body) { defs[bfn] = 1; deffile[bfn] = FILENAME }
        if (!skip_hook) rdefs[bfn] = 1
      }

      if (mode == "body") note_slot(line)
      if (mode == "body" || mode == "init") scan_tokens(line)

      o = gsub(/\{/, "{", line); c = gsub(/\}/, "}", line)
      depth += o - c
      if (depth < 0) depth = 0
      if (mode == "body" && depth == 0 && (o > 0 || c > 0)) { mode = ""; bfn = ""; skip_body = 0; skip_hook = 0 }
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
      slot_edges()
      # The roots: a defined function whose address is taken.
      nq = 0
      for (name in addr) {
        if (!(name in defs) || (name in isprim)) continue
        printf "ROOT\t%s\t%s\n", name, addr[name]
        if (name in isexempt) continue
        cbroot[name] = 1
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
      print_reader_facts()
    }

    # print_reader_facts - K1 and K2: a reverse walk from every function that
    # calls a reader, over the reversed edges of the reader graph.
    function print_reader_facts(   name, f, i) {
      for (name in replay) if (name in rdefs) rpl[name] = 1
      for (key in rmemcall) {
        split(key, kp, SUBSEP)
        for (i = 1; i <= memn[kp[2]]; i++)
          if (memv[kp[2], i] in rdefs) add_redge(kp[1], memv[kp[2], i])
      }
      if (rootsof != "") print_roots_of(rootsof)
      for (f in rn) {
        walk_roots(f)
        if (gk1 + gk2 == 0) continue
        for (i = 1; i <= rn[f]; i++)
          printf "READ\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%s\t%s\n", rfile[f, i], f, rread[f, i],
                 rcount[f, rfile[f, i], rread[f, i]], rline[f, rfile[f, i], rread[f, i]],
                 gk1, gk2, gex1, gex2
      }
    }

    # walk_roots - the distinct callback roots (gk1) and replay roots (gk2)
    # that reach function f, and one example of each.  The parent of every
    # function reached (the next one on its way to f) is kept in wpar, so a
    # chain from a root to f can be written.
    function walk_roots(f,   head, tail, g, h, i) {
      walk_stamp++
      wq[1] = f; wmark[f] = walk_stamp; wpar[f] = ""; head = 1; tail = 1
      gk1 = 0; gk2 = 0; gex1 = "-"; gex2 = "-"
      while (head <= tail) {
        g = wq[head++]
        if (g in cbroot) { gk1++; if (gk1 == 1) gex1 = g }
        if (g in rpl) { gk2++; if (gk2 == 1) gex2 = g }
        for (i = 1; i <= radjn[g]; i++) {
          h = radjv[g, i]
          if (wmark[h] == walk_stamp) continue
          wmark[h] = walk_stamp; wpar[h] = g; wq[++tail] = h
        }
      }
      wlast = tail
    }

    # print_roots_of - every callback root and every replay root that reaches
    # function f, each with one chain, root first and f last.  What a pass
    # that moves a reader behind a key door must see empty.
    function print_roots_of(f,   head, g, chain, p) {
      if (!(f in rdefs)) {
        printf "ROOTSUNKNOWN\t%s\n", f
        return
      }
      walk_roots(f)
      for (head = 1; head <= wlast; head++) {
        g = wq[head]
        if (!(g in cbroot) && !(g in rpl)) continue
        chain = g; p = wpar[g]
        while (p != "") { chain = chain " > " p; p = wpar[p] }
        if (g in cbroot) printf "ROOTSOF\tcallback\t%s\n", chain
        if (g in rpl) printf "ROOTSOF\treplay\t%s\n", chain
      }
    }
  ' "$@"
}

# judge FACTS [ALLOW] - compare the facts with the allow file.  Offences and
# stale lines are written to stdout, one per line, starting with a letter.
judge() {
  awk -F'\t' -v allow="${2:-$ALLOW}" -v strict="$STRICT" '
    BEGIN {
      while ((getline line < allow) > 0) {
        if (line ~ /^[ \t]*(#|$)/) continue
        n = split(line, p, "|")
        if (p[1] == "site") {
          key = p[2] "|" p[3] "|" p[4]
          allowed[key] = p[5] + 0; apass[key] = p[6]; areason[key] = p[7]
          if (p[7] == "") print "A: no reason: " line
          if (strict + 0 && p[6] != "keep") strictbad[key] = 1
        } else if (p[1] == "reader" || p[1] == "replay") {
          key = p[1] "|" p[2] "|" p[3] "|" p[4]
          rallowed[key] = p[5] + 0; rrootsallowed[key] = p[6]
          if (p[8] == "") print "A: no reason: " line
          if (p[6] !~ /^([0-9]+|[*])$/) print "A: roots is a number or *: " line
          if (strict + 0 && p[7] != "keep") rstrictbad[key] = 1
        } else if (p[1] == "root") {
          rootline[p[2]] = 1
          if (p[3] == "") print "A: no reason: " line
        } else print "A: unknown line: " line
      }
    }
    $1 == "ROOT" { isroot[$2] = 1; next }
    $1 == "READ" {
      if ($7 + 0 > 0) judge_reader("reader", $7 + 0, $9)
      if ($8 + 0 > 0) judge_reader("replay", $8 + 0, $10)
      next
    }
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
    # judge_reader - one reader fact against its line: KIND is reader (K1) or
    # replay (K2), N the number of roots that reach it, EX one of them.
    function judge_reader(kind, n, ex,   key) {
      key = kind "|" $2 "|" $3 "|" $4
      rseen[key] = $5 + 0; rseenroots[key] = n
      if (!(key in rallowed) || (strict + 0 && key in rstrictbad))
        print "V: " kind ": " ex " > " $3 ": " $2 ":" $6 " " $3 " calls " $4 " x" $5 ", reached from " n " roots"
      else if ($5 + 0 > rallowed[key])
        print "V: " kind ": " $2 ":" $6 " " $3 " calls " $4 " x" $5 ", allowed " rallowed[key]
      else if (rrootsallowed[key] != "*" && n > rrootsallowed[key] + 0)
        print "V: " kind ": " ex " > " $3 ": " $2 ":" $6 " " $3 " reached from " n " roots, allowed " rrootsallowed[key]
    }
    END {
      for (key in rallowed)
        if (!(key in rseen)) print "S: stale " key ", matches nothing"
        else if (rseen[key] < rallowed[key]) print "S: " key " is down to " rseen[key] ", allowed " rallowed[key] ": lower the count"
        else if (rrootsallowed[key] != "*" && rseenroots[key] < rrootsallowed[key] + 0) print "S: " key " is reached from " rseenroots[key] " roots, allowed " rrootsallowed[key] ": lower the roots"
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
    $1 == "READ" && $7 + 0 > 0 { printf "reader|%s|%s|%s|%d|%d|M?|reached from %s\n", $2, $3, $4, $5, $7, $9 }
    $1 == "READ" && $8 + 0 > 0 { printf "replay|%s|%s|%s|%d|%d|M?|reached from %s\n", $2, $3, $4, $5, $8, $10 }
  ' "$1" | sort
}

# plant NAME TEXT - a planted source in its own folder.
plant() {
  mkdir -p "$WORK/plant.$1"
  printf '%s\n' "$2" > "$WORK/plant.$1/we_plant.c"
}

# canary_fail NAME WHY - a canary that did not hold.
canary_fail() {
  echo "check-callback-paints: canary $1: $2" >&2
  CANARY_BAD=1
}

# canary NAME WANT TEXT - scan a planted source with no allow file: WANT is
#   named   the planted painter must be an offence of the paint rule
#   silent  the paint rule must name nothing
#   read1   planted_reader must be named by K1 (reached by a callback)
#   read2   planted_reader must be named by K2 and not by K1 (a replay)
#   quiet   neither the paint rule nor K1 nor K2 may name anything
#   chain   --roots planted_reader must print cb > middle > planted_reader
#   chainreplay  the same for a replay root: middle > planted_reader
#   unknown --roots of a name the source does not define must be refused
canary() {
  CANARIES=$((CANARIES + 1))
  plant "$1" "$3"
  EXEMPT=
  ROOTS_SAVED=$ROOTS_OF
  case $2 in
    chain|chainreplay) ROOTS_OF=planted_reader ;;
    unknown) ROOTS_OF=no_such_function ;;
    *) ROOTS_OF= ;;
  esac
  scan "$WORK/plant.$1/we_plant.c" > "$WORK/plant.$1/facts"
  ROOTS_OF=$ROOTS_SAVED
  case $2 in
    named)
      grep -q 'SITE.*planted_painter' "$WORK/plant.$1/facts" ||
        canary_fail "$1" "the planted painter was not named" ;;
    silent)
      ! grep -q 'SITE' "$WORK/plant.$1/facts" ||
        canary_fail "$1" "a replay of the door was named" ;;
    read1)
      awk -F'\t' '$1 == "READ" && $3 == "planted_reader" && $7 + 0 > 0 { f = 1 } END { exit !f }' \
        "$WORK/plant.$1/facts" ||
        canary_fail "$1" "the planted reader was not named by K1" ;;
    read2)
      awk -F'\t' '$1 == "READ" && $3 == "planted_reader" && $8 + 0 > 0 && $7 + 0 == 0 { f = 1 } END { exit !f }' \
        "$WORK/plant.$1/facts" ||
        canary_fail "$1" "the planted reader was not named by K2 alone" ;;
    quiet)
      ! grep -q -e SITE -e READ "$WORK/plant.$1/facts" ||
        canary_fail "$1" "a key door argument was named" ;;
    chain)
      awk -F'\t' '$1 == "ROOTSOF" && $2 == "callback" && $3 == "cb > middle > planted_reader" { f = 1 } END { exit !f }' \
        "$WORK/plant.$1/facts" ||
        canary_fail "$1" "--roots did not print the planted chain" ;;
    chainreplay)
      awk -F'\t' '$1 == "ROOTSOF" && $2 == "replay" && $3 == "middle > planted_reader" { f = 1 } END { exit !f }' \
        "$WORK/plant.$1/facts" ||
        canary_fail "$1" "--roots did not print the planted replay chain" ;;
    unknown)
      awk -F'\t' '$1 == "ROOTSUNKNOWN" && $2 == "no_such_function" { f = 1 } END { exit !f }' \
        "$WORK/plant.$1/facts" ||
        canary_fail "$1" "--roots did not refuse a name nothing defines" ;;
  esac
}

# judge_canary NAME WANT ALLOWLINE - the planted source of canary rootsplant
# is judged against one allow line: WANT is "dirty" (an offence or a stale
# line) or "clean".  A blind-scanner line is no offence here: the planted
# source holds two callbacks.
judge_canary() {
  CANARIES=$((CANARIES + 1))
  printf '%s\n' "$3" > "$WORK/plant.$1.allow"
  judge "$WORK/plant.rootsplant/facts" "$WORK/plant.$1.allow" > "$WORK/plant.$1.out"
  if grep -q '^[VAS]:' "$WORK/plant.$1.out"; then found=dirty; else found=clean; fi
  [ "$found" = "$2" ] || canary_fail "$1" "judged $found, wanted $2"
}

# run_canaries - the scanner is tried on planted sources at the start of
# every run: a scanner gone blind fails the build instead of passing all it
# looks at.
run_canaries() {
  CANARY_BAD=0
  CANARIES=0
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
  canary slot named 'static void (*planted_slot)(void);
void planted_set(void (*fn)(void))
{
  planted_slot = fn;
}
static void planted_painter(void) { e_schirm(0, 0); }
static void cb(void *d) { planted_slot(); }
void start(void) { planted_set(planted_painter); wpe_timer_add(cb, 0); }'
  canary door silent 'static void replay(void *d) { e_schirm(0, 0); }
static void cb(void *d) { wpe_paint_request(replay, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary showdoor silent 'static void replay(void *d) { e_schirm(0, 0); }
static void cb(void *d) { wpe_paint_show(replay, 0, "x"); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary stopdoor silent 'static void replay(void *d) { e_schirm(0, 0); }
static void cb(void *d) { e_d_paint_stop(replay, 0, "x"); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary prototype silent 'static void planted_painter(void);
void unrelated(void) { planted_painter(); }'
  # A brace opened in both branches of an #ifdef/#else used to leave the
  # function open to the end of the file and the painter after it unseen.
  canary ifelse named 'static void before_it(int n)
{
#ifdef PLANT_DEBUG
  while (n) {
#else
  while (n) {
#endif
    n--;
  }
}
static void planted_painter(void *d) { e_schirm(0, 0); }
void start(void) { e_fd_watch(3, 1, planted_painter, 0, "x"); }'
  canary reader read1 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void cb(void *d) { planted_reader(); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  # A painter is no wall: the reader is reached through the body of a
  # primitive.
  canary readerprim read1 'static void planted_reader(void) { wpe_paint_modal_getch(); }
void e_std_rahmen(void) { planted_reader(); }
static void cb(void *d) { e_std_rahmen(); }
void start(void) { wpe_timer_add(cb, 0); }'
  canary replay read2 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void cb(void) { wpe_paint_request(planted_reader, 0, "x"); }'
  canary turnarg quiet 'static void planted_painter(void *d) { e_schirm(0, 0); wpe_paint_modal_getch(); }
static void cb(void *d) { wpe_paint_at_turn(planted_painter, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  # The key gate and the editor's end take work that reads keys the way the
  # turn does: the function given to them is no root and no edge.
  canary gatearg quiet 'static void planted_painter(void *d) { e_schirm(0, 0); wpe_paint_modal_getch(); }
static void cb(void *d) { wpe_paint_key_work(planted_painter, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary endarg quiet 'static void planted_painter(void *d) { e_schirm(0, 0); wpe_paint_modal_getch(); }
static void cb(void *d) { wpe_paint_end_work(planted_painter, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  # A reader given to the gate and also called by name from a callback is
  # still reached by that callback.
  canary gateandcall read1 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void cb(void *d) { wpe_paint_key_work(planted_reader, 0, "x"); planted_reader(); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary everyturnarg quiet 'static void planted_painter(void *d) { e_schirm(0, 0); wpe_paint_modal_getch(); }
static void cb(void *d) { wpe_paint_at_every_turn(planted_painter, 0, "x"); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  # A dialog button's function is run by the dialog'"'"'s own key loop: it is no
  # root, also when the call goes over two lines.  Registered anywhere else
  # as well it is a root still.
  canary buttonarg quiet 'static void planted_painter(void *d) { e_schirm(0, 0); }
void start(void *o) { e_add_bttstr(1, 2, 0, 3, "x",
   planted_painter, o); }'
  canary buttonandwatch named 'static void planted_painter(void *d) { e_schirm(0, 0); }
void start(void *o)
{
  e_add_bttstr(1, 2, 0, 3, "x",
     planted_painter, o);
  e_fd_watch(3, 1, planted_painter, 0, "x");
}'
  canary rootsreplay chainreplay 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void middle(void) { planted_reader(); }
static void cb(void) { wpe_paint_request(middle, 0, "x"); }'
  canary rootsunknown unknown 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void cb(void *d) { planted_reader(); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  canary rootschain chain 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void middle(void) { planted_reader(); }
static void cb(void *d) { middle(); }
void start(void) { e_fd_watch(3, 1, cb, 0, "x"); }'
  # Two callbacks reach one reader: the roots number is 2.
  canary rootsplant read1 'static void planted_reader(void) { wpe_paint_modal_getch(); }
static void cb_one(void *d) { planted_reader(); }
static void cb_two(void *d) { planted_reader(); }
void start(void) { e_fd_watch(3, 1, cb_one, 0, "x"); wpe_timer_add(cb_two, 0); }'
  judge_canary rootsraised dirty 'reader|we_plant.c|planted_reader|wpe_paint_modal_getch|1|1|keep|planted'
  judge_canary rootsfell dirty 'reader|we_plant.c|planted_reader|wpe_paint_modal_getch|1|3|keep|planted'
  judge_canary rootsequal clean 'reader|we_plant.c|planted_reader|wpe_paint_modal_getch|1|2|keep|planted'
  judge_canary rootsstar clean 'reader|we_plant.c|planted_reader|wpe_paint_modal_getch|1|*|keep|planted'
  if [ "$CANARIES" != "$CANARIES_WANTED" ]; then
    canary_fail count "$CANARIES planted, $CANARIES_WANTED wanted: one was removed"
  fi
  [ "$CANARY_BAD" = 0 ]
}

if ! run_canaries; then
  echo "check-callback-paints: FAIL (a canary)" >&2
  exit $BAD
fi
if [ "$SELFTEST" = 1 ]; then
  echo "check-callback-paints: ok ($CANARIES canaries)"
  exit 0
fi

EXEMPT=$(exempt_roots "$ALLOW" 2>/dev/null)
FILES=$(source_files "$SRCDIR")
# shellcheck disable=SC2086
scan $FILES > "$WORK/facts"

if [ -n "$ROOTS_OF" ]; then
  if grep -q '^ROOTSUNKNOWN' "$WORK/facts"; then
    echo "check-callback-paints: --roots: no function named $ROOTS_OF is defined in the scanned sources" >&2
    exit $BAD
  fi
  awk -F'\t' '$1 == "ROOTSOF" { print $2 ": " $3 }' "$WORK/facts"
  exit 0
fi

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
echo "check-callback-paints: ok ($(grep -c '^ROOT' "$WORK/facts") callbacks, $CANARIES canaries)"
exit 0
