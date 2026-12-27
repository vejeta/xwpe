#!/bin/sh
# check-host-write-act.sh -- a hosted write request is read, never built or changed.
#
# The engine asks to write a file with a request, and the editor sends the same request object
# back on a yes.  That is safe only while three things hold, and this script keeps them true:
#
#   check-host-write-act.sh [--srcdir DIR]
#
#  A1  The answer's "updatedInput" is written once in all the top level C files, inside
#      host_answer_permission of we_ai_host.c, and its value is json_object_get(input): the
#      request's own object, with nothing added, removed or rebuilt.
#  A2  The input is read, never built or changed.  json_object_object_add, json_object_object_del
#      and json_object_new_ do not occur in a function whose name starts with host_act_, nor in
#      the lines of we_ai_host.c between the can_use_tool test and the call of
#      host_answer_permission.
#  A3  One place asks about a hosted write, and it is the editor's own diff box.  Among the functions of
#      we_ai_ui.c whose name starts with host_, only host_write_confirm names ai_diff_confirm_write, none
#      names ai_diff_box_show, ai_diff_add_ or ai_approval_box, none words a question with a format that
#      starts with " %s %s ?", and host_ask_marked_write is not there.
#  A4  A request judged as a write never reaches the dial's approval question.  ai_agent_approve is named by
#      host_dial_decides only, and host_dial_decides is called once, in the else of the branch of
#      host_permission_answer that sends every act that is not NONE to host_write_decides.
#  A6  The disk is read for a hosted write in one place: host_act_old_text is the only host_ function that
#      names ai_slurp_file (or its whole-text form) and only host_act_texts calls it.
#  A5  Every write tool of the editor has a reader.  Each tool the class of the editor's tool list
#      calls a write (the HOST_TOOL_CLASS_WRITE lines of ai_host_tool_class in we_ai_ui.c, named
#      through their HOST_TOOL_ define), and each tool name inside host_is_edit_tool, has a function
#      host_act_read_<name in lower case> in we_ai_host.c and a line of the table of readers that
#      names both.  A write tool added to a list without a reader fails here.
#  A7  One function says what did not happen when a hosted request is refused.  The three sentences
#      "nothing was written", "nothing was read" and "nothing was run" are not in we_ai_host.c at all,
#      and in we_ai_ui.c they are in no host_ function and no HOST_ macro but host_outcome_of and
#      the three HOST_NOTHING_ defines it returns, which are named nowhere else.  A reason of the
#      reader that carried its own tail would say "written" for a tool that was never a write.
#
# Comments and the contents of literals are blanked first (tests/blank-c.awk); a function is found
# by brace depth, so a body on one line is a function too.  A rule that finds nothing to scan fails:
# the scan would be blind.  After the real scan one planted offender per rule, in a copy, must be
# named; one of them has its body on a single line.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-host-write-act: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

HOST=we_ai_host.c
UI=we_ai_ui.c

. "$HERE/workdir.sh"
work_dir host-write-act $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

. "$HERE/strip-cache.sh"

# blank FILE MODE - the file with its comments blanked and its literals handled as blank-c.awk's MODE
# says (1 keeps their contents, 2 makes each one a blank); the same number of lines.  Made once for
# each file and mode (tests/strip-cache.sh).
blank() {
  strip_cached "$2" "$1"
}

# slice FIRST LAST FILE - lines FIRST to LAST of FILE.  It stops reading at LAST: a scan asks for a function
# of a file of tens of thousands of lines, hundreds of times for each canary, and a filter that read to
# the end each time took most of the script's time.
slice() {
  sed -n "$1,$2p;$2q" "$3"
}

