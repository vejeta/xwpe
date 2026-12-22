#!/bin/sh
# check-debug-place.sh -- a file name in a command to a debugger has one owner.
#
# A debugger reads "file:line" with its own reader and each splits a name
# somewhere (gdb at a colon, a comma or a blank before a keyword; pdb at a
# comma and at ";;"; the legacy debuggers at a blank).  The one function that
# writes a place for a debugger is e_d_cmd_place (we_debpath.c): it writes
# the form that debugger keeps whole, or refuses the name with a sentence.
# A site that puts a file name next to a line number itself is how one name
# was set in the wrong place by one debugger and not at all by another.
#
#   check-debug-place.sh [--allow FILE] [--srcdir DIR] [--list]
#
# The scanned files are every top level source that calls a function that
# sends to a debugger (e_d_send_cmd, e_d_write_cmd, e_d_pipe_write,
# e_d_ga_send), so a new we_deb*.c file is scanned as soon as it sends.  A
# statement is read whole (a call over several lines is one), comments are
# not read, and string literals written next to each other are one literal.
#
#  1. Shape.  A literal that holds %s followed by ":" and a number or an
#     integer conversion (%d %u %i %ld %lu %zu), or that ends in "%s:" (the
#     number comes from a macro), or holds "%s:%s", is a place written by
#     hand; so is strcat or strncat in such a file.
#  2. Operands.  A formatting call (snprintf, sprintf, wpe_fmt_*) that is
#     given a name a place is made of (the breakpoint list's files, the Go
#     to cursor target, the window's name, a removal's file, and the locals
#     place, path, cls and where) with a format that is more than a plain
#     "%s" copy.
#  3. The owner.  we_debug.c includes we_debpath.h and calls e_d_cmd_place
#     (through e_d_place_of); when the object file is built it imports the
#     symbol, so a tree that went back to its own formats fails here.
#  4. A refusal is read.  A call whose result says the debugger cannot be
#     told the name (e_d_place_of, e_d_place_verb, e_d_cmd_place, the
#     backend's brk_add_cmd, brk_remove_cmd, start_brk_cmd, cursor_brk_cmd,
#     e_d_gsdb_file_first, e_d_brk_line_cmd, e_d_jdb_send_live) is never a
#     statement of its own, with or without a cast to void: its result is
#     ignored there, and a refusal would go on as if the command had been
#     sent.  A site where that is right is listed with its reason.
#
# Lines that are kept (a row shown to the user, a copy, a symbol that is not a
# place) are listed in the allow file with their reason; a count may only
# fall, and a line that matches nothing fails as stale.  Each rule has
# canaries: the script plants an offender in a copy of the sources and fails
# when the rule does not name it, so a scanner gone blind fails instead of
# passing.
#
# --list prints what rules 1 and 2 found, as allow lines.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
ALLOW=
LIST=0
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    --list) LIST=1 ;;
    *) echo "check-debug-place: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/debug-place.allow

OWNER_SOURCE=we_debpath.c
OWNER_HEADER=we_debpath.h
OWNER_CALL=e_d_cmd_place
ENGINE_SOURCE=we_debug.c
ENGINE_OBJECT=we_debug.o
# Functions that send to a debugger: a source that calls one is scanned.
SENDERS='e_d_send_cmd|e_d_write_cmd|e_d_pipe_write|e_d_ga_send'
# Names a place is made of (rule 2).
OPERANDS='e_d_sbrpts\[|e_d_cursor_brk\.(file|path)|e_d_goto_target\.file|e_d_file([^A-Za-z0-9_]|$)|e_d_brk_gone\[|->file([^A-Za-z0-9_]|$)|e_d_gb_late\.file|e_d_gsdb\.file|(^|[^A-Za-z0-9_.>])(place|path|cls|where)([^A-Za-z0-9_]|$)'
FORMATTERS='(snprintf|sprintf|wpe_fmt_[a-z_]+)[[:space:]]*\('
# Calls whose result is a refusal (rule 4).
REFUSALS='e_d_place_of|e_d_place_verb|e_d_cmd_place|brk_add_cmd|brk_remove_cmd|start_brk_cmd|cursor_brk_cmd|e_d_gsdb_file_first|e_d_brk_line_cmd|e_d_jdb_send_live'

. "$(dirname "$0")/workdir.sh"
work_dir debug-place $BAD
: > "$WORK/problems"

problem() { echo "$*" >> "$WORK/problems"; }

