#!/bin/sh
# check-git-question.sh -- a question put to the editor's git has one owner (we_ai_ws.c).
#
# The answer of a yes/no question is the exit number of its line (0 yes, 1 no, 3 git ran and gave
# neither, 69 the sandbox that holds git could not start), and only ws_git_reply_of turns a number
# into a reply.  A start that was refused prints nothing, and "nothing" is a legal answer of a
# question read from words, so a code that reads the words, or a number, around the owner reads a
# refused sandbox as a "no".  This script keeps the code from going around it.
#
#   check-git-question.sh [--srcdir DIR] [--allow FILE]
#
# Rules (the source half reads we_ai_ws.c, we_ai.c, we_contain.c and tests/git_questions.py):
#
#  G1  A start passes its status.  Every call of ws_git_run (five arguments) or ws_git_run_with
#      (six) passes a third argument that is not NULL and not 0.
#  G2  Nothing is read from words.  A function that calls ws_git_run, ws_git_run_with or ws_git_ask
#      holds none of strncmp, strcmp, strstr, strchr, strrchr, strspn, strcspn, memcmp, strpbrk,
#      strncasecmp, strcasecmp, and no `out[`.  The answers are read by the named readers
#      (ws_line_value, ws_output_reason, ws_changes_from_gitdiff, ws_parse_nul_list), which start
#      nothing.
#  G3  The numbers of a start's end are the owner's.  WPE_FACE_EXIT_REFUSED, WS_GIT_ROOM_REFUSED and
#      WS_GIT_EXIT_NEITHER are named only in ws_git_reply_of, ws_git_run_with, ws_git_unready_status
#      and ws_git_seam_status
#      (and no #define makes another name of them); no function outside those four compares a
#      status with 0, 1, 3, 69 or 127, and no function of the file outside those four compares
#      anything with ==/!= against a literal 69 or 127; a line's own named exits (WS_STORE_DAMAGED, WS_COMMIT_EXIT_*)
#      are none of 0, 1, 3, 69 and are below 126.
#  G4  A start's status is classified.  A function that calls ws_git_run or ws_git_run_with (but
#      ws_git_run, which only hands it on) names ws_git_reply_of or ws_git_reply_of_done.
#  G5  A reply is used.  A function that returns WsGitReply is never called as a statement, with a
#      (void) cast, under `!`, or compared with 0, and never read as a truth value (`if (...)`,
#      `while (...)`, an operand of `&&`, `||` or `?:`) unless a ==/!= against a WS_GIT_* name
#      follows: WS_GIT_YES is 0, so a truth test means "not yes".
#  G6  The numbers of tests/git_questions.py are those of WS_GIT_QUESTIONS, name for name.
#  G7  A start's end has a kind.  In we_ai.c ai_capture_not_started and in we_contain.c
#      contain_start_refused are defined with a parameter named kind, and every call passes as many
#      arguments as the definition takes.
#  G8  No start is reached through a pointer: ws_git_run, ws_git_run_with, ws_git_list and ws_git_ask
#      are named only before a "(".
#  G9  A value line carries git's failure: no template of we_ai_ws.c holds `echo name=$(`, which
#      ends with echo's status and reads a git that failed as an empty value.
#
# Out of scope: a caller that hands `out` to a word-reading helper which starts nothing (the type of
# the start's reply plus G4 guard that case).
#
# What a later pass still moves is in tests/check-git-question.allow
# (RULE|key|count|reason; the key is a function, or file:function for G7; a count that is exceeded, or
# a line that is no longer needed, fails).
#
# Comments and string contents are blanked first (tests/blank-c.awk); a function is read from its
# header at column 0 to the closing brace at column 0.  A rule that finds nothing to scan fails: the
# scan would be blind.  After the real scan one canary per rule plants an offender in a copy and
# fails when the rule does not name it.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
ALLOW=
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    *) echo "check-git-question: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/check-git-question.allow

