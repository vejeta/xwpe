#!/bin/sh
# check-toolcall-owner.sh -- a model's tool line has one owner.
#
# we_ai_toolcall.c takes the line whole, caps it, splits it and names what a
# refusal says.  The class of defect it closes is "a line cut by a fixed
# array": a helper handed a room that cuts the model's text to it, so a long
# command or path runs shortened.  Code that fills an array of its own with a
# model's text, or compares the marker by hand, is how that came back; this
# check names it wherever it is written.
#
#   check-toolcall-owner.sh [--allow FILE] [--srcdir DIR] [--selftest]
#
# Scope: the top-level we_ai*.c sources except the owner; comments are
# blanked first.  Rules, each with a canary (--selftest, and every run):
#
#  T1 The removed words stay gone.  The names the old copy routines and their
#     bounds had are named in no source and no test.
#  T2 No raw store into a fixed array.  A memcpy, memmove, strcpy, strncpy,
#     strcat or strncat whose first argument is, or an element store
#     name[...] = whose name is, a char array declared in that function or at
#     file scope.  The rule does not know which array carries a model's text,
#     so a new array filled by hand fails wherever it is written.
#  T3 No raw store through a parameter.  A function that takes a char *
#     parameter and stores through it with a call of T2, an element store or
#     *name = : a helper handed a room, that cuts to it.
#  T4 The outcome is read.  A call of wpe_tool_line_take or
#     ai_tool_command_build never stands as a statement of its own: the
#     result is tested or kept, so a refused line cannot run as if taken.
#  T6 One reader of the marker.  AI_TOOL_PREFIX, WPE_TOOL_MARKER, or the
#     literal "TOOL " handed to a comparison, outside the owner, unless the
#     allow file lists the function (the stream's display decisions).
#  T7 One reader of the wire.  The keys "tool_calls", "tool_call_id" and
#     "input_json_delta" stand in we_ai_toolwire.c and in no other source.
#
# The allow file, tests/toolcall-owner.allow, has lines
#   rule|file|function|name|count|kind|why
# counted, which may only fall: a line the scan no longer finds, or a count
# above what the function does, is stale and fails.  kind is sized (the
# destination was made at the source's length in the same function), fixed
# (the source is a literal or a number of known width), checked (the length
# is tested against the room and a longer source is refused, never cut),
# display (T6: a function that decides what the pane shows) or open (a site
# in the tree that has no kind yet: a finding, counted, never added to).
# There is no kind for "cut".
#
# Limit, said plainly: a store through a pointer that is not a parameter, to
# an array another function owns, is not seen; the rows of
# tests/test_ai_tool_line.py are the net for that.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
ALLOW=
SELFTEST=0
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-toolcall-owner: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/toolcall-owner.allow

OWNER=we_ai_toolcall.c
COPIES='memcpy memmove strcpy strncpy strcat strncat'
TAKERS='wpe_tool_line_take ai_tool_command_build'
# The words the owner replaced.  A word joins this list in the pass that
# removes it: ai_copy_bounded, AI_URL_QUERY_MAX, AI_URL_MAX,
# AI_AGENT_ARG_LINE_MAX and AI_AGENT_PREAMBLE_MAX still stand for the display
# and the web, and join it there.
GONE='ai_tool_line_copy ai_plan_first_line ai_split_tool AI_TOOL_LINE_MAX AI_TOOL_ARG_QUOTED_MAX AI_TOOL_CMD_MAX AI_TOOL_PREFIX AI_TOOL_PREFIX_LEN'

. "$(dirname "$0")/workdir.sh"
work_dir toolcall-owner $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$HERE/blank-c.awk")