# spans FILE - one line per function: "name TAB first line TAB last line", by brace depth.
spans() {
  blank "$1" 2 | awk '
    function header_name(h,   t, k, parts) {
      t = h; sub(/\(.*/, "", t); sub(/[ \t]+$/, "", t)
      k = split(t, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }
    BEGIN { depth = 0; hdr = ""; infn = 0 }
    {
      if (depth == 0 && $0 ~ /^[ \t]*#/) next
      n = length($0)
      for (i = 1; i <= n; i++) {
        c = substr($0, i, 1)
        if (c == "{") {
          if (depth == 0) {
            if (hdr ~ /\(/ && hdr ~ /\)[ \t]*$/ && hdr !~ /=/) { name = header_name(hdr); start = NR; infn = 1 }
            else infn = 0
          }
          depth++
        } else if (c == "}") {
          depth--
          if (depth == 0) { if (infn) printf "%s\t%d\t%d\n", name, start, NR; infn = 0; hdr = "" }
        } else if (depth == 0) {
          if (c == ";") hdr = ""; else hdr = hdr c
        }
      }
      if (depth == 0) hdr = hdr " "
    }'
}

# scan DIR - every rule over the sources of DIR: "RULE TAB key TAB message" per offender.
scan() {
  dir=$1
  : > "$WORK/found"
  [ -f "$dir/$HOST" ] && [ -f "$dir/$UI" ] || { printf 'A0\tscan\t%s or %s not found (the scan is blind)\n' "$HOST" "$UI" > "$WORK/found"; return; }
  blank "$dir/$HOST" 1 > "$WORK/host.m1"
  blank "$dir/$UI" 1 > "$WORK/ui.m1"
  spans "$dir/$HOST" > "$WORK/host.spans"
  spans "$dir/$UI" > "$WORK/ui.spans"
  [ -s "$WORK/host.spans" ] && [ -s "$WORK/ui.spans" ] ||
    printf 'A0\tscan\tno function found (the scan is blind)\n' >> "$WORK/found"
  scan_a1 "$dir"
  scan_a2
  scan_a3
  scan_a4
  scan_a5
  scan_a6
  scan_a7
}

# ui_body NAME - the lines of the function NAME of the UI file (literals kept), or nothing.
ui_body() {
  awk -F'\t' -v n="$1" '$1 == n { print $2 " " $3 }' "$WORK/ui.spans" | {
    read -r first last
    [ -n "$first" ] && slice "$first" "$last" "$WORK/ui.m1"
  }
}

# a3: one place asks about a hosted write, and it is the editor's own diff box.
scan_a3() {
  nhost=0
  while IFS='	' read -r name first last; do
    case $name in host_*) ;; *) continue ;; esac
    nhost=$((nhost + 1))
    slice "$first" "$last" "$WORK/ui.m1" > "$WORK/body"
    if [ "$name" != host_write_confirm ] && grep -Eq 'ai_diff_confirm_write' "$WORK/body"; then
      printf 'A3\t%s\tasks about a write with ai_diff_confirm_write, which only host_write_confirm may\n' "$name" >> "$WORK/found"
    fi
    if grep -Eq 'ai_diff_box_show|ai_diff_add_|ai_approval_box|wpe_fmt_dup\("[ ]%s %s \?' "$WORK/body"; then
      printf 'A3\t%s\tdraws or words a write question of its own, the box is the editor'"'"'s\n' "$name" >> "$WORK/found"
    fi
  done < "$WORK/ui.spans"
  [ "$nhost" -gt 0 ] || printf 'A3\tscan\tno host_ function found in %s (the scan is blind)\n' "$UI" >> "$WORK/found"
  if grep -Eq 'host_ask_marked_write' "$WORK/ui.m1"; then
    printf 'A3\thost_ask_marked_write\ta box of its own for a marked hosted write is back\n' >> "$WORK/found"
  fi
}

# a4: a request judged as a write never reaches the dial's approval question.  ai_agent_approve is named by
# host_dial_decides only, and host_dial_decides is called once, in host_permission_answer, after the
# branch of the acts that are not NONE (host_write_decides) and inside its else.
scan_a4() {
  users=
  while IFS='	' read -r name first last; do
    case $name in host_*) ;; *) continue ;; esac
    slice "$first" "$last" "$WORK/ui.m1" > "$WORK/body"
    grep -Eq 'ai_agent_approve[ 	]*\(' "$WORK/body" && users="$users $name"
  done < "$WORK/ui.spans"
  [ "$users" = " host_dial_decides" ] ||
    printf 'A4\tai_agent_approve\tis named by:%s, not by host_dial_decides alone\n' "${users:- nothing}" >> "$WORK/found"
  calls=$(grep -c 'host_dial_decides[ 	]*(' "$WORK/ui.m1")
  if [ "$calls" != 2 ]; then
    printf 'A4\thost_dial_decides\tis written %s times (its definition and one call expected)\n' "$calls" >> "$WORK/found"
    return
  fi
  ui_body host_permission_answer > "$WORK/body"
  w=$(grep -n 'host_write_decides[ 	]*(' "$WORK/body" | head -n 1 | cut -d: -f1)
  d=$(grep -n 'host_dial_decides[ 	]*(' "$WORK/body" | head -n 1 | cut -d: -f1)
  g=$(grep -n 'kind != WPE_HOST_ACT_NONE' "$WORK/body" | head -n 1 | cut -d: -f1)
  if [ -z "$w" ] || [ -z "$d" ] || [ -z "$g" ] || [ "$g" -ge "$w" ] || [ "$w" -ge "$d" ] ||
     ! awk -v w="$w" -v d="$d" 'NR > w && NR < d && /else/ { f = 1 } END { exit !f }' "$WORK/body"; then
    printf 'A4\thost_permission_answer\thost_dial_decides is not called only in the else of the branch of judged acts\n' >> "$WORK/found"
  fi
}

