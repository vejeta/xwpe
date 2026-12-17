#!/bin/sh
# check-path-fit.sh -- a text that does not fit its cells is fitted by one
# owner (we_fit.c) and drawn by one drawer (e_pr_text), never cut by hand.
#
# A path, a name or a sentence that is wider than its room used to be cut at
# the site that drew it: by bytes, with a mark written inline, with a
# printf precision.  A byte cut splits a letter, and a count of bytes is not
# a count of cells.  wpe_fit_path, wpe_fit_start, wpe_fit_end, wpe_fit_line
# and wpe_fit_around cut by cells at a whole character, and e_pr_text draws
# the result one character to one cell.  This script is the machine that
# keeps the sites of tests/path-fit.allow from growing and makes each pass
# that moves one of them delete its line.
#
#   check-path-fit.sh [--srcdir DIR] [--allow FILE] [--selftest]
#
# It reads every *.c and *.h of the top folder except the owners (we_fit.c,
# we_fmt.c and their headers), the generated protocol files and config.h.
# Comments are blanked by tests/blank-c.awk, and the text is read by
# STATEMENT (the tokens up to a ; { or }, a preprocessor directive with its
# continuation lines counting as one).  Literals are read where a rule is
# about a format (F1, F2, F4) and dropped where it is about a name (F3, F7).
#
#  F1. A literal "..." given to strcat, strcpy, strncat, strncpy or memcpy,
#      and a format that has the dots next to a string conversion, with any
#      flags, width or precision ("%.*s...", "%.40s...", "...%s").  The
#      owner's WPE_FMT_CUT_MARK is not refused: it is the
#      right mark for a sentence bounded by a buffer.
#  F2. The format %-*.*s: a pad and a cut by bytes in one conversion.
#  F3. wpe_fmt_shown_tail is named: the byte helper that was used for a
#      width.
#  F4. A %.*s whose precision is a width of the screen: MAXSCOL, bx_right,
#      bx_left, e.x, a.x, e_status_room, or a name width, room, maxw, boxw,
#      keep, cols.  Only the bare %.*s is read; a %-*.*s is F2's.
#  F5. The size argument of wpe_fmt_shown, wpe_fmt_vshown, snprintf,
#      vsnprintf, strlcpy or strlcat, or the count of strncpy, strncat,
#      memcpy or memmove, names a width: width, cols, place, MAXSCOL,
#      e_status_room, maxw, boxw, bx_right, bx_left (a sizeof is not read).
#      And a WpeFitPart array
#      initialiser that names more than one giving part (a how that is not
#      WPE_FIT_KEEP): the fit is defined for one (we_fit.h, L1).
#  F6. e_pr_str, e_pr_nstr or e_pr_str_wsd is given a variable that a
#      wpe_fit_* call wrote earlier in the same function: fitted text goes to
#      e_pr_text.
#  F7. wpe_fit_set_home is called outside we_main.c e_fit_home_start (the one
#      caller), or one of box_utf8_next, box_clean_one, palette_glyph,
#      palette_columns, palette_put_control, startcmd_is_format_char is
#      named.
#  F8. A text ended at a width (s[width - 3] = '\0', by the names of F5) or
#      entered that far from its end (s + len - room, s + strlen(s) - maxw,
#      by the names of F4 and F5): the hand-made cut that keeps one end of a
#      path whatever it holds.
#
# tests/path-fit.allow lists what is still to move, by design site number:
#
#   RULE|file|fragment of the statement|count|site N
#
# A hit that no line takes is named, and so is a hit beyond a line's count.
# A line whose count is above what the scan finds is stale and fails: a pass
# that moves a site deletes its line, so the file ends empty.  Each run also
# takes every allow line off in turn and requires the scan to complain.
#
# Limits, stated so nobody trusts the scan for more than it does:
#  - F4, F5 and F8 go by names.  A width held in a variable called n passes
#    (the cap of site 16, AI_TOOL_STATUS_SHOWN_MAX, is such a case): its
#    pass's rows catch it, not this script.  room and keep are not F5 names
#    nor names of the F8 end index: buffer sizes carry them (we_pmsg.c,
#    we_contain_face_hooks.c, we_contain.c words[room], we_helpbuf.c).
#  - A fixed precision (%.70s) is not read: most of them bound a buffer or
#    a trace line, and nothing in the call says which is a width.
#  - F4 reads the format in the call's own argument list; a format kept in a
#    variable or a macro that is not written in the call is not read.
#  - F6 sees a fit and a draw in one function only.  A text fitted in one
#    function and drawn in another (WeSyntax.c fits, we_wind.c draws) is
#    outside it; the pyte rows of the pass check those sites.
#  - A site that cuts nothing is not seen.  Sites 2 and 19 hand a whole
#    title to the cut of site 1; site 7 cuts a buffer, not a width; site 16
#    is the n above; site 17 does not cut at all, it only counts the bytes
#    of the label as cells (MAXSCOL - 3 - strlen), a shape that is all over
#    the tree for words and belongs to the glyph measure.  Their passes'
#    rows are their check.
#
# Canaries (--selftest, and at the start of every run): a planted offender of
# each rule, among legal lines that look like one, in a folder of fake
# sources; a scan that does not name every offender, or names a legal line,
# or reads an owner's file, fails the script as blind.  PATH_FIT_OFF holds
# rule names (F1 .. F8, separated by blanks) the scan leaves out: the way to
# see the script red for one rule.
#
# Exit: 0 clean, 1 offenders, a stale allow line or a blind scanner.