WS=we_ai_ws.c
CAPTURE=we_ai.c
CONTAIN=we_contain.c
QUESTIONS_PY=tests/git_questions.py

. "$HERE/workdir.sh"
work_dir git-question $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# records FILE MODE - one line per function of the file, "name TAB line TAB header TAB body", the
# comments blanked and the literals handled as blank-c.awk's MODE says (0: contents dropped).
records() {
  awk -v mode="$2" "$BLANK_C"'
    function flush() { if (name != "") printf "%s\t%d\t%s\t%s\n", name, first, header, body; name = ""; body = "" }
    function header_name(line,   head, parts, k) {
      head = line
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }
    BEGIN { inbody = 0; pending = ""; name = ""; body = "" }
    FNR == 1 { blank_incom = 0 }
    {
      line = blank_c($0, mode)
      gsub(/\t/, " ", line)
      if (inbody) {
        if (line ~ /^}/) { flush(); inbody = 0; pending = ""; next }
        body = body " " line
        next
      }
      if (pending != "" && line ~ /^{/) {
        name = header_name(pending); first = FNR; header = pending; body = ""; inbody = 1
        next
      }
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ && line !~ /\\[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/) { pending = line; next }
      if (line !~ /^[ \t]*$/ && line !~ /^[A-Za-z_]/) next
      if (line ~ /^[A-Za-z_].*;[ \t]*$/ || line ~ /^#/) pending = ""
    }' "$1"
}

# The awk functions every scan shares: find a call of a name, take its arguments, read a header.
SCAN_LIB='
  # A function body as words: every character that is not a letter, a digit or an underscore is a word of
  # its own, so a scan walks an array of words and never a string.  TOK[1..n]; returns n.
  function tokenize(text, tok,   n) {
    delete tok
    gsub(/[^A-Za-z0-9_ \t]/, " & ", text)
    sub(/^[ \t]+/, "", text)
    if (text == "") return 0
    return split(text, tok, /[ \t]+/)
  }
  # The index of the next call of NAME in TOK[1..n] at or after FROM (the name, then "("), or 0.
  function tok_find_call(tok, n, name, from,   i) {
    for (i = from; i < n; i++) if (tok[i] == name && tok[i + 1] == "(") return i
    return 0
  }
  # The index of the next word NAME in TOK[1..n] at or after FROM, or 0.
  function tok_find_word(tok, n, name, from,   i) {
    for (i = from; i <= n; i++) if (tok[i] == name) return i
    return 0
  }
  function trim(s) { gsub(/^[ \t]+|[ \t]+$/, "", s); return s }
  # The arguments of the call whose name is TOK[i]: ARGS[1..k], each its words joined; returns k; END_I is the ")" .
  function tok_args(tok, n, i, args,   j, depth, k, cur, t) {
    delete args
    j = i + 2; depth = 1; k = 0; cur = ""
    for (; j <= n; j++) {
      t = tok[j]
      if (t == "(" || t == "[" || t == "{") depth++
      else if (t == ")" || t == "]" || t == "}") { depth--; if (depth == 0) break }
      if (t == "," && depth == 1) { args[++k] = cur; cur = "" } else cur = cur t
    }
    END_I = j
    if (cur != "" || k > 0) args[++k] = cur
    return k
  }
  function count_params(header,   text, n, args, parts) {
    text = header
    sub(/^[^(]*\(/, "", text); sub(/\)[^)]*$/, "", text)
    text = trim(text)
    if (text == "" || text == "void") return 0
    return split(text, parts, ",")
  }
  function has_param_named(header, want,   text, n, parts, k, last, w) {
    text = header
    sub(/^[^(]*\(/, "", text); sub(/\)[^)]*$/, "", text)
    n = split(text, parts, ",")
    for (k = 1; k <= n; k++) {
      w = trim(parts[k]); sub(/\[.*$/, "", w)
      last = w; sub(/^.*[^A-Za-z0-9_]/, "", last)
      if (last == want) return 1
    }
    return 0
  }
  function violation(rule, key, msg) { printf "%s\t%s\t%s\n", rule, key, msg }
'

OWNERS=' ws_git_reply_of ws_git_run_with ws_git_unready_status ws_git_seam_status '
BANNED='strncmp strcmp strstr strchr strrchr strspn strcspn memcmp strpbrk strncasecmp strcasecmp'
EXIT_TOKENS='WPE_FACE_EXIT_REFUSED WS_GIT_ROOM_REFUSED WS_GIT_EXIT_NEITHER'
NAMED_EXITS='WS_STORE_DAMAGED WS_COMMIT_EXIT_NOLIST WS_COMMIT_EXIT_NOTHING WS_COMMIT_EXIT_REF WS_COMMIT_EXIT_INDEX_LOST'

# scan_ws FILE - rules G1 to G5 and G8 on the owner's file: "RULE TAB key TAB message" per offender.
scan_ws() {
  records "$1" 0 | awk -F'\t' -v owners="$OWNERS" -v banned="$BANNED" -v tokens="$EXIT_TOKENS" "$SCAN_LIB"'
    { name[NR] = $1; line[NR] = $2; hdr[NR] = $3; body[NR] = $4; nfn = NR
      if ($3 ~ /(^|[^A-Za-z0-9_])WsGitReply[ \t]+[*]*[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/) isreply[$1] = 1 }
    END {
      if (nfn == 0) violation("G0", "scan", "no function found in the file (the scan is blind)")
      if (!("ws_git_reply_of" in isreply) || !("ws_git_ask" in isreply) || !("ws_git_list" in isreply))
        violation("G0", "scan", "the owner functions that return a WsGitReply were not found (the scan is blind)")
      ntok = split(tokens, tok, " "); nban = split(banned, ban, " ")
      for (i = 1; i <= nfn; i++) {
        fn = name[i]; nt = tokenize(body[i], w)
        # G1, G2 and G4: the starts this function makes.
        run_calls = 0
        p = 0
        while ((p = tok_find_call(w, nt, "ws_git_run", p + 1)) > 0) {
          run_calls++
          n = tok_args(w, nt, p, a)
          if (n != 5) violation("G1", fn, "ws_git_run is called with " n " arguments, not 5")
          else if (a[3] == "NULL" || a[3] == "0" || a[3] == "(void*)0")
            violation("G1", fn, "ws_git_run is called with no status (" a[3] ")")
        }
        p = 0
        while ((p = tok_find_call(w, nt, "ws_git_run_with", p + 1)) > 0) {
          run_calls++
          n = tok_args(w, nt, p, a)
          if (n != 6) violation("G1", fn, "ws_git_run_with is called with " n " arguments, not 6")
          else if (a[3] == "NULL" || a[3] == "0" || a[3] == "(void*)0")
            violation("G1", fn, "ws_git_run_with is called with no status (" a[3] ")")
        }
        asks = tok_find_call(w, nt, "ws_git_ask", 1) > 0
        if (run_calls > 0 || asks) {
          for (k = 1; k <= nban; k++)
            if (tok_find_call(w, nt, ban[k], 1) > 0) { violation("G2", fn, "reads a git answer with " ban[k]); break }
          for (j = 1; j < nt; j++)
            if (w[j] == "out" && w[j + 1] == "[") { violation("G2", fn, "reads a git answer with out["); break }
        }
        # G4
        if (run_calls > 0 && fn != "ws_git_run" &&
            tok_find_word(w, nt, "ws_git_reply_of", 1) == 0 && tok_find_word(w, nt, "ws_git_reply_of_done", 1) == 0)
          violation("G4", fn, "starts git and never classifies the status")
        # G3: the numbers of a start'"'"'s end
        if (index(owners, " " fn " ") == 0) {
          for (k = 1; k <= ntok; k++)
            if (tok_find_word(w, nt, tok[k], 1) > 0) violation("G3", fn, "names " tok[k])
          for (j = 1; j + 3 <= nt; j++) {
            equal = (w[j + 1] == "=" || w[j + 1] == "!") && w[j + 2] == "="
            if (equal && (w[j + 3] == "69" || w[j + 3] == "127" || w[j] == "69" || w[j] == "127")) { violation("G3", fn, "compares with 69 or 127, the owner'"'"'s numbers"); break }
          }
          if (run_calls > 0) {
            for (j = 1; j + 3 <= nt; j++) {
              equal = (w[j + 1] == "=" || w[j + 1] == "!") && w[j + 2] == "="
              if (equal && w[j] ~ /status$/ && w[j + 3] ~ /^(0|1|3|69|127)$/) { violation("G3", fn, "compares a status with a number"); break }
              if (equal && w[j] ~ /^(0|1|3|69|127)$/ && w[j + 3] ~ /status$/) { violation("G3", fn, "compares a status with a number"); break }
            }
          }
        }
        # G5: every call of a function that returns WsGitReply
        for (r in isreply) {
          p = 0
          while ((p = tok_find_call(w, nt, r, p + 1)) > 0) {
            before = p > 1 ? w[p - 1] : ";"
            tok_args(w, nt, p, a)
            if (before == ";" || before == "{" || before == "}" || before == ")" || before == "!" ||
                before == "else" || before == "do")
              violation("G5", fn, "the reply of " r " is thrown away or negated")
            else if ((w[END_I + 1] == "=" || w[END_I + 1] == "!") && w[END_I + 2] == "=" && w[END_I + 3] == "0")
              violation("G5", fn, "the reply of " r " is compared with 0")
            else {
              # a truth value: WS_GIT_YES is 0, so a truth test reads "not yes"; only a ==/!= against a WS_GIT_ name is a use
              named = (w[END_I + 1] == "=" || w[END_I + 1] == "!") && w[END_I + 2] == "=" && w[END_I + 3] ~ /^WS_GIT_/
              after = w[END_I + 1]
              cond = (before == "(" && p > 2 && (w[p - 2] == "if" || w[p - 2] == "while"))
              if (!named && (before == "&" || before == "|" || after == "&" || after == "|" || after == "?" || cond))
                violation("G5", fn, "the reply of " r " is used as a truth value")
            }
          }
        }
      }
    }'
  # G3: a #define that makes another name of the numbers, and the line'"'"'s own named exits.
  awk -v mode=0 "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    { print FNR "\t" blank_c($0, mode) }' "$1" | awk -F'\t' -v tokens="$EXIT_TOKENS" -v named="$NAMED_EXITS" '
    function violation(rule, key, msg) { printf "%s\t%s\t%s\n", rule, key, msg }
    BEGIN { ntok = split(tokens, tok, " "); nnam = split(named, nm, " ") }
    $2 ~ /^[ \t]*#[ \t]*define/ {
      def = $2; sub(/^[ \t]*#[ \t]*define[ \t]+/, "", def); defname = def; sub(/[^A-Za-z0-9_].*$/, "", defname)
      rest = def; sub(/^[A-Za-z0-9_]+/, "", rest)
      for (k = 1; k <= ntok; k++)
        if (defname != tok[k] && index(rest, tok[k]) > 0) violation("G3", "define", "#define " defname " names " tok[k])
      for (k = 1; k <= nnam; k++)
        if (defname == nm[k]) {
          val = rest; sub(/^[ \t]+/, "", val); sub(/[^0-9].*$/, "", val)
          if (val == "" || val + 0 == 0 || val + 0 == 1 || val + 0 == 3 || val + 0 == 69 || val + 0 >= 126)
            violation("G3", "define", defname " is " val ", a number the owner reads")
          seen[nm[k]] = 1
        }
    }
    END { for (k = 1; k <= nnam; k++) if (!(nm[k] in seen)) violation("G3", "define", nm[k] " is not defined (the scan is blind)") }'
  # G8: a reference to a start that is not a call.
  awk -v mode=0 "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    { s = blank_c($0, mode)
      if (s ~ /(^|[^A-Za-z0-9_])ws_git_(run|run_with|list|ask)[ \t]*([,);]|$)/)
        printf "G8\tws_git\tline %d names a start that is not called: %s\n", FNR, s }' "$1"
}

# scan_templates FILE - rule G9 on the literals of the owner's file.
scan_templates() {
  awk -v mode=1 "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    { s = blank_c($0, mode)
      if (s ~ /echo[ \t]+\\?"?[A-Za-z_]+=\\?"?\$\(/)
        printf "G9\tws_git\tline %d: a value line ends with echo and hides git failing: %s\n", FNR, s }' "$1"
}

# scan_numbers PY CFILE - rule G6: the same questions with the same numbers.
scan_numbers() {
  awk '
    /^    "[a-z-]+": [0-9]+,/ { s = $0; gsub(/[",:]/, "", s); split(s, w, " "); print w[1] "\t" w[2] }' "$1" | sort > "$WORK/q.py"
  records_all "$2" | awk '
    /X\([A-Z_]+,[ \t]*[0-9]+,[ \t]*"[a-z-]+"\)/ {
      s = $0; sub(/^.*X\([A-Z_]+,[ \t]*/, "", s)
      num = s; sub(/,.*$/, "", num)
      nm = s; sub(/^[0-9]+,[ \t]*"/, "", nm); sub(/".*$/, "", nm)
      print nm "\t" num }' | sort > "$WORK/q.c"
  [ -s "$WORK/q.c" ] || { echo "G6	table	no WS_GIT_QUESTIONS row found in $2 (the scan is blind)"; return; }
  [ -s "$WORK/q.py" ] || { echo "G6	table	no question found in $1 (the scan is blind)"; return; }
  awk -F'\t' '
    NR == FNR { py[$1] = $2; next }
    { c[$1] = $2 }
    END {
      for (n in c) if (!(n in py)) printf "G6\ttable\tquestion %s (%s) is in the C table only\n", n, c[n]
      for (n in c) if ((n in py) && py[n] != c[n]) printf "G6\ttable\tquestion %s is %s in C and %s in the test list\n", n, c[n], py[n]
      for (n in py) if (!(n in c)) printf "G6\ttable\tquestion %s (%s) is in the test list only\n", n, py[n]
    }' "$WORK/q.py" "$WORK/q.c"
}

# records_all FILE - the lines of the file with comments blanked, literals kept (mode 1).
records_all() {
  awk -v mode=1 "$BLANK_C"'
    FNR == 1 { blank_incom = 0 }
    { print blank_c($0, mode) }' "$1"
}

# scan_kind FILE FUNCTION - rule G7 for one function of one file.
scan_kind() {
  records "$1" 0 | awk -F'\t' -v want="$2" -v file="$3" "$SCAN_LIB"'
    { name[NR] = $1; hdr[NR] = $3; body[NR] = $4; nfn = NR }
    END {
      key = file ":" want; defined = 0
      for (i = 1; i <= nfn; i++) if (name[i] == want) { defined = 1; params = count_params(hdr[i]); haskind = has_param_named(hdr[i], "kind") }
      if (!defined) { violation("G7", key, "the function is not defined here (the scan is blind)"); exit }
      if (!haskind) violation("G7", key, "is defined with no parameter named kind")
      for (i = 1; i <= nfn; i++) {
        nt = tokenize(body[i], w)
        p = 0
        while ((p = tok_find_call(w, nt, want, p + 1)) > 0) {
          n = tok_args(w, nt, p, a)
          if (n != params) violation("G7", key, "is called in " name[i] " with " n " arguments, not " params)
        }
      }
    }'
}

# scan_tree DIR OUT - every rule on the sources under DIR; the offenders, one "RULE TAB key TAB message" per line.
scan_tree() {
  {
    scan_ws "$1/$WS"
    scan_templates "$1/$WS"
    scan_numbers "$1/$QUESTIONS_PY" "$1/$WS"
    scan_kind "$1/$CAPTURE" ai_capture_not_started "$CAPTURE"
    scan_kind "$1/$CONTAIN" contain_start_refused "$CONTAIN"
  } > "$2"
}

# judge FOUND ALLOW OUT - the offenders against the allow file: "RULE: message" for each that is not allowed.
judge() {
  awk -F'\t' -v allowfile="$2" '
    FILENAME == allowfile { if ($0 !~ /^#/ && $0 !~ /^[ \t]*$/) { n = split($0, a, "|"); if (n >= 4 && a[3] ~ /^[0-9]+$/) { allow[a[1] "\t" a[2]] = a[3] + 0 } else print "bad allow line: " $0 > "/dev/stderr" } ; next }
    { k = $1 "\t" $2; found[k]++; if (!(k in first)) first[k] = $3; rule[k] = $1; key[k] = $2 }
    END {
      for (k in found) {
        al = (k in allow) ? allow[k] : 0
        if (found[k] > al) printf "%s: %s: %s%s\n", rule[k], key[k], first[k], (found[k] > 1 ? " (and " found[k] - 1 " more)" : "")
        else if (found[k] < al) printf "%s: %s: found %d, the allow file says %d: lower it\n", rule[k], key[k], found[k], al
      }
      for (k in allow) if (!(k in found)) { split(k, kk, "\t"); printf "%s: %s: stale allow line, delete it\n", kk[1], kk[2] }
    }' "$2" "$1"
}

copy_tree() {
  mkdir -p "$1/tests"
  for f in "$SRCDIR/$WS" "$SRCDIR/$CAPTURE" "$SRCDIR/$CONTAIN"; do cp "$f" "$1/"; done
  cp "$SRCDIR/$QUESTIONS_PY" "$1/tests/"
}

# canary RULE FILE TEXT - the rule must name the offender planted at the end of a copy of FILE.
canary() {
  rule=$1; file=$2; text=$3
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  printf '%b\n' "$text" >> "$WORK/copy/$file"
  scan_tree "$WORK/copy" "$WORK/canary.found"
  judge "$WORK/canary.found" "$WORK/allow" > "$WORK/canary.out" 2>/dev/null
  grep -q "^$rule: " "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_py - G6: a copy of the test list with one number changed.
canary_py() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  awk '{ if ($0 ~ /^    "inside": 1,/) print "    \"inside\": 99,"; else print }' "$SRCDIR/$QUESTIONS_PY" > "$WORK/copy/$QUESTIONS_PY"
  scan_tree "$WORK/copy" "$WORK/canary.found"
  judge "$WORK/canary.found" "$WORK/allow" > "$WORK/canary.out" 2>/dev/null
  grep -q "^G6: " "$WORK/canary.out" || problem "canary G6: a changed question number was not named (the rule is blind)"
}

if [ -f "$ALLOW" ]; then cp "$ALLOW" "$WORK/allow"; else : > "$WORK/allow"; problem "no allow file at $ALLOW"; fi

for f in "$WS" "$CAPTURE" "$CONTAIN" "$QUESTIONS_PY"; do
  [ -f "$SRCDIR/$f" ] || problem "$f not found under $SRCDIR (the scan is blind)"
done
if [ -s "$WORK/problems" ]; then
  echo "check-git-question: FAIL"; cat "$WORK/problems"; exit $BAD
fi

scan_tree "$SRCDIR" "$WORK/real.found"
judge "$WORK/real.found" "$WORK/allow" >> "$WORK/problems" 2>"$WORK/allow.err"
[ -s "$WORK/allow.err" ] && { problem "the allow file $ALLOW has malformed lines:"; cat "$WORK/allow.err" >> "$WORK/problems"; }

# One canary per rule: a body that breaks it, which must be named.
canary G1 "$WS" 'static void planted_g1(void)\n{\n char *o = ws_git_run(WS_GITQ_INSIDE, "x", NULL, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);\n free(o);\n}'
canary G1 "$WS" 'static void planted_g1_zero(void)\n{\n char *o = ws_git_run_with(WS_GITQ_INSIDE, "x", 0, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE, NULL);\n free(o);\n}'
canary G2 "$WS" 'static int planted_g2(void)\n{\n int st = 0;\n char *o = ws_git_run(WS_GITQ_INSIDE, "x", &st, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);\n int yes = o && !strncmp(o, "true", 4);\n free(o);\n return yes + ws_git_reply_of(st);\n}'
canary G2 "$WS" 'static int planted_g2_index(void)\n{\n int st = 0;\n char *out = ws_git_run(WS_GITQ_INSIDE, "x", &st, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);\n int yes = out && out[0] == 1;\n free(out);\n return yes + ws_git_reply_of(st);\n}'
canary G3 "$WS" 'static int planted_g3(int status)\n{\n return status == WPE_FACE_EXIT_REFUSED;\n}'
canary G3 "$WS" 'static int planted_g3_number(void)\n{\n int status = 0;\n char *o = ws_git_run(WS_GITQ_INSIDE, "x", &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);\n free(o);\n return ws_git_reply_of(status) + (status == 127);\n}'
canary G3 "$WS" '#define PLANTED_ALIAS WS_GIT_ROOM_REFUSED'
canary G4 "$WS" 'static int planted_g4(void)\n{\n int st = 0;\n char *o = ws_git_run(WS_GITQ_INSIDE, "x", &st, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);\n free(o);\n return st;\n}'
canary G5 "$WS" 'static void planted_g5(void)\n{\n ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ);\n}'
canary G5 "$WS" 'static int planted_g5_not(void)\n{\n return !ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ);\n}'
canary G5 "$WS" 'static int planted_g5_zero(void)\n{\n return ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ) == 0;\n}'
canary G5 "$WS" 'static int planted_g5_if(void)\n{\n if (ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ)) return 1;\n return 0;\n}'
canary G5 "$WS" 'static int planted_g5_while(void)\n{\n while (ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ)) return 1;\n return 0;\n}'
canary G5 "$WS" 'static int planted_g5_and(int a)\n{\n return a && ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ);\n}'
canary G5 "$WS" 'static int planted_g5_or(int a)\n{\n return a || ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ);\n}'
canary G5 "$WS" 'static int planted_g5_cond(void)\n{\n return ws_git_ask(WS_GITQ_INSIDE, "x", WS_GIT_KIND_READ) ? 1 : 2;\n}'
canary G3 "$WS" 'static int planted_g3_file_69(int code)\n{\n return code == 69;\n}'
canary G3 "$WS" 'static int planted_g3_file_127(int code)\n{\n return 127 != code;\n}'
canary G8 "$WS" '#define PLANTED_ASK ws_git_ask'
canary_py
canary G7 "$CAPTURE" 'static char *planted_g7(int *st, int *to)\n{\n return ai_capture_not_started(st, to, 1, 2);\n}'
canary G7 "$CONTAIN" 'static int planted_g7_contain(void)\n{\n return contain_start_refused();\n}'
canary G8 "$WS" 'static void *planted_g8 = ws_git_run;'
canary G9 "$WS" 'static const char *planted_g9 = "cd x && echo k=$(git rev-parse HEAD 2>/dev/null)";'
# A line of the allow file that matches nothing must be named as stale.
cp "$WORK/allow" "$WORK/allow.stale"
printf 'G2|planted_nothing|1|no such function\n' >> "$WORK/allow.stale"
judge "$WORK/real.found" "$WORK/allow.stale" 2>/dev/null | grep -q "stale allow line" ||
  problem "canary stale: a stale allow line was not named"

if [ -s "$WORK/problems" ]; then
  echo "check-git-question: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-git-question: ok (9 rules, 25 canaries)"
exit 0