# The sources as they are now: the end of the script checks that no canary
# changed one.
SUMS_BEFORE=$(cksum "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null)

# strip_comments FILE - the file's lines with comments blanked, string
# literals kept, one output line per input line.  The answer depends on the
# bytes of the file only, so it is made once for each content: the scans of
# the canaries read copies of the tree that differ in one file, and reading
# every file character by character again for each of them took minutes.
strip_comments() {
  sc_key=$(cksum < "$1" | awk '{ print $1 "-" $2 }')
  mkdir -p "$WORK/strip"
  if [ ! -f "$WORK/strip/$sc_key" ]; then
    strip_comments_read "$1" > "$WORK/strip/$sc_key.$$" &&
      mv "$WORK/strip/$sc_key.$$" "$WORK/strip/$sc_key"
  fi
  cat "$WORK/strip/$sc_key"
}

strip_comments_read() {
  awk '
    BEGIN { incom = 0 }
    {
      line = $0; out = ""; n = length(line); i = 1; instr = 0
      while (i <= n) {
        c = substr(line, i, 1); d = substr(line, i, 2)
        if (incom) { if (d == "*/") { incom = 0; i += 2 } else i++; continue }
        if (instr) {
          out = out c
          if (c == "\\") { out = out substr(line, i + 1, 1); i += 2; continue }
          if (c == "\"") instr = 0
          i++; continue
        }
        if (d == "/*") { incom = 1; i += 2; continue }
        if (d == "//") break
        if (c == "\"") instr = 1
        out = out c; i++
      }
      print out
    }' "$1"
}

# statements FILE - "line|text" for each statement of the stripped file: the
# lines of a call over several lines joined by one blank, adjacent string
# literals joined into one, the line being the statement's first.
statements() {
  awk '
    function flush() {
      if (text != "") {
        s = text
        while (s ~ /"[ \t]+"/) sub(/"[ \t]+"/, "", s)
        sub(/^else +/, "", s)
        gsub(/\|/, "!", s)
        print start "|" s
      }
      text = ""; depth = 0
    }
    {
      line = $0
      sub(/^[ \t]+/, "", line); sub(/[ \t]+$/, "", line)
      if (line == "") next
      if (text == "") start = NR
      text = (text == "" ? line : text " " line)
      t = line; gsub(/"([^"\\]|\\.)*"/, "", t); gsub(/\047([^\047\\]|\\.)*\047/, "", t)
      o = gsub(/\(/, "(", t); c = gsub(/\)/, ")", t)
      depth += o - c
      if (depth <= 0 && (line ~ /[;{}]$/ || line ~ /^#/ || line ~ /^\/\*/)) flush()
    }
    END { flush() }' "$1"
}

# scanned DIR - the top level sources that send to a debugger, one per line.
scanned() {
  # A call that is not in the raw text is not in the stripped text either, so
  # one grep over every file leaves only the few that need the comment strip.
  for f in $(grep -l -E "(^|[^A-Za-z0-9_])($SENDERS)[[:space:]]*\(" "$1"/*.c 2>/dev/null); do
    [ -f "$f" ] || continue
    case ${f##*/} in "$OWNER_SOURCE") continue ;; esac
    strip_comments "$f" | grep -q -E "(^|[^A-Za-z0-9_])($SENDERS)[[:space:]]*\(" &&
      echo "${f##*/}"
  done
}

# scan_tree DIR OUT ALLOWED - run the rules on the sources under DIR; the
# findings go to OUT, one per line; rules 1 and 2's counts to OUT.found.
# ALLOWED is a file of "rule file key count" lines (key without blanks).
scan_tree() {
  dir=$1; out=$2; allowed=$3
  t=$(mktemp -d "$WORK/scan.XXXXXX")
  : > "$out"; : > "$out.hits"
  scanned "$dir" > "$t/files"
  if [ ! -s "$t/files" ]; then
    echo "R0: no source sends to a debugger (the scan is blind)" >> "$out"
  fi
  while IFS= read -r rel; do
    strip_comments "$dir/$rel" > "$t/stripped"
    statements "$t/stripped" > "$t/stmts"

    # 1. a place written by hand
    awk -F'|' -v rel="$rel" '
      {
        line = $1; s = substr($0, length($1) + 2)
        if (s ~ /%[-+ #0-9.*]*s(\\")?:(%[0-9]*(l|ll|z|h)?[diu]|[0-9])/ ||
            s ~ /%[-+ #0-9.*]*s(\\")?:"/ || s ~ /%[-+ #0-9.*]*s(\\")?:%s/ ||
            s ~ /(^|[^A-Za-z0-9_])(strcat|strncat)[ \t]*\(/)
          print "R1|" rel "|" line "|" s
      }' "$t/stmts" >> "$out.hits"

    # 2. a formatting call given a name a place is made of
    # (the patterns travel in the environment: awk -v would eat their
    # backslashes)
    FORMATTERS=$FORMATTERS OPERANDS=$OPERANDS awk -F'|' -v rel="$rel" '
      BEGIN { fmt = ENVIRON["FORMATTERS"]; ops = ENVIRON["OPERANDS"] }
      {
        line = $1; s = substr($0, length($1) + 2)
        if (s !~ fmt) next
        if (s !~ ops) next
        if (match(s, /"([^"\\]|\\.)*"/) && substr(s, RSTART, RLENGTH) == "\"%s\"") next
        print "R2|" rel "|" line "|" s
      }' "$t/stmts" >> "$out.hits"

    # 4. a refusal that is not read: the call is a statement of its own
    awk -F'|' -v rel="$rel" -v calls="$REFUSALS" '
      {
        line = $1; s = substr($0, length($1) + 2)
        re = "^((else +)?(if|while|for) *\\(.*\\) +|else +)?(\\(void\\) *)?(e_d_ga\\.be->|be->)?(" calls ")[ \t]*\\("
        if (s ~ re)
          print "R4|" rel "|" line "|" s
      }' "$t/stmts" >> "$out.hits"
  done < "$t/files"

  # Rule 1, 2 and 4 hits, counted against the allow file.
  awk -F'|' '$1 == "R1" || $1 == "R2" || $1 == "R4" {
      key = $4; gsub(/[ \t]+/, "", key)
      print $1, $2, key }' "$out.hits" > "$out.raw"
  awk '
    FILENAME == ARGV[1] { al[$1 " " $2 " " $3] = $4; next }
    { got[$1 " " $2 " " $3]++ ; first[$1 " " $2 " " $3] = $0 }
    END {
      for (k in got) {
        if (!(k in al)) { split(k, p, " ")
          if (p[1] == "R1") print "R1: " p[2] ": a place is written by hand (use e_d_cmd_place), or list it with its reason: " substr(p[3], 1, 90)
          else if (p[1] == "R4") print "R4: " p[2] ": the result of a call that can refuse a name is ignored (a cast to void included), or list it with its reason: " substr(p[3], 1, 90)
          else print "R2: " p[2] ": a name a place is made of goes into a format other than a plain copy (use e_d_cmd_place), or list it with its reason: " substr(p[3], 1, 90)
        }
        else if (got[k] + 0 > al[k] + 0) { split(k, p, " "); print p[1] ": " p[2] ": " got[k] " line(s), the allow file says " al[k] ": " substr(p[3], 1, 70) }
        else if (got[k] + 0 < al[k] + 0) { split(k, p, " "); print p[1] ": " p[2] ": " got[k] " line(s), lower the allow line from " al[k] ": " substr(p[3], 1, 70) }
      }
      for (k in al) if (!(k in got)) print "R1/R2/R4: stale allow line, delete it: " k
    }' "$allowed" "$out.raw" >> "$out"
  sort "$out.raw" | uniq -c | awk '{ print $2 "|" $3 "|" $4 "|" $1 "|reason" }' > "$out.found"

  # 3. the owner is the one the engine calls
  if [ ! -f "$dir/$OWNER_SOURCE" ] || ! strip_comments "$dir/$OWNER_SOURCE" |
       grep -q -E "(^|[^A-Za-z0-9_])$OWNER_CALL[[:space:]]*\("; then
    echo "R3: $OWNER_SOURCE does not define $OWNER_CALL (the owner is gone)" >> "$out"
  fi
  if ! strip_comments "$dir/$ENGINE_SOURCE" | grep -q "#[[:space:]]*include[[:space:]]*\"$OWNER_HEADER\""; then
    echo "R3: $ENGINE_SOURCE does not include $OWNER_HEADER" >> "$out"
  fi
  if ! strip_comments "$dir/$ENGINE_SOURCE" |
       grep -q -E "(^|[^A-Za-z0-9_])$OWNER_CALL[[:space:]]*\("; then
    echo "R3: $ENGINE_SOURCE never calls $OWNER_CALL: no place is written by the owner" >> "$out"
  fi
  if [ -f "$dir/$ENGINE_OBJECT" ] && command -v nm > /dev/null 2>&1 &&
     [ "$dir" = "$SRCDIR" ]; then
    nm "$dir/$ENGINE_OBJECT" 2>/dev/null | grep -q -E "[[:space:]]U[[:space:]]+$OWNER_CALL\$" ||
      echo "R3: $ENGINE_OBJECT does not import $OWNER_CALL" >> "$out"
  fi
  rm -rf "$t"
}

# sums - the checksum of every source the checks read, in a fixed order.
sums() {
  cksum "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null
}

# read_only_sources - one read-only copy of the sources, made once.  A tree
# of a canary links to it and never to the real sources, so a write through
# a link fails (the copy has no write permission) and cannot reach the
# user's tree.
read_only_sources() {
  [ -d "$WORK/ro" ] && return 0
  mkdir "$WORK/ro" || return 1
  for f in "$SRCDIR"/*.c "$SRCDIR"/*.h; do
    [ -f "$f" ] && cat "$f" > "$WORK/ro/${f##*/}"
  done
  chmod a-w "$WORK"/ro/* 2>/dev/null
  return 0
}

# copy_tree DIR - a tree of the sources, each file a link to the read-only
# copy.  A canary changes a file only through plant_line or own_file.
copy_tree() {
  mkdir -p "$1"
  read_only_sources
  for f in "$WORK"/ro/*; do [ -f "$f" ] && ln -s "$f" "$1/"; done
}

# own_file TREE FILE - FILE of the tree as a file of its own, with the
# permissions to be changed.
own_file() {
  rm -f "$1/$2"
  cat "$WORK/ro/$2" > "$1/$2"
}

# plant_line TREE FILE LINE - the one way a canary adds a line to a source.
plant_line() {
  own_file "$1" "$2"
  printf '%s\n' "$3" >> "$1/$2"
}

# canary RULE FILE LINE - the rule must name the offender planted in a copy.
canary() {
  rule=$1; file=$2; line=$3
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  if [ ! -f "$WORK/copy/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_line "$WORK/copy" "$file" "$line"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind): $line"
}

# canary_without CALL - the owner call removed from a copy of the engine must
# be named by rule 3.
canary_without() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/$ENGINE_SOURCE"
  grep -v "$OWNER_CALL" "$SRCDIR/$ENGINE_SOURCE" > "$WORK/copy/$ENGINE_SOURCE"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q '^R3:' "$WORK/canary.out" ||
    problem "canary R3: an engine that never calls $OWNER_CALL was not named"
}

# --- the allow file: rule|file|key|count|reason; key has no blank ---
: > "$WORK/allowed"
if [ -f "$ALLOW" ]; then
  awk -F'|' '
    /^[ \t]*(#|$)/ { next }
    {
      if (NF < 5 || $4 !~ /^[0-9]+$/ || $5 == "") { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1; next }
      key = $1 " " $2 " " $3
      if (key in seen) { print "duplicate allow line for " key > "/dev/stderr"; bad = 1; next }
      seen[key] = 1
      print $1, $2, $3, $4
    }
    END { exit bad }' "$ALLOW" > "$WORK/allowed" ||
    problem "the allow file $ALLOW has malformed or duplicate lines"
else
  problem "no allow file at $ALLOW"
fi

if [ ! -f "$SRCDIR/$ENGINE_SOURCE" ] || [ ! -f "$SRCDIR/$OWNER_SOURCE" ]; then
  problem "canary: $ENGINE_SOURCE or $OWNER_SOURCE not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/real.out" "$WORK/allowed"
  cat "$WORK/real.out" >> "$WORK/problems"
  if [ $LIST -eq 1 ]; then
    cat "$WORK/real.out.found"
    exit 0
  fi
  # 1. each spelling of a place written by hand
  canary R1 we_debug.c 'static void own_a(char *c, int l) { snprintf(c, 9, "b %s:%d", c, l); }'
  canary R1 we_debug.c 'static void own_b(char *c, int l) { snprintf(c, 9, "b %s" ":%d", c, l); }'
  canary R1 we_debug.c 'static void own_c(char *c, long l) { snprintf(c, 9, "b %s:%ld", c, l); }'
  canary R1 we_debug.c 'static void own_d(char *c, unsigned l) { snprintf(c, 9, "b %s:%u", c, l); }'
  canary R1 we_debug.c 'static void own_e(char *c, int l) { snprintf(c, 9, "b %s:%i", c, l); }'
  canary R1 we_debug.c 'static void own_f(char *c) { snprintf(c, 9, "b \"%s\":7", c); }'
  canary R1 we_debug.c 'static void own_g(char *c) { snprintf(c, 9, "b %s:" E_D_LINE, c); }'
  canary R1 we_debug.c 'static void own_h(char *c, const char *l) { snprintf(c, 9, "%s:%s", c, l); }'
  canary R1 we_debug.c 'static void own_i(char *c) { strcat(c, ":7"); }'
  canary R1 we_debug.c 'static void own_j(char *c, int l) { snprintf(c,
    9, "stop at %s:%d", c, l); }'
  canary R1 we_debug.c 'static void own_j2(char *c, int l, const char *name) { snprintf(c, 9, "b %.*s:%d", 9, name, l); }'
  canary R1 we_debug.c 'static void own_j3(char *c, int l, const char *name) { snprintf(c, 9, "b %-s:%d", name, l); }'
  # 2. a name a place is made of, in a format of its own, among them the
  #    locals the first design missed
  canary R2 we_debug.c 'static void own_k(char *c) { snprintf(c, 9, "stop at %s", e_d_cursor_brk.path); }'
  canary R2 we_debug.c 'static void own_l(char *c) { snprintf(c, 9, "b %s", e_d_sbrpts[0]); }'
  canary R2 we_debug.c 'static void own_m(char *c, const char *place) { snprintf(c, 9, "b %s", place); }'
  canary R2 we_debug.c 'static void own_n(char *c, const char *cls) { snprintf(c, 9, "stop at %s", cls); }'
  canary R2 we_debug.c 'static void own_o(char *c, const char *where) { snprintf(c, 9, "b %s", where); }'
  canary R2 we_debug.c 'static void own_p(char *c) { snprintf(c, 9, "b %s", e_d_gb_late.file); }'
  canary R2 we_debug.c 'static void own_q(char *c) { snprintf(c, 9, "e %s", e_d_gsdb.file); }'
  canary R2 we_debug.c 'static void own_r(char *c, E_D_BRK_GONE *g) { snprintf(c, 9, "clear %s", g->file); }'
  # 2 also scans a new source that sends: a file of its own is read.
  rm -rf "$WORK/newsrc"
  copy_tree "$WORK/newsrc"
  printf '%s\n' 'int e_d_new_send(void) { return e_d_send_cmd("x"); }' \
                'static void own_s(char *c, int l) { snprintf(c, 9, "b %s:%d", c, l); }' \
    > "$WORK/newsrc/we_debnew.c"
  scan_tree "$WORK/newsrc" "$WORK/canary.out" "$WORK/allowed"
  grep -q '^R1:' "$WORK/canary.out" ||
    problem "canary R1: a place written in a new source that sends to a debugger was not named"
  # 3. an engine that no longer calls the owner
  canary_without
  # 4. a refusal that is not read
  canary R4 we_debug.c 'static void own_t(char *c)
{
 e_d_ga.be->brk_add_cmd(0, c, 9);
}'
  canary R4 we_debug.c 'static void own_u(char *c)
{
 e_d_place_verb("b %s", 0, c, 1, c, 9);
}'
  canary R4 we_debug.c 'static void own_v(char *c, int x)
{
 if (x)
  e_d_gsdb_file_first(c, c, 9);
}'
  canary R4 we_debug.c 'static void own_w(char *c)
{
 (void)e_d_place_verb("b %s", 0, c, 1, c, 9);
}'
  canary R4 we_debug.c 'static void own_x(char *c)
{
 (void) e_d_ga.be->brk_add_cmd(0, c, 9);
}'
  # An allow line that matches nothing must be named stale.
  cp "$WORK/allowed" "$WORK/allowed.stale"
  echo "R1 we_debug.c nosuchplace 1" >> "$WORK/allowed.stale"
  scan_tree "$SRCDIR" "$WORK/stale.out" "$WORK/allowed.stale"
  grep -q '^R1/R2/R4: stale allow line' "$WORK/stale.out" ||
    problem "canary: an allow line that matches nothing was not named stale"
fi

[ "$(sums)" = "$SUMS_BEFORE" ] ||
  problem "the sources under $SRCDIR changed while the check ran (a canary wrote into them)"

if [ -s "$WORK/problems" ]; then
  echo "check-debug-place: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-debug-place: ok ($(wc -l < "$WORK/real.out.found" | tr -d ' ') listed line(s), 4 rules, 28 canaries)"
exit 0