SRCDIR=${srcdir:-.}
ALLOW=
SELFTEST=0
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-path-fit: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$SRCDIR/tests/path-fit.allow

BLANK_C=$(cat "$SRCDIR/tests/blank-c.awk")

# The awk program.  It prints one "FILE:LINE: RULE: statement" per hit.
PROGRAM='
function off(rule) { return index(" " ENVIRON["PATH_FIT_OFF"] " ", " " rule " ") }
function isident(c) { return (c ~ /[A-Za-z0-9_]/) }
# guard(s): a ; { or } inside a literal is put out of the way of the
# statement splitter.
function guard(s,   n, i, c, out, instr, q) {
  if (index(s, "\"") == 0 && index(s, "\047") == 0) return s
  if (s !~ /[;{}]/) return s
  n = length(s); out = ""; instr = 0
  for (i = 1; i <= n; i++) {
    c = substr(s, i, 1)
    if (instr) {
      if (c == "\\") { out = out c substr(s, i + 1, 1); i++; continue }
      if (c == q) instr = 0
      else if (c == ";") c = "\001"
      else if (c == "{") c = "\002"
      else if (c == "}") c = "\003"
      out = out c; continue
    }
    if (c == "\"" || c == "\047") { instr = 1; q = c }
    out = out c
  }
  return out
}
# nolit(s): the statement with the contents of its literals dropped.
function nolit(s,   n, i, c, out, instr, q) {
  if (index(s, "\"") == 0 && index(s, "\047") == 0) return s
  n = length(s); out = ""; instr = 0
  for (i = 1; i <= n; i++) {
    c = substr(s, i, 1)
    if (instr) {
      if (c == "\\") { i++; continue }
      if (c == q) { instr = 0; out = out c }
      continue
    }
    if (c == "\"" || c == "\047") { instr = 1; q = c }
    out = out c
  }
  return out
}
# literals(s): what the literals of s say, joined.
function literals(s,   n, i, c, out, instr, q) {
  n = length(s); out = ""; instr = 0
  for (i = 1; i <= n; i++) {
    c = substr(s, i, 1)
    if (instr) {
      if (c == "\\") { out = out substr(s, i + 1, 1); i++; continue }
      if (c == q) { instr = 0; continue }
      out = out c; continue
    }
    if (c == "\"" || c == "\047") { instr = 1; q = c }
  }
  return out
}
function hit(rule, ln, text,   t) {
  t = text
  gsub("\001", ";", t); gsub("\002", "{", t); gsub("\003", "}", t)
  gsub(/[ \t]+/, " ", t); sub(/^ /, "", t)
  print file ":" ln ": " rule ": " substr(t, 1, 110)
}
# has_word(s, w): w is a whole identifier of s.
function has_word(s, w,   p, rest, before, after, base) {
  base = 0; rest = s
  while ((p = index(rest, w)) > 0) {
    before = (base + p > 1) ? substr(s, base + p - 1, 1) : " "
    after = substr(rest, p + length(w), 1)
    if (!isident(before) && !isident(after)) return 1
    base += p + length(w) - 1
    rest = substr(rest, p + length(w))
  }
  return 0
}
# split_call(s, open): the arguments of the call whose "(" is at OPEN, in
# ARG[1..NARG], at the depth of the call itself.
function split_call(s, open,   n, i, c, depth, instr, q, cur) {
  NARG = 0; delete ARG
  n = length(s); depth = 1; instr = 0; cur = ""
  for (i = open + 1; i <= n; i++) {
    c = substr(s, i, 1)
    if (instr) {
      cur = cur c
      if (c == "\\") { cur = cur substr(s, i + 1, 1); i++ }
      else if (c == q) instr = 0
      continue
    }
    if (c == "\"" || c == "\047") { instr = 1; q = c; cur = cur c; continue }
    if (c == "(" || c == "[") depth++
    else if (c == ")" || c == "]") { depth--; if (depth == 0) break }
    if (c == "," && depth == 1) { ARG[++NARG] = cur; cur = ""; continue }
    cur = cur c
  }
  if (cur != "" || NARG > 0) ARG[++NARG] = cur
}
# enclosing_open(s, target): where the "(" that holds position TARGET is.
function enclosing_open(s, target,   n, i, c, instr, q, sp, stk) {
  n = length(s); sp = 0; instr = 0
  for (i = 1; i < target && i <= n; i++) {
    c = substr(s, i, 1)
    if (instr) { if (c == "\\") i++; else if (c == q) instr = 0; continue }
    if (c == "\"" || c == "\047") { instr = 1; q = c; continue }
    if (c == "(") stk[++sp] = i
    else if (c == ")" && sp > 0) sp--
  }
  return (sp > 0) ? stk[sp] : 0
}
# names_width(text, set): a word of TEXT is a name of the set (or e.x, a.x).
function names_width(text, set,   t, n, k, w) {
  if (text ~ /(^|[^A-Za-z0-9_.>])[ea]\.x([^A-Za-z0-9_]|$)/) return 1
  t = text
  gsub(/[^A-Za-z0-9_]/, " ", t)
  n = split(t, w, " ")
  for (k = 1; k <= n; k++) if (w[k] in set) return 1
  return 0
}
# rule F4: a bare %.*s whose precision names a width.
function check_f4(t, ln,   p, open, fi, i, fmt, n, k, c, ss, pidx, star, pos) {
  p = index(t, "%.*s")
  if (p == 0) return
  open = enclosing_open(t, p)
  if (open == 0) return
  split_call(t, open)
  fi = 0
  for (i = 1; i <= NARG && !fi; i++)
    if (index(ARG[i], "\"") && index(ARG[i], "%")) fi = i
  if (!fi) return
  fmt = literals(ARG[fi]); n = length(fmt); k = 0
  for (i = 1; i <= n; i++) {
    if (substr(fmt, i, 1) != "%") continue
    i++
    if (substr(fmt, i, 1) == "%") continue
    ss = i
    while (substr(fmt, i, 1) ~ /[-+ #0]/) i++
    if (substr(fmt, i, 1) == "*") { k++; i++ }
    else while (substr(fmt, i, 1) ~ /[0-9]/) i++
    star = 0
    if (substr(fmt, i, 1) == ".") {
      i++
      if (substr(fmt, i, 1) == "*") { star = 1; k++; pidx = fi + k; i++ }
      else while (substr(fmt, i, 1) ~ /[0-9]/) i++
    }
    while (substr(fmt, i, 1) ~ /[hlLqjzt]/) i++
    c = substr(fmt, i, 1)
    if (c != "") k++
    if (star && c == "s" && substr(fmt, ss, 3) == ".*s" && (pidx in ARG) && names_width(ARG[pidx], W4)) {
      hit("F4", ln, t); return
    }
  }
}
# rule F5: the size or count that a byte copier or the shown helper is given
# names a width of the screen, so the text is cut by bytes at that width.
# S0 is the statement with its literals emptied.
function check_f5(t, s0, ln,   rest, base, fname, open, argn, a) {
  rest = s0; base = 0
  while (match(rest, /(^|[^A-Za-z0-9_])(wpe_fmt_v?shown|v?snprintf|strl(cpy|cat)|strn(cpy|cat)|mem(cpy|move))[ \t]*\(/)) {
    fname = substr(rest, RSTART, RLENGTH)
    open = base + RSTART + RLENGTH - 1
    gsub(/[^A-Za-z_]/, "", fname)
    argn = 3
    if (fname ~ /^(wpe_fmt_v?shown|v?snprintf)$/) argn = 2
    split_call(s0, open)
    a = ARG[argn]
    gsub(/sizeof[ \t]*(\([^()]*\)|[A-Za-z_][A-Za-z0-9_]*((\.|->)[A-Za-z_][A-Za-z0-9_]*)*)/, " ", a)
    if (NARG >= argn && names_width(a, W5)) { hit("F5", ln, t); return }
    base = open; rest = substr(s0, open + 1)
  }
}
# width_first(s, set): S begins (after blanks, brackets and a cast) with a
# width of SET: "width - 17" does, "j * MAXSCOL + i" (a cell of a grid) and
# "len + pad" do not.
function width_first(s, set,   op) {
  op = s
  sub(/^[ \t]*(\([ \t]*(size_t|int|unsigned|long)[ \t]*\)[ \t]*|\([ \t]*)*/, "", op)
  if (!match(op, /^[A-Za-z_][A-Za-z0-9_]*((\.|->)[A-Za-z_][A-Za-z0-9_]*)*/)) return 0
  return names_width(substr(op, 1, RLENGTH), set)
}
# rule F8: a text ended at a width of the screen (s[width] = 0), or entered
# that far from its end (s + len - room, s + strlen(s) - width): a byte cut
# that keeps the start or the end of a path whatever it holds.  The end
# index goes by the names of F5 (room and keep end buffers); the tail
# pointer goes by the names of F4 and F5 together: nothing at HEAD steps
# back from an end by the size of a buffer.
function check_f8(t, s0, ln,   rest, sub8, op, shut, v, i, c, depth) {
  if (match(t, /\][ \t]*=[ \t]*[^ \t=]+[ \t]*$/)) {
    shut = RSTART
    v = substr(t, RSTART + 1); sub(/^[ \t]*=[ \t]*/, "", v); sub(/[ \t]+$/, "", v)
    depth = 0
    for (i = shut; i >= 1; i--) {
      c = substr(t, i, 1)
      if (c == "]") depth++
      else if (c == "[" && --depth == 0) break
    }
    if (i >= 1 && (v == "0" || v == "\047\\0\047")) {
      sub8 = substr(t, i + 1, shut - i - 1)
      if (width_first(sub8, W5)) { hit("F8", ln, t); return }
    }
  }
  rest = s0
  while (match(rest, /\+[ \t]*(strlen[ \t]*\([^()]*\)|[A-Za-z_][A-Za-z0-9_]*((\.|->)[A-Za-z_][A-Za-z0-9_]*)*)[ \t]*-[ \t]*/)) {
    op = substr(rest, RSTART + RLENGTH)
    rest = op
    if (width_first(op, W8)) { hit("F8", ln, t); return }
  }
}
# literal_mark(s): S holds a literal that is only a hand-written cut mark:
# "...", or U+2026 as UTF-8 or as its escapes.
function literal_mark(s) {
  return index(s, "\"...\"") || index(s, "\"\342\200\246\"") || index(s, "\"\\xe2\\x80\\xa6\"")
}
function handle(raw, ln,   t, s0, pos, a, rest, k, name) {
  t = raw; gsub(/[ \t]+/, " ", t); sub(/^ /, "", t)
  if (t == "") return
  s0 = nolit(t)
  if (!off("F1")) {
    if (match(s0, /(^|[^A-Za-z0-9_])(strcat|strcpy|strncat|strncpy|memcpy)[ \t]*\(/) && literal_mark(substr(t, RSTART)))
      hit("F1", ln, t)
    else if (t ~ F1_CONV_MARK || t ~ F1_MARK_CONV) hit("F1", ln, t)
  }
  if (!off("F2") && index(t, "%-*.*s")) hit("F2", ln, t)
  if (!off("F3") && has_word(s0, "wpe_fmt_shown_tail")) hit("F3", ln, t)
  if (!off("F4")) check_f4(t, ln)
  if (!off("F5")) check_f5(t, s0, ln)
  if (!off("F8")) check_f8(t, s0, ln)
  if (!off("F6")) {
    if (match(t, /(^|[^A-Za-z0-9_])wpe_fit_(path|start|end|line|around)[ \t]*\(/)) {
      split_call(t, RSTART + RLENGTH - 1)
      a = ARG[1]; gsub(/^[ \t&]+/, "", a)
      if (match(a, /^[A-Za-z_][A-Za-z0-9_]*/)) fitvars = fitvars " " substr(a, 1, RLENGTH) " "
    }
    if (fitvars != "" && match(t, /(^|[^A-Za-z0-9_])(e_pr_str_wsd|e_pr_nstr|e_pr_str)[ \t]*\(/)) {
      a = substr(t, RSTART + RLENGTH)
      gsub(/[^A-Za-z0-9_]/, " ", a)
      k = split(a, w6, " ")
      for (pos = 1; pos <= k; pos++)
        if (index(fitvars, " " w6[pos] " ")) { hit("F6", ln, t); break }
    }
  }
  if (!off("F7")) {
    if (match(s0, /(^|[^A-Za-z0-9_])wpe_fit_set_home[ \t]*\(/)) {
      if (!(file ~ /(^|\/)we_main\.c$/ && infn == "e_fit_home_start")) hit("F7", ln, "wpe_fit_set_home outside its one caller: " t)
    }
    for (name in N7) if (has_word(s0, name)) hit("F7", ln, name ": " t)
  }
}
BEGIN {
  n = split("MAXSCOL bx_right bx_left e_status_room room width maxw boxw keep cols", e, " ")
  for (k = 1; k <= n; k++) W4[e[k]] = 1
  n = split("width cols place MAXSCOL e_status_room maxw boxw bx_right bx_left", e, " ")
  for (k = 1; k <= n; k++) W5[e[k]] = 1
  conv = "%[-+ #0]*([0-9]+|\\*)?(\\.([0-9]+|\\*))?s"
  mark = "(\\.\\.\\.|\342\200\246|\\\\xe2\\\\x80\\\\xa6)"
  F1_CONV_MARK = "\"[^\"]*" conv mark
  F1_MARK_CONV = mark conv
  for (w in W4) W8[w] = 1
  for (w in W5) W8[w] = 1
  n = split("box_utf8_next box_clean_one palette_glyph palette_columns palette_put_control startcmd_is_format_char", e, " ")
  for (k = 1; k <= n; k++) N7[e[k]] = 1
}
FNR == 1 { blank_incom = 0; prepcont = 0; cur = ""; dir = ""; file = FILENAME; infn = ""; fitvars = ""; pacc = 0 }
{
  code = guard(blank_c($0, 1))
  if (code ~ /^}/) { infn = ""; fitvars = "" }
  else if (code ~ /^[A-Za-z_]/ && code !~ /[;=]/ && index(code, "(") > 0) {
    pre = substr(code, 1, index(code, "(") - 1)
    if (match(pre, /[A-Za-z_][A-Za-z0-9_]*[ \t]*$/)) {
      infn = substr(pre, RSTART, RLENGTH); sub(/[ \t]+$/, "", infn); fitvars = ""
    }
  }
  if (!off("F5")) {
    if (!pacc && code !~ /^[ \t]*#/ && nolit(code) ~ /WpeFitPart[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\[/) { pacc = 1; ptext = ""; pline = FNR }
    if (pacc) {
      ptext = ptext " " nolit(code)
      if (index(code, ";")) {
        pn = 0; tmp = ptext
        while (match(tmp, /WPE_FIT_(PATH|START|END)/)) { pn++; tmp = substr(tmp, RSTART + RLENGTH) }
        if (pn > 1) hit("F5", pline, "WpeFitPart initialiser with " pn " giving parts:" ptext)
        pacc = 0
      }
    }
  }
  if (prepcont || code ~ /^[ \t]*#/) {
    if (!prepcont) { dir = ""; dirline = FNR }
    piece = code
    cont = (piece ~ /\\[ \t]*$/)
    sub(/\\[ \t]*$/, "", piece)
    dir = dir " " piece
    prepcont = cont
    if (!cont) { handle(dir, dirline); dir = "" }
    next
  }
  rest = code
  if (cur == "") curline = FNR
  while (match(rest, /[;{}]/)) {
    stop = RSTART
    cur = cur " " substr(rest, 1, stop - 1)
    handle(cur, curline)
    cur = ""; curline = FNR
    rest = substr(rest, stop + 1)
  }
  if (rest !~ /^[ \t]*$/) { if (cur == "") curline = FNR; cur = cur " " rest }
}
'

# files FOLDER: every source the scan reads, one per line.  The owners are
# not read: they hold the constructs the rules refuse everywhere else.
files() {
  for f in "$1"/*.c "$1"/*.h; do
    [ -f "$f" ] || continue
    case $f in
      */we_fit.c|*/we_fit.h|*/we_fmt.c|*/we_fmt.h) continue ;;
      */*-protocol.c|*/*-protocol.h|*/config.h) continue ;;
    esac
    printf '%s\n' "$f"
  done
}

# run_scan LIST: one "FILE:LINE: RULE: statement" per hit over the files of
# LIST (one per line).
run_scan() {
  awk "$BLANK_C$PROGRAM" $1
}

# plant FOLDER: fake sources with one offender of each rule and the legal
# lines that look like one.  The names that start plant_ok_ must never be
# named; the names that start plant_f are named under the rule in them.
plant() {
  mkdir -p "$1/tests"
  cp "$SRCDIR/tests/blank-c.awk" "$1/tests/"
  cat > "$1/we_plant.c" <<'PLANT_EOF'
/* strcat(plant_ok_comment, "..."); wpe_fmt_shown_tail(plant_ok_comment, 1, "x"); */
static void plant_f1_cat(void) { strcat(plant_f1_cat, "..."); }
static void plant_f1_memcpy(void) { memcpy(plant_f1_memcpy, "...", 3); }
static void plant_f1_fmt(void) { snprintf(plant_f1_fmt, 9, "%.*s...", 4, "x"); }
static void plant_f1_lead(void) { snprintf(plant_f1_lead, 9, "...%s", "x"); }
static void plant_f1_split(void)
{
  snprintf(plant_f1_split, 9,
           "%s...", "x");
}
static void plant_ok_f1(void) { memcpy(plant_ok_f1, WPE_FMT_CUT_MARK, 3); }
static void plant_ok_f1_words(void) { snprintf(plant_ok_f1_words, 9, "%s ... and more...", "x"); }
static void plant_ok_f1_text(void) { say(plant_ok_f1_text, "Starting..."); }
static void plant_f2(void) { snprintf(plant_f2, 9, "%-*.*s", 5, 5, "x"); }
static void plant_f2_split(void)
{
  snprintf(plant_f2_split, 9, "%-*.*s",
           5, 5, "x");
}
static void plant_ok_f2(void) { snprintf(plant_ok_f2, 9, "%-5s %*s", "x", 3, "y"); }
static void plant_f3(void) { wpe_fmt_shown_tail(plant_f3, 9, "x"); }
static void plant_ok_f3(void) { printf("wpe_fmt_shown_tail plant_ok_f3"); wpe_fmt_shown_tails(plant_ok_f3, 9); }
static void plant_f4_room(void) { snprintf(plant_f4_room, 9, "%.*s", room, "x"); }
static void plant_f4_maxscol(void) { snprintf(plant_f4_maxscol, 9, "%s %.*s", "a", MAXSCOL - 4, "x"); }
static void plant_f4_bx(void) { snprintf(plant_f4_bx, 9, "%.*s", box->at.bx_right - 2, "x"); }
static void plant_f4_ex(void) { snprintf(plant_f4_ex, 9, "%.*s", e.x - 2, "x"); }
static void plant_f4_second(void) { snprintf(plant_f4_second, 9, "%d %.*s", len, width, "x"); }
static void plant_ok_f4(void) { snprintf(plant_ok_f4, 9, "%.*s", len, "x"); }
static void plant_ok_f4_later(void) { snprintf(plant_ok_f4_later, 9, "%.*s %d", len, "x", width); }
static void plant_ok_f4_pad(void) { snprintf(plant_ok_f4_pad, 9, "%5.*s", width, "x"); }
static void plant_f5_place(void) { wpe_fmt_shown(plant_f5_place, place, "%s", "x"); }
static void plant_f5_room(void) { wpe_fmt_shown(plant_f5_room, e_status_room() + 1, "%s", "x"); }
static void plant_f5_v(void) { wpe_fmt_vshown(plant_f5_v, cols, fmt, ap); }
static void plant_ok_f5(void) { wpe_fmt_shown(plant_ok_f5, room, "%s", "x"); wpe_fmt_shown(plant_ok_f5, n, "%s", width_text); }
static void plant_ok_f5_tail(void) { wpe_fmt_shown(plant_ok_f5_tail, n, "%d", width); }
WpeFitPart plant_f5_parts[] =
{
  {"a", WPE_FIT_PATH, 0},
  {"b", WPE_FIT_START, 0},
};
WpeFitPart plant_ok_parts[] = { {"a", WPE_FIT_KEEP, 0}, {"b", WPE_FIT_PATH, 0}, {"c", WPE_FIT_KEEP, 0} };
static void plant_f6(void)
{
  char plant_f6_buf[80];
  wpe_fit_path(plant_f6_buf, sizeof plant_f6_buf, "/a/b", 20, 0);
  e_pr_str(1, 2, plant_f6_buf, 3, 0, 0, 0, 0);
}
static void plant_f6_line(void)
{
  char plant_f6_row[80];
  WpeFit fit = wpe_fit_line(plant_f6_row, sizeof plant_f6_row, 20, parts, 2);
  e_pr_nstr(1, 2, fit.cells, plant_f6_row, 3, 0);
  e_pr_str_wsd(1, 2, plant_f6_row, 3, 0, 0, 0, 0, 0);
}
static void plant_ok_f6(void)
{
  char plant_ok_f6_buf[80];
  wpe_fit_start(plant_ok_f6_buf, sizeof plant_ok_f6_buf, "words", 20);
  e_pr_text(1, 2, plant_ok_f6_buf, 3, 0, 0);
  e_pr_str(1, 2, plant_ok_f6_other, 3, 0, 0, 0, 0);
}
static void plant_ok_f6_elsewhere(void)
{
  e_pr_str(1, 2, plant_ok_f6_buf, 3, 0, 0, 0, 0);
}
static void plant_f1_prec(void) { snprintf(plant_f1_prec, 99, "%.40s...", "x"); }
static void plant_f1_u2026(void) { strcat(plant_f1_u2026, "\xe2\x80\xa6"); }
static void plant_f1_u2026_fmt(void) { snprintf(plant_f1_u2026_fmt, 99, "%.*s\xe2\x80\xa6", 4, "x"); }
static void plant_ok_f1_u2026(void) { say(plant_ok_f1_u2026, "Loading\xe2\x80\xa6"); }
static void plant_f5_snprintf(void) { snprintf(plant_f5_snprintf, cols - 2, "%s" WPE_FMT_CUT_MARK, path); }
static void plant_f5_strncpy(void) { strncpy(plant_f5_strncpy, path, maxw); }
static void plant_f5_memcpy(void) { memcpy(plant_f5_memcpy, path, at->bx_right - at->bx_left); }
static void plant_ok_f5_copy(void) { snprintf(plant_ok_f5_copy, room, "%s", width_text); memcpy(plant_ok_f5_copy, path, keep); strncpy(plant_ok_f5_copy, s, sizeof width); }
static void plant_f8_index(void) { if ((int)strlen(plant_f8_index) > width) plant_f8_index[width - 3] = '\0'; }
static void plant_f8_strlen(const char *p) { plant_f8_strlen = p + strlen(p) - (size_t)maxw; }
static void plant_f8_memmove(void) { memmove(plant_f8_memmove, plant_f8_memmove + len - cols, 4); }
static void plant_f8_member(char *b) { plant_f8_member = b + s->len - o->width; }
static void plant_f8_room(void) { memmove(plant_f8_room, plant_f8_room + len - (size_t)room, room + 1); }
static void plant_ok_f8(char *b) { b[room] = '\0'; b[keep] = 0; b[width] = 'x'; grid[j * MAXSCOL + i] = 0; b[len + (width - cells)] = '\0'; plant_ok_f8 = b + len - n; }
static void plant_f7_home(void) { wpe_fit_set_home(plant_f7_home); }
static int plant_f7_names(void) { return box_utf8_next(plant_f7_names) + box_clean_one(0) + palette_glyph(0) + palette_columns(0) + palette_put_control(0) + startcmd_is_format_char(0); }
PLANT_EOF
  # U+2026 written as itself: kept out of this file, which stays ASCII.
  printf 'static void plant_f1_raw(void) { strcat(plant_f1_raw, "\342\200\246"); }\n' >> "$1/we_plant.c"
  cat > "$1/we_main.c" <<'PLANT_EOF'
static void e_fit_home_start(void)
{
  if (plant_ok_f7_none)
  {
    wpe_fit_set_home(NULL);
    return;
  }
  wpe_fit_set_home(plant_ok_f7_home);
}
PLANT_EOF
  cat > "$1/we_fit.c" <<'PLANT_EOF'
static void plant_ok_owner(void) { strcat(plant_ok_owner, "..."); snprintf(plant_ok_owner, 9, "%-*.*s", 5, 5, "x"); wpe_fmt_shown_tail(plant_ok_owner, 9, "x"); }
PLANT_EOF
  cat > "$1/we_fmt.c" <<'PLANT_EOF'
static void plant_ok_fmt_owner(void) { wpe_fmt_shown_tail(plant_ok_fmt_owner, 9, "x"); }
PLANT_EOF
}

# want_hit RULE NAME: the planted NAME is named under RULE.
want_hit() {
  if ! grep -q -- ": $1: .*$2" "$WORK/found.txt"; then
    echo "check-path-fit: SELFTEST FAILED, not named by $1: $2"
    missing=1
  fi
}

selftest() {
  . "$(dirname "$0")/workdir.sh"
  work_dir path-fit 1
  plant "$WORK"
  run_scan "$(files "$WORK")" > "$WORK/found.txt"
  missing=0
  for name in plant_f1_cat plant_f1_memcpy plant_f1_fmt plant_f1_lead plant_f1_split plant_f1_prec plant_f1_u2026 plant_f1_u2026_fmt plant_f1_raw; do
    want_hit F1 "$name"
  done
  for name in plant_f2 plant_f2_split; do
    want_hit F2 "$name"
  done
  want_hit F3 plant_f3
  for name in plant_f4_room plant_f4_maxscol plant_f4_bx plant_f4_ex plant_f4_second; do
    want_hit F4 "$name"
  done
  for name in plant_f5_place plant_f5_room plant_f5_v plant_f5_parts plant_f5_snprintf plant_f5_strncpy plant_f5_memcpy; do
    want_hit F5 "$name"
  done
  for name in plant_f8_index plant_f8_strlen plant_f8_memmove plant_f8_member plant_f8_room; do
    want_hit F8 "$name"
  done
  for name in plant_f6_buf plant_f6_row; do
    want_hit F6 "$name"
  done
  want_hit F7 "wpe_fit_set_home outside its one caller: wpe_fit_set_home(plant_f7_home)"
  for name in box_utf8_next box_clean_one palette_glyph palette_columns palette_put_control startcmd_is_format_char; do
    want_hit F7 "$name:"
  done
  if grep -q "plant_ok_" "$WORK/found.txt"; then
    echo "check-path-fit: SELFTEST FAILED, a legal line was named:"
    grep "plant_ok_" "$WORK/found.txt"
    missing=1
  fi
  if grep -q -E "we_fit[.]c|we_fmt[.]c" "$WORK/found.txt"; then
    echo "check-path-fit: SELFTEST FAILED, an owner's file was read"
    missing=1
  fi
  if [ $missing -ne 0 ]; then
    cat "$WORK/found.txt"
    exit 1
  fi
  echo "check-path-fit: selftest ok ($(wc -l < "$WORK/found.txt" | tr -d ' ') planted offences named)"
}

selftest
if [ $SELFTEST -eq 1 ]; then
  exit 0
fi

# judge ALLOWFILE FOUND SKIP: what is left of the scan's lines once the lines
# of ALLOWFILE ("RULE|file|fragment|count|site") are taken off, and the allow
# lines that name more than the scan finds.  SKIP is the number of an allow
# line to leave out (0: none).
judge() {
  printf '%s\n' "$2" | awk -v allow="$1" -v skip="$3" '
    BEGIN {
      while ((getline line < allow) > 0) {
        if (line ~ /^[ \t]*#/ || line ~ /^[ \t]*$/) continue
        seen++
        if (seen == skip) continue
        n = split(line, f, "|")
        if (n < 5 || f[1] == "" || f[2] == "" || f[3] == "" || f[4] !~ /^[1-9][0-9]*$/ || f[5] == "") {
          print "bad line in the allow file: " line; continue
        }
        na++; arule[na] = f[1]; afile[na] = f[2]; afrag[na] = f[3]; acount[na] = f[4] + 0
        aused[na] = 0; aline[na] = line
      }
    }
    NF == 0 { next }
    {
      hit = 0; matched = 0
      for (k = 1; k <= na && !hit; k++) {
        at = index($0, afile[k] ":")
        if (at == 0 || (at > 1 && substr($0, at - 1, 1) != "/")) continue
        if (index($0, ": " arule[k] ": ") == 0 || !index($0, afrag[k])) continue
        matched = 1
        if (aused[k] < acount[k]) { aused[k]++; hit = 1 }
      }
      if (!hit && matched) print "more than its allow count: " $0
      else if (!hit) print
    }
    END { for (k = 1; k <= na; k++) if (aused[k] < acount[k]) print "stale allow line, lower its count or delete it: " aline[k] }'
}

FOUND=$(run_scan "$(files "$SRCDIR")")
OFFENDERS=$(judge "$ALLOW" "$FOUND" 0)
if [ -n "$OFFENDERS" ]; then
  echo "check-path-fit: a text is cut for its width by hand, or an allow line is stale:"
  printf '%s\n' "$OFFENDERS"
  exit 1
fi

# Every allow line holds something up: with any one of them off the scan
# names a hit.  A line that held nothing would be a line to delete.
LINES=$(grep -c -v -E '^[ 	]*(#|$)' "$ALLOW")
K=1
while [ "$K" -le "$LINES" ]; do
  if [ -z "$(judge "$ALLOW" "$FOUND" "$K")" ]; then
    echo "check-path-fit: allow line $K holds nothing up: delete it"
    exit 1
  fi
  K=$((K + 1))
done
echo "check-path-fit: ok, $LINES allow lines, every other source fits by cells"