# a6: the disk is read for a hosted write in one place: host_act_old_text reads it and only host_act_texts asks it.
scan_a6() {
  users=
  while IFS='	' read -r name first last; do
    case $name in host_*) ;; *) continue ;; esac
    slice "$first" "$last" "$WORK/ui.m1" > "$WORK/body"
    grep -Eq 'ai_slurp_file[a-z_]*' "$WORK/body" && users="$users $name"
  done < "$WORK/ui.spans"
  [ "$users" = " host_act_old_text" ] ||
    printf 'A6\tai_slurp_file\tis named by:%s, not by host_act_old_text alone\n' "${users:- nothing}" >> "$WORK/found"
  calls=$(grep -c 'host_act_old_text[ 	]*(' "$WORK/ui.m1")
  caller=$(ui_body host_act_texts | grep -c 'host_act_old_text[ 	]*(')
  if [ "$calls" != 2 ] || [ "$caller" != 1 ]; then
    printf 'A6\thost_act_old_text\tis not called once, by host_act_texts\n' >> "$WORK/found"
  fi
}

# a7: the words of what did not happen are owned by host_outcome_of.  The reader (we_ai_host.c) holds
# none of them; in we_ai_ui.c only host_outcome_of holds them (through the HOST_NOTHING_ defines, which
# nothing else names), in a host_ function and in a HOST_ macro alike.
scan_a7() {
  phrase='nothing was (written|read|run)'
  if grep -Eq "$phrase" "$WORK/host.m1"; then
    printf 'A7\t%s\twords what did not happen itself, host_outcome_of of %s is the one owner\n' "$HOST" "$UI" >> "$WORK/found"
  fi
  owner=$(awk -F'\t' '$1 == "host_outcome_of" { print $2 " " $3 }' "$WORK/ui.spans")
  if [ -z "$owner" ]; then
    printf 'A7\thost_outcome_of\tis not found in %s (the owner is gone, or the scan is blind)\n' "$UI" >> "$WORK/found"
    return
  fi
  set -- $owner
  first=$1; last=$2
  while IFS='	' read -r name from to; do
    case $name in host_*) ;; *) continue ;; esac
    [ "$name" = host_outcome_of ] && continue
    slice "$from" "$to" "$WORK/ui.m1" > "$WORK/body"
    if grep -Eq "$phrase|HOST_NOTHING_" "$WORK/body"; then
      printf 'A7\t%s\twords or names what did not happen, which only host_outcome_of may\n' "$name" >> "$WORK/found"
    fi
  done < "$WORK/ui.spans"
  if grep -E '^[ 	]*#[ 	]*define[ 	]+HOST_' "$WORK/ui.m1" | grep -Ev '#[ 	]*define[ 	]+HOST_NOTHING_' | grep -Eq "$phrase"; then
    printf 'A7\tHOST_\ta HOST_ macro words what did not happen, which only host_outcome_of may\n' >> "$WORK/found"
  fi
  if awk -v a="$first" -v b="$last" '/HOST_NOTHING_/ && !/^[ \t]*#[ \t]*define/ && (NR < a || NR > b) { f = 1 } END { exit !f }' "$WORK/ui.m1"; then
    printf 'A7\tHOST_NOTHING_\tis named outside host_outcome_of\n' >> "$WORK/found"
  fi
}