# scan_file FILE BASE - write to stdout the hits of one source file, tab
# separated: H, rule, file, function, name, line.  BASE is the file's name (a
# canary scans a changed copy that keeps the name of the original).
scan_file() {
  awk -v file="$2" -v copies="$COPIES" -v takers="$TAKERS" \
      "$BLANK_C"'
    BEGIN {
      n_c = split(copies, want_c, " ")
      n_t = split(takers, want_t, " ")
      fn = ""; in_struct = 0; in_head = 0
    }
    FNR == 1 { blank_incom = 0 }

    # header_name - the function a header line defines.
    function header_name(line,   head, parts, k) {
      head = line
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }

    # note_params - the char * parameters (not const, not char **) of the
    # header text, set in param[].
    function note_params(text,   inner, n, pieces, k, last, ids) {
      for (k in param) delete param[k]
      inner = text
      sub(/^[^(]*\(/, "", inner)
      sub(/\)[^)]*$/, "", inner)
      n = split(inner, pieces, ",")
      for (k = 1; k <= n; k++) {
        if (pieces[k] ~ /const/ || pieces[k] ~ /\*[ \t]*\*/) continue
        if (pieces[k] !~ /char[ \t]*\*[ \t]*[A-Za-z_]/) continue
        sub(/[ \t]*\[.*$/, "", pieces[k])
        last = split(pieces[k], ids, /[^A-Za-z0-9_]+/)
        if (ids[last] == "") last--
        param[ids[last]] = 1
      }
    }

    # note_arrays - a char array declared on the line: file scope and struct
    # members go to global[], those inside a function to local[].
    function note_arrays(line,   rest, name) {
      rest = line
      while (match(rest, /(^|[^A-Za-z0-9_])char[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\[/)) {
        name = substr(rest, RSTART, RLENGTH)
        sub(/^[^c]*char[ \t]+/, "", name)
        sub(/[ \t]*\[$/, "", name)
        if (fn == "" || in_struct) global[name] = 1
        else local[name] = 1
        rest = substr(rest, RSTART + RLENGTH)
      }
    }

    # lvalue_name - the name a first argument stores into: casts, & and any
    # offset or index dropped, the last member of a -> or . chain kept.
    function lvalue_name(arg,   k, ids) {
      gsub(/\([^()]*\)/, "", arg)
      gsub(/[ \t&*]/, "", arg)
      sub(/[^A-Za-z0-9_>.-].*$/, "", arg)
      sub(/\[.*$/, "", arg)
      sub(/[+-]+$/, "", arg)
      k = split(arg, ids, /->|\./)
      return ids[k]
    }

    # hit - one offence of rule R (T2 for an array, T3 for a parameter).
    function hit(name, how) {
      if (name in param) printf "H\tT3\t%s\t%s\t%s\t%d\n", file, fn, name, NR
      else if ((name in local) || (name in global))
        printf "H\tT2\t%s\t%s\t%s\t%d\n", file, fn, name, NR
    }

    # note_copies - each raw copy call of the line.
    function note_copies(line,   j, rest, args, re) {
      for (j = 1; j <= n_c; j++) {
        if (!index(line, want_c[j])) continue
        re = "(^|[^A-Za-z0-9_])" want_c[j] "[ \t]*\\("
        rest = line
        while (match(rest, re)) {
          args = substr(rest, RSTART + RLENGTH)
          sub(/,.*$/, "", args)
          hit(lvalue_name(args))
          rest = substr(rest, RSTART + RLENGTH)
        }
      }
    }

    # note_stores - each element store name[..] = and *name = of the line.
    function note_stores(line,   rest, name) {
      if (line ~ /(^|[^A-Za-z0-9_])char[ \t]+[A-Za-z_]/) return
      rest = line
      while (match(rest, /[A-Za-z_][A-Za-z0-9_]*\[[^]]*\][ \t]*=[^=]/)) {
        name = substr(rest, RSTART, RLENGTH)
        sub(/\[.*$/, "", name)
        hit(name)
        rest = substr(rest, RSTART + RLENGTH)
      }
      rest = line
      while (match(rest, /(^|[^A-Za-z0-9_*)])\*[ \t]*[A-Za-z_][A-Za-z0-9_]*(\+\+)?[ \t]*=[^=]/)) {
        name = substr(rest, RSTART, RLENGTH)
        sub(/^[^*]*\*[ \t]*/, "", name)
        sub(/[^A-Za-z0-9_].*$/, "", name)
        if (name in param) printf "H\tT3\t%s\t%s\t%s\t%d\n", file, fn, name, NR
        rest = substr(rest, RSTART + RLENGTH)
      }
    }

    # note_takers - a call of a taker whose outcome nothing reads: only blanks
    # stand before it on its line.
    function note_takers(line,   j, re, before) {
      for (j = 1; j <= n_t; j++) {
        if (!index(line, want_t[j])) continue
        re = "(^|[^A-Za-z0-9_])" want_t[j] "[ \t]*\\("
        if (!match(line, re)) continue
        before = substr(line, 1, RSTART - 1)
        if (RSTART > 1) before = before substr(line, RSTART, 1)
        if (before ~ /^[ \t]*$/ && line !~ /^[A-Za-z_]/)
          printf "H\tT4\t%s\t%s\t%s\t%d\n", file, fn, want_t[j], NR
      }
    }

    # note_marker - the marker compared by hand (literals kept).
    function note_marker(line) {
      if (line ~ /(^|[^A-Za-z0-9_])(AI_TOOL_PREFIX|WPE_TOOL_MARKER)([^A-Za-z0-9_]|$)/ ||
          (line ~ /"TOOL / && line ~ /(strn?cmp|memcmp|strstr|strncasecmp)[ \t]*\(/))
        printf "H\tT6\t%s\t%s\tmarker\t%d\n", file, fn, NR
    }

    {
      line = blank_c($0, 1)
      if (in_head) {
        head_text = head_text " " line
        if (line ~ /\)/) { in_head = 0; note_params(head_text) }
      } else if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/) {
        fn = header_name(line)
        for (k in local) delete local[k]
        head_text = line
        if (line ~ /\)/) note_params(head_text); else in_head = 1
      }
      if (line ~ /^(typedef[ \t]+)?(static[ \t]+)?struct([ \t]+[A-Za-z_][A-Za-z0-9_]*)?[ \t]*(\{.*)?$/) in_struct = 1
      if (line ~ /^\}/) {
        in_struct = 0
        if (fn != "") { fn = ""; for (k in param) delete param[k] }
      }
      note_arrays(line)
      if (fn != "" && !in_struct) {
        gone = line; sub(/"[^"]*"/, "", gone)
        note_copies(gone)
        note_stores(gone)
        note_takers(gone)
      }
      note_marker(line)
    }' "$1"
}

# aggregate HITS ALLOWTSV OUT - the facts of every file against the allow
# lines; the offences are written to OUT, rule by rule.
aggregate() {
  awk -F'\t' -v allowed="$2" '
    BEGIN {
      while ((getline line < allowed) > 0) {
        split(line, a, "\t"); ++nallow
        key = a[1] "|" a[2] "|" a[3] "|" a[4]
        allow_count[key] = a[5]; allow_key[nallow] = key
      }
    }
    $1 == "H" {
      key = $2 "|" $3 "|" $4 "|" $5
      count[key]++; where[key] = where[key] " " $6
      if (!(key in seen)) { seen[key] = 1; nkeys++; keys[nkeys] = key }
    }
    END {
      for (i = 1; i <= nkeys; i++) {
        key = keys[i]; split(key, p, "|")
        have = (key in allow_count) ? allow_count[key] + 0 : 0
        if (count[key] > have)
          print p[1] ": " p[2] ":" p[3] " " p[4] " x" count[key] " (allowed " have "), lines" where[key]
      }
      for (i = 1; i <= nallow; i++) {
        key = allow_key[i]
        if (!(key in count)) print "stale allow line, delete it: " key
        else if (count[key] < allow_count[key] + 0)
          print "lower the count of " key " to " count[key] " (it says " allow_count[key] ")"
      }
    }' "$1"
}

# scan_tree DIR OUT - the hits of every top-level we_ai*.c of DIR but the owner.
scan_tree() {
  : > "$2"
  for st_f in "$1"/we_ai*.c; do
    [ -f "$st_f" ] || continue
    st_base=${st_f##*/}
    [ "$st_base" = "$OWNER" ] && continue
    scan_file "$st_f" "$st_base" >> "$2"
  done
}

# gone_words - rule T1: the removed words in the sources and the tests, but
# not in this script or its allow file, which name them.
gone_words() {
  gw_re=$(echo "$GONE" | tr ' ' '|')
  for gw_f in "$SRCDIR"/*.c "$SRCDIR"/*.h "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.py "$SRCDIR"/tests/*.sh; do
    [ -f "$gw_f" ] || continue
    case ${gw_f##*/} in check-toolcall-owner.sh|test_ai_toolcall.c) continue ;; esac
    grep -n -E -w "$gw_re" "$gw_f" | while IFS= read -r gw_hit; do
      echo "T1: a removed word is back: ${gw_f#$SRCDIR/}:$gw_hit"
    done
  done
}

# wire_keys DIR - rule T7: the keys of a tool call on the wire stand in the
# one reader of the wire, we_ai_toolwire.c, and nowhere else.
wire_keys() {
  for wk_f in "$1"/we_*.c; do
    [ -f "$wk_f" ] || continue
    case ${wk_f##*/} in we_ai_toolwire.c) continue ;; esac
    grep -n -E '"(tool_calls|tool_call_id|input_json_delta)"' "$wk_f" | while IFS= read -r wk_hit; do
      echo "T7: a key of a call on the wire outside we_ai_toolwire.c: ${wk_f#$1/}:$wk_hit"
    done
  done
}

# canary RULE FILE TEXT - the rule must name the offender planted in a copy of
# FILE (TEXT appended; the name of the function it plants starts "planted").
canary() {
  rule=$1; file=$2; text=$3
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  mkdir -p "$WORK/plant"
  cp "$SRCDIR/$file" "$WORK/plant/$file"
  printf '%b\n' "$text" >> "$WORK/plant/$file"
  scan_file "$WORK/plant/$file" "$file" > "$WORK/plant.facts"
  aggregate "$WORK/plant.facts" "/dev/null" > "$WORK/canary.out"
  grep -q "^$rule: .*planted" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# The allow file: rule|file|function|name|count|kind|why, parsed into tabs.
: > "$WORK/allow.tsv"
if [ -f "$ALLOW" ]; then
  awk -F'|' -v out="$WORK/allow.tsv" '
    /^#/ || /^[ \t]*$/ { next }
    ($1 == "T2" || $1 == "T3" || $1 == "T4" || $1 == "T6") &&
    ($6 == "sized" || $6 == "fixed" || $6 == "checked" || $6 == "display" || $6 == "open") &&
    NF >= 7 && $2 != "" && $3 != "" && $4 != "" && $5 ~ /^[0-9]+$/ && $7 != "" \
      { print $1 "\t" $2 "\t" $3 "\t" $4 "\t" $5 > out; next }
    { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1 }
    END { exit bad }' "$ALLOW" ||
    problem "the allow file $ALLOW has malformed lines"
else
  problem "no allow file at $ALLOW"
fi
cp "$WORK/allow.tsv" "$WORK/allow.rows"

if [ ! -f "$SRCDIR/$OWNER" ]; then
  problem "$OWNER not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/hits"
  [ -s "$WORK/hits" ] || problem "the scan found no store, copy or marker in any source (the scan is blind)"
  aggregate "$WORK/hits" "$WORK/allow.rows" > "$WORK/real.out"
  gone_words > "$WORK/gone.out"
  wire_keys "$SRCDIR" > "$WORK/wire.out"
  if [ "$SELFTEST" = 0 ]; then
    cat "$WORK/real.out" "$WORK/gone.out" "$WORK/wire.out" >> "$WORK/problems"
  fi
  canary T2 we_ai_ui.c 'static void planted_array(const char *s, size_t n)\n{\n char room[64];\n memcpy(room, s, n);\n}'
  canary T2 we_ai_ui.c 'static void planted_element(void)\n{\n char room[64];\n room[0] = 1;\n}'
  canary T3 we_ai_ui.c 'static void planted_param(char *out, const char *s, size_t n)\n{\n memcpy(out, s, n);\n}'
  canary T3 we_ai_ui.c 'static void planted_deref(char *out)\n{\n *out = 1;\n}'
  canary T4 we_ai_ui.c 'static void planted_ignore(const char *r)\n{\n WpeToolLine tl;\n wpe_tool_line_take(r, &tl);\n}'
  canary T6 we_ai_ui.c 'static int planted_marker(const char *r)\n{\n return !strncmp(r, "TOOL ", 5);\n}'
  canary T6 we_ai_ui.c 'static int planted_word(const char *r)\n{\n return !strncmp(r, WPE_TOOL_MARKER, 1);\n}'
  # T1: a removed word in a copy of a source is named.
  mkdir -p "$WORK/t1/tests"
  printf 'int x = AI_TOOL_LINE_MAX;\n' > "$WORK/t1/we_planted.c"
  SAVE_SRC=$SRCDIR; SRCDIR=$WORK/t1
  gone_words > "$WORK/t1.out"
  SRCDIR=$SAVE_SRC
  grep -q '^T1:' "$WORK/t1.out" ||
    problem "canary T1: a removed word was not named (the rule is blind)"
  # T7: a key of a call on the wire in a source that is not its reader is named,
  # and the reader's own is not.
  mkdir -p "$WORK/t7"
  printf 'const char *k = "tool_calls";\n' > "$WORK/t7/we_planted.c"
  wire_keys "$WORK/t7" > "$WORK/t7.out"
  grep -q '^T7:' "$WORK/t7.out" ||
    problem "canary T7: a key of a call on the wire outside its reader was not named (the rule is blind)"
  printf 'const char *k = "tool_calls";\n' > "$WORK/t7/we_ai_toolwire.c"
  rm "$WORK/t7/we_planted.c"
  wire_keys "$WORK/t7" > "$WORK/t7.out"
  [ ! -s "$WORK/t7.out" ] ||
    problem "canary T7: the reader of the wire was named for its own keys"
  # An allow count above what the function does is named, so the count falls.
  cp "$WORK/allow.rows" "$WORK/allow.stale"
  printf 'T2\twe_ai_ui.c\tno_such_function_anywhere\tx\t1\n' >> "$WORK/allow.stale"
  aggregate "$WORK/hits" "$WORK/allow.stale" > "$WORK/stale.out"
  grep -q '^stale allow line' "$WORK/stale.out" ||
    problem "canary stale: an allow line that matches nothing was not named"
fi

if [ -s "$WORK/problems" ]; then
  echo "check-toolcall-owner: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-toolcall-owner: ok (6 rules, 11 canaries)"
exit 0