# a1: the literal, once, in the one function, with the request's own object.
scan_a1() {
  : > "$WORK/a1.hits"
  # Only a file that spells the literal at all can have it outside a comment: the others are not blanked.
  for f in $(grep -l 'updatedInput' "$1"/*.c); do
    blank "$f" 1 | awk -v file="$(basename "$f")" '/"updatedInput"/ { print file "\t" FNR }' >> "$WORK/a1.hits"
  done
  hits=$(wc -l < "$WORK/a1.hits" | tr -d ' ')
  if [ "$hits" != 1 ]; then
    printf 'A1\tupdatedInput\tthe literal "updatedInput" is written %s times in the C files, not once\n' "$hits" >> "$WORK/found"
    return
  fi
  file=$(cut -f1 "$WORK/a1.hits"); line=$(cut -f2 "$WORK/a1.hits")
  if [ "$file" != "$HOST" ]; then
    printf 'A1\t%s\t"updatedInput" is written outside %s\n' "$file" "$HOST" >> "$WORK/found"
    return
  fi
  fn=$(awk -F'\t' -v l="$line" '$2 <= l && l <= $3 { print $1 }' "$WORK/host.spans")
  if [ "$fn" != host_answer_permission ]; then
    printf 'A1\t%s\t"updatedInput" is written in %s, not in host_answer_permission\n' "$fn" "$fn" >> "$WORK/found"
    return
  fi
  awk -v l="$line" 'NR == l' "$WORK/host.m1" | tr -d ' \t' | grep -q '"updatedInput",json_object_get(input)' ||
    printf 'A1\thost_answer_permission\tthe value of "updatedInput" is not json_object_get(input)\n' >> "$WORK/found"
}

# a2: no building of the input in the readers or between the request's test and its answer.
scan_a2() {
  banned='json_object_object_add|json_object_object_del|json_object_new_'
  nread=0
  while IFS='	' read -r name first last; do
    case $name in host_act_*) ;; *) continue ;; esac
    nread=$((nread + 1))
    if slice "$first" "$last" "$WORK/host.m1" | grep -Eq "$banned"; then
      printf 'A2\t%s\tbuilds or changes a json object, the request is read only\n' "$name" >> "$WORK/found"
    fi
  done < "$WORK/host.spans"
  [ "$nread" -gt 0 ] || printf 'A2\tscan\tno host_act_ function found (the scan is blind)\n' >> "$WORK/found"
  from=$(grep -n '"can_use_tool"' "$WORK/host.m1" | head -n 1 | cut -d: -f1)
  to=
  [ -n "$from" ] && to=$(awk -v f="$from" 'NR > f && /host_answer_permission[ \t]*\(/ { print NR; exit }' "$WORK/host.m1")
  if [ -z "$from" ] || [ -z "$to" ]; then
    printf 'A2\tscan\tthe can_use_tool test or the answer call was not found (the scan is blind)\n' >> "$WORK/found"
  elif slice "$from" "$to" "$WORK/host.m1" | grep -Eq "$banned"; then
    printf 'A2\tcan_use_tool\tthe request is built or changed between its test and its answer\n' >> "$WORK/found"
  fi
}

# tools_of_ui - the names of the tools ai_host_tool_class calls a write, one per line.
tools_of_ui() {
  fn=$(awk -F'\t' '$1 == "ai_host_tool_class" { print $2 " " $3 }' "$WORK/ui.spans")
  [ -n "$fn" ] || return
  set -- $fn
  slice "$1" "$2" "$WORK/ui.m1" | grep 'HOST_TOOL_CLASS_WRITE' |
    grep -o 'HOST_TOOL_[A-Z]*)' | tr -d ')' | while read -r macro; do
      grep -E "^#define[ 	]+$macro[ 	]+\"" "$WORK/ui.m1" | sed 's/^[^"]*"\([^"]*\)".*/\1/'
    done
}

# tools_of_host - the tool names inside host_is_edit_tool, one per line.
tools_of_host() {
  fn=$(awk -F'\t' '$1 == "host_is_edit_tool" { print $2 " " $3 }' "$WORK/host.spans")
  [ -n "$fn" ] || return
  set -- $fn
  slice "$1" "$2" "$WORK/host.m1" | grep -o '"[A-Za-z]*"' | tr -d '"'
}

# a5: each write tool has host_act_read_<lower> and a line of the table naming both.
scan_a5() {
  { tools_of_ui; tools_of_host; } | sort -u > "$WORK/tools"
  [ "$(wc -l < "$WORK/tools" | tr -d ' ')" -ge 4 ] ||
    printf 'A5\tscan\tfewer than four write tools found (the scan is blind)\n' >> "$WORK/found"
  while read -r tool; do
    lower=$(printf '%s' "$tool" | tr 'A-Z' 'a-z')
    awk -F'\t' -v n="host_act_read_$lower" '$1 == n { f = 1 } END { exit !f }' "$WORK/host.spans" ||
      printf 'A5\t%s\tthe write tool %s has no function host_act_read_%s\n' "$tool" "$tool" "$lower" >> "$WORK/found"
    tr -d ' \t' < "$WORK/host.m1" | grep -q "{\"$tool\",host_act_read_$lower}" ||
      printf 'A5\t%s\tthe table of readers has no line for the write tool %s\n' "$tool" "$tool" >> "$WORK/found"
  done < "$WORK/tools"
}

# canary RULE FILE TEXT - the rule must name the offender planted at the end of a copy of FILE.
canary() {
  rule=$1; file=$2; text=$3
  rm -rf "$WORK/copy"
  mkdir -p "$WORK/copy"
  cp "$SRCDIR"/*.c "$WORK/copy/"
  printf '%b\n' "$text" >> "$WORK/copy/$file"
  scan "$WORK/copy"
  grep -q "^$rule	" "$WORK/found" || problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_sub RULE FILE FROM TO - the same, with FROM changed to TO in the copy of FILE (a line each).
canary_sub() {
  rule=$1; file=$2; from=$3; to=$4
  rm -rf "$WORK/copy"
  mkdir -p "$WORK/copy"
  cp "$SRCDIR"/*.c "$WORK/copy/"
  awk -v from="$from" -v to="$to" '{ i = index($0, from); if (i) $0 = substr($0, 1, i - 1) to substr($0, i + length(from)); print }' \
    "$SRCDIR/$file" > "$WORK/copy/$file"
  cmp -s "$SRCDIR/$file" "$WORK/copy/$file" && { problem "canary $rule: the line to change was not found in $file"; return; }
  scan "$WORK/copy"
  grep -q "^$rule	" "$WORK/found" || problem "canary $rule: a changed line of $file was not named (the rule is blind)"
}

for f in "$HOST" "$UI" blank-c.awk; do
  [ -f "$SRCDIR/$f" ] || [ -f "$HERE/$f" ] || problem "$f not found (the scan is blind)"
done
if [ -s "$WORK/problems" ]; then
  echo "check-host-write-act: FAIL"; cat "$WORK/problems"; exit $BAD
fi

scan "$SRCDIR"
sed 's/^\([A-Z0-9]*\)	\([^	]*\)	/\1: \2: /' "$WORK/found" >> "$WORK/problems"

# One planted offender per rule, in a copy; each must be named.
canary A1 "$HOST" 'static void planted_a1(struct json_object *o)\n{\n json_object_object_add(o, "updatedInput", NULL);\n}'
canary A1 "$HOST" 'static void planted_a1_line(struct json_object *o) { (void)o; (void)"updatedInput"; }'
canary_sub A1 "$HOST" 'json_object_get(input)' 'json_object_new_object()'
canary A2 "$HOST" 'static void host_act_planted_a2(struct json_object *o)\n{\n json_object_object_add(o, "k", NULL);\n}'
canary A2 "$HOST" 'static void host_act_planted_a2_line(struct json_object *o) { json_object_object_del(o, "k"); }'
canary_sub A2 "$HOST" 'host_answer_permission(h, reqid, allow, inp, why);' 'json_object_object_add(inp, "k", NULL); host_answer_permission(h, reqid, allow, inp, why);'
canary A3 "$UI" 'static void host_planted_a3(FENSTER *f)\n{\n (void)ai_diff_confirm_write(f, "x", "y", "", "", 0, 0, 0);\n}'
canary A3 "$UI" 'static void host_planted_a3_line(FENSTER *f, char **rt, int *ra) { (void)ai_diff_box_show(f, rt, ra, 0, "t", "h", "h", "Y", "N", -1); }'
canary A3 "$UI" 'static char *host_planted_a3_title(const char *n, const char *p) { return wpe_fmt_dup(" %s %s ? ", n, p); }'
canary A4 "$UI" 'static int host_planted_a4(FENSTER *f) { return ai_agent_approve(f, "x", 0, "w", NULL); }'
canary_sub A4 "$UI" 'ok = host_write_decides(f, cls, name, &judged, why, whysz);' 'ok = host_dial_decides(f, cls, name, shown, unshown);'
canary A6 "$UI" 'static void host_planted_a6(void) { free(ai_slurp_file_whole("x", NULL, NULL)); }'
canary A7 "$HOST" 'static void host_act_planted_a7(void) { (void)"nothing was run"; }'
canary A7 "$UI" 'static void host_planted_a7(void)\n{\n (void)"nothing was written";\n}'
canary A7 "$UI" '#define HOST_PLANTED_A7 "nothing was read"'
canary A7 "$UI" 'static const char *host_planted_a7_named(void) { return HOST_NOTHING_RUN; }'
canary_sub A5 "$UI" 'HOST_TOOL_NOTEBOOKEDIT)) return HOST_TOOL_CLASS_WRITE;' 'HOST_TOOL_NOTEBOOKREAD)) return HOST_TOOL_CLASS_WRITE;'
canary_sub A5 "$UI" 'HOST_TOOL_NOTEBOOKREAD)) return HOST_TOOL_CLASS_READ;' 'HOST_TOOL_NOTEBOOKREAD)) return HOST_TOOL_CLASS_WRITE;'
canary_sub A5 "$HOST" '{ "NotebookEdit", host_act_read_notebookedit }' '{ "NotebookEdit", host_act_read_edit }'

if [ -s "$WORK/problems" ]; then
  echo "check-host-write-act: FAIL"; cat "$WORK/problems"; exit $BAD
fi
echo "check-host-write-act: ok"
exit 0
