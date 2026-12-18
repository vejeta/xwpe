#!/bin/sh
# check-window-closed.sh -- closed-window decisions have one owner, we_closed.c.
#
# A closed window refuses a text-changing key or command through we_closed.c.
# A private ins comparison, a second copy of its refusal text, an unapproved
# owner-symbol import, a command that changes text before asking, or a second
# ask in the key loop bypasses that contract.
#
#   check-window-closed.sh [--allow FILE] [--srcdir DIR] [--nm NM]
#                          [--list] [--selftest] [OBJECT ...]
#
# Findings and tests/window-closed.allow share this form:
#   file|rN|function|count|reason
# Counts are exact: a stale allowance fails just as a new offender does.
# Rule 3 reads real objects when WINDOW_CLOSED_OBJECTS or OBJECT arguments are
# supplied (make check does so).  A source-only run says that it defers symbols.
# --selftest plants and names an offender for every rule and checks the negatives.
#
# Exit: 0 clean, 1 offenders, a stale allowance, or a blind scanner.

ALLOW=
SRCDIR=${srcdir:-.}
SELFTEST=0
LIST=0
BAD=1
HERE=$(dirname "$0")
NMTOOL=${NM:-nm}
OBJECTS=

while [ $# -gt 0 ]; do
  case $1 in
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    --nm) shift; NMTOOL=$1 ;;
    --list) LIST=1 ;;
    --selftest) SELFTEST=1 ;;
    -*) echo "check-window-closed: unknown argument $1" >&2; exit $BAD ;;
    *) OBJECTS="$OBJECTS $1" ;;
  esac
  shift
done
[ -n "$OBJECTS" ] || OBJECTS=${WINDOW_CLOSED_OBJECTS:-}
[ -n "$ALLOW" ] || ALLOW=$HERE/window-closed.allow

. "$HERE/workdir.sh"
. "$HERE/objsyms.sh"
work_dir window-closed $BAD
BLANK_C=$(cat "$HERE/blank-c.awk")

# Every dispatch destination is checked at its definition.  Undo and Redo have
# deliberately tiny wrappers around the guarded e_make_rudo, so their public
# names are accepted in dispatch tables without weakening the definition check.
COMMANDS='
we_block.c:e_blck_del
we_block.c:e_edt_del
we_block.c:e_edt_einf
we_block.c:e_blck_move
we_block.c:e_changecase_dialog
we_block.c:e_blck_to_left
we_block.c:e_blck_to_right
we_block.c:e_blck_read
we_block.c:e_replace
we_edit.c:e_make_rudo
we_edit.c:e_cursor_letter_deletes
we_edit.c:e_delete_to_eol_command
we_edit.c:e_delete_word_left_command
we_edit.c:e_help_mark_block
we_edit.c:e_help_page_end_command
we_edit.c:e_help_marks_delete_command
we_progn.c:e_mk_beauty
we_progn.c:e_p_beautify
we_debug.c:e_lsp_ui_complete
we_debug.c:e_lsp_ui_code_actions
we_debug.c:e_lsp_ui_format
we_debug.c:e_lsp_ui_rename
'
ALIASES=' e_make_undo e_make_redo '
ACTIONS='BLOCK_DELETE EDIT_UNDO EDIT_REDO EDIT_CUT EDIT_PASTE BLOCK_MOVE
BLOCK_READ BLOCK_INDENT BLOCK_UNINDENT BLOCK_CASE BLOCK_BEAUTIFY BEAUTIFY
REPLACE DELETE_TO_EOL DELETE_WORD_LEFT DELETE_WORD_RIGHT DELETE_LINE
HELP_MARK_BUTTON HELP_MARK_LINE HELP_MARK_HEADER HELP_MARK_END HELP_MARKS_DELETE
LSP_COMPLETE LSP_FORMAT LSP_RENAME LSP_CODE_ACTIONS'

# statements DIR - one C statement per line, as file|line|function|header|text.
# Comments and literal bodies are blanked for brace matching.  Splitting at
# semicolons and braces makes a declaration initializer a statement, and keeps
# a function whose opening brace is on the next line attached to its name.
statements() {
  for src in "$1"/*.c "$1"/*.h; do
    [ -f "$src" ] || continue
    awk -v base="$(basename "$src")" "$BLANK_C"'
      function fname(t, n) {
        if (!match(t, /[A-Za-z_][A-Za-z0-9_]*[ ]*\(/)) return ""
        n = substr(t, RSTART, RLENGTH)
        sub(/[ ]*\($/, "", n)
        return n
      }
      function emit(l, f, h, t) {
        gsub(/[ \t]+/, " ", t)
        sub(/^ /, "", t)
        if (t ~ /^[{}]?$/) return
        print base "|" l "|" f "|" h "|" t
      }
      FNR == 1 { blank_incom = 0; depth = 0; fn = ""; stmt = ""; pp = ""; inpp = 0 }
      {
        raw = $0
        line = blank_c(raw, 0)
        if (inpp) {
          pp = pp " " line
          if (raw !~ /\\$/) { emit(ppl, "", 0, pp); inpp = 0; pp = "" }
          next
        }
        if (line ~ /^[ \t]*#/) {
          ppl = FNR; pp = line
          if (raw ~ /\\$/) { inpp = 1; next }
          emit(ppl, "", 0, pp); pp = ""
          next
        }
        while (line != "") {
          if (!match(line, /[;{}]/)) {
            if (line ~ /[^ \t]/) {
              if (stmt == "") startl = FNR
              stmt = stmt " " line
            }
            break
          }
          d = substr(line, RSTART, 1)
          piece = substr(line, 1, RSTART)
          line = substr(line, RSTART + 1)
          if (stmt == "") startl = FNR
          stmt = stmt " " piece
          hdr = 0
          if (d == "{") {
            # Function opening braces start in column one in this C source.
            # Re-anchor there: #if/#else alternatives can otherwise leave the
            # lexical depth wrong even though every compiled branch balances.
            if (RSTART == 1 && stmt ~ /\(/) {
              depth = 0
              fn = fname(stmt)
              hdr = 1
            }
            depth++
          }
          emit(startl, fn, hdr, stmt)
          if (d == "}") {
            if (RSTART == 1) depth = 0
            else depth--
            if (depth <= 0) { depth = 0; fn = "" }
          }
          stmt = ""
        }
      }' "$src"
  done
}

# mentions DIR - rule 2 matches every mention, including sprintf arguments.
# This separate comment-only pass retains the two literal spellings.
mentions() {
  for src in "$1"/*.c "$1"/*.h; do
    [ -f "$src" ] || continue
    case $(basename "$src") in we_closed.c|edit.h) continue ;; esac
    awk -v base="$(basename "$src")" "$BLANK_C"'
      FNR == 1 { blank_incom = 0 }
      {
        line = blank_c($0, 1)
        restline = line
        n = 0
        while (match(restline, /E_SAY_READ_ONLY|E_SAY_ASSISTANT_BUSY|"Read-only window"|"assistant is working"/)) {
          n++
          restline = substr(restline, RSTART + RLENGTH)
        }
        if (n) print base "|r2line|" FNR "|" n "|" line
      }' "$src"
  done
}

# scan_rules - rule 1, rule 4 (including reverse action lookup), and rule 5.
# Input is the statement stream.  Output is the common counted finding form.
# The two lists span lines, so they reach awk through the environment: a -v
# value is read as a string literal, and the BSDs' awk refuses a newline in
# one ("newline in string").
scan_rules() {
  WCLOSED_COMMANDS=$COMMANDS WCLOSED_ACTIONS=$ACTIONS awk -F'|' -v aliases="$ALIASES" '
    BEGIN {
      commands = ENVIRON["WCLOSED_COMMANDS"]
      actions = ENVIRON["WCLOSED_ACTIONS"]
      nc = split(commands, c, " ")
      for (i = 1; i <= nc; i++) if (c[i] != "") listed[c[i]] = 1
      na = split(actions, a, " ")
    }
    {
      file = $1; line = $2; fn = $3; text = $5
      for (i = 6; i <= NF; i++) text = text "|" $i
      key = file ":" fn
      if (fn == "") fn = "(outside)"

      if (file != "we_closed.c") {
        rest = text
        while (match(rest, /ins[ \t]*(!=|==)[ \t]*(WPE_INS_READONLY|8)([^A-Za-z0-9_]|$)/)) {
          r1[key]++; rest = substr(rest, RSTART + RLENGTH)
        }
        rest = text
        while (match(rest, /(WPE_INS_READONLY|8)[ \t]*(!=|==)[ \t]*([A-Za-z_][A-Za-z0-9_]*[ \t]*->[ \t]*)?ins([^A-Za-z0-9_]|$)/)) {
          r1[key]++; rest = substr(rest, RSTART + RLENGTH)
        }
      }

      if (key in listed) {
        seen[key] = 1
        if (!asked[key] && text ~ /(e_edit_window|wpe_window_refuses_edit)[ \t]*[(]/) {
          asked[key] = 1
        } else if (!asked[key] && text ~ /(e_blk_|e_buffer_|e_ins_|e_del_|e_edit_action_run|e_copy_block|e_clip_|WpeCreateFileManager|e_init_opt_kst|e_switch_window)[ \t]*[(]/) {
          early[key]++
        }
      }
      if (key == "we_edit.c:e_eingabe")
        keyloop += gsub(/wpe_window_refuses_edit[ \t]*[(]/, "", text)

      # A case arm contributes the function it calls.  An action tested inside
      # an already listed handler contributes that handler (the three cursor
      # letter deletions take this path).  Menu and LSP rows contribute their
      # bound function.  Unknown destinations are findings at END.
      for (i = 1; i <= na; i++) {
        action = a[i]
        token = "WPE_ACT_" action
        if (!index(text, token)) continue
        if (file == "we_edit.c" && text ~ ("case[ \t]+" token "([^A-Za-z0-9_]|$)")) {
          rest = text
          sub(/^.*case[ \t]+/, "", rest)
          sub(/^[^:]*:/, "", rest)
          if (match(rest, /[A-Za-z_][A-Za-z0-9_]*[ \t]*[(]/)) {
            callee = substr(rest, RSTART, RLENGTH)
            sub(/[ \t]*[(]$/, "", callee)
            destination[action SUBSEP callee] = 1
            actionseen[action] = 1
          }
        } else if (file == "we_edit.c" && (key in listed || index(aliases, " " fn " "))) {
          destination[action SUBSEP fn] = 1
          actionseen[action] = 1
        }
        if (file == "we_menus.c" && text ~ /BOUND[ \t]*[(]/) {
          nf = split(text, part, ",")
          if (nf >= 6) {
            act = part[6]; callee = part[5]
            gsub(/[ \t]/, "", act); gsub(/[ \t]/, "", callee)
            if (act == token) {
              destination[action SUBSEP callee] = 1
              actionseen[action] = 1
            }
          }
        }
        if (file == "we_debug.c" && text ~ /^WPE_ACT_LSP_/ && text ~ /[}]/) {
          nf = split(text, part, ",")
          if (nf >= 4) {
            act = part[1]; callee = part[4]
            gsub(/[^A-Za-z0-9_]/, "", act)
            gsub(/[^A-Za-z0-9_]/, "", callee)
            if (act == token) {
              destination[action SUBSEP callee] = 1
              actionseen[action] = 1
            }
          }
        }
      }
    }
    END {
      for (key in r1) {
        split(key, p, ":")
        print p[1] "|r1|" p[2] "|" r1[key] "|ins comparison"
      }
      for (key in seen) {
        split(key, p, ":")
        if (!asked[key])
          print p[1] "|r4|" p[2] "|1|no closed-window ask"
        else if (early[key])
          print p[1] "|r4|" p[2] "|" early[key] "|text-changing call before ask"
      }
      for (key in listed) if (!(key in seen)) {
        split(key, p, ":")
        print p[1] "|r4|" p[2] "|1|listed function not found"
      }
      for (d in destination) {
        split(d, p, SUBSEP)
        if (!("we_edit.c:" p[2] in listed) &&
            !("we_block.c:" p[2] in listed) &&
            !("we_progn.c:" p[2] in listed) &&
            !("we_debug.c:" p[2] in listed) &&
            !index(aliases, " " p[2] " "))
          print "we_edit.c|r4|" p[2] "|1|unlisted destination for " p[1]
      }
      for (i = 1; i <= na; i++) if (!(a[i] in actionseen))
        print "we_edit.c|r4|(action " a[i] ")|1|no guarded dispatch destination"
      if (keyloop != 1)
        print "we_edit.c|r5|e_eingabe|1|wpe_window_refuses_edit count is " (keyloop + 0) ", expected 1"
    }'
}

scan_sources() {
  statements "$1" > "$WORK/statements"
  scan_rules < "$WORK/statements"
  mentions "$1" > "$WORK/mentions"
  awk -F'|' 'NR == FNR {
      if ($3 != "") fn[$1 SUBSEP $2] = $3
      next
    }
    {
      best = 0; found = "(outside)"
      for (place in fn) {
        split(place, p, SUBSEP)
        if (p[1] == $1 && p[2] <= $3 && p[2] >= best) {
          best = p[2]; found = fn[place]
        }
      }
      place = $1 SUBSEP found
      mentions[place] += $4
      if (!(place in sample)) sample[place] = $5
    }
    END {
      for (place in mentions) {
        split(place, p, SUBSEP)
        print p[1] "|r2|" p[2] "|" mentions[place] "|" sample[place]
      }
    }' "$WORK/statements" "$WORK/mentions"
}

object_base() {
  ob=$(basename "$1")
  case $ob in *-we_*) ob=${ob#*-we_} ;; esac
  echo "$ob"
}

# scan_symbols - rule 3 from real objects.  Undefined symbols are calls that
# reach around the owner; removed global definitions are alternate owners.
scan_symbols() {
  [ -n "$OBJECTS" ] || return 0
  for obj in $OBJECTS; do
    if [ ! -f "$obj" ]; then
      echo "$obj|r3|(object)|1|listed object is not on disk"
      continue
    fi
    base=$(object_base "$obj")
    "$NMTOOL" -u "$obj" 2>/dev/null | nm_undefined_source_names | sort -u |
      awk -v base="$base" '
        $0 == "wpe_ai_window_locked" && base != "we_closed.o" {
          print base "|r3|(object)|1|U " $0
        }
        $0 == "wpe_closed_say" && base != "we_closed.o" {
          print base "|r3|(object)|1|U " $0
        }
        $0 == "e_buffer_closed" {
          print base "|r3|(object)|1|U " $0
        }'
    "$NMTOOL" -g "$obj" 2>/dev/null | nm_defined_names | sort -u |
      awk -v base="$base" '
        $0 == "e_window_text_locked" || $0 == "e_undo_waits_for_the_assistant" {
          print base "|r3|(object)|1|removed symbol " $0
        }
        $0 == "e_buffer_closed" {
          print base "|r3|(object)|1|legacy definition " $0
        }
        $0 == "wpe_buffer_say_read_only" && base != "we_closed.o" {
          print base "|r3|(object)|1|seam defined outside owner " $0
        }
        $0 == "wpe_closed_say" && base != "we_closed.o" {
          print base "|r3|(object)|1|owner defined elsewhere " $0
        }'
  done
}

# allowed - counted allowances only; comments and malformed rows are ignored.
allowed() {
  [ -f "$ALLOW" ] || return 0
  grep -v '^[ \t]*#' "$ALLOW" | awk -F'|' -v objects="$OBJECTS" \
    'NF >= 5 && (objects != "" || $2 != "r3") { print $1 "|" $2 "|" $3 "|" $4 }' | sort
}

findings() {
  scan_sources "$SRCDIR"
  if [ -n "$OBJECTS" ]; then
    scan_symbols
  else
    echo "check-window-closed: no objects supplied; rule 3 runs under make check" >&2
  fi
}

fail=
findings | sort > "$WORK/found-all"
awk -F'|' 'NF >= 4 { print $1 "|" $2 "|" $3 "|" $4 }' "$WORK/found-all" > "$WORK/found"
allowed > "$WORK/allowed"
if ! diff "$WORK/allowed" "$WORK/found" > "$WORK/diff"; then
  echo "check-window-closed: findings differ from $ALLOW"
  echo "(< the allow file, > what was found):"
  cat "$WORK/diff"
  awk -F'|' 'NF >= 5 { print }' "$WORK/found-all"
  fail=1
fi

if [ $LIST -eq 1 ]; then
  cat "$WORK/found-all"
  [ -n "$fail" ] && exit $BAD
  exit 0
fi

# selftest_name LABEL NEEDLE FILE - name one exact canary, not merely its rule.
selftest_name() {
  if grep -F "$2" "$3" >/dev/null; then
    echo "selftest $1: named $2"
  else
    echo "check-window-closed: blind scanner: $1 ($2) was not named" >&2
    fail=1
  fi
}

# selftest_absent LABEL NEEDLE FILE - a permitted shape must stay unnamed.
selftest_absent() {
  if grep -F "$2" "$3" >/dev/null; then
    echo "check-window-closed: false positive: $1 ($2) was named" >&2
    fail=1
  else
    echo "selftest negative: $1 not named"
  fi
}

if [ $SELFTEST -eq 1 ]; then
  mkdir "$WORK/c" || exit $BAD
  cp "$SRCDIR"/*.c "$SRCDIR"/*.h "$WORK/c/"
  cat >> "$WORK/c/we_block.c" <<'EOF'
static void wclosed_canary_r1(FENSTER *f)
{
 if (f->ins == WPE_INS_READONLY) return;
}
static void wclosed_negative_assignment(FENSTER *f)
{
 f->ins = WPE_INS_READONLY;
}
static void wclosed_canary_r2_sprintf(FENSTER *f)
{
 sprintf(line, E_SAY_READ_ONLY);
}
EOF
  cat >> "$WORK/c/we_edit.c" <<'EOF'
static void wclosed_canary_r2(FENSTER *f)
{
 e_status_say_until_key(f, E_SAY_READ_ONLY);
}
static void wclosed_canary_dispatch(FENSTER *f)
{
 switch (action) {
 case WPE_ACT_BLOCK_DELETE:
  wclosed_canary_action(f);
  break;
 }
}
EOF
  # Remove the one ask from e_blck_del in the scratch copy.
  awk 'index($0, "f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_DELETE));") {
         print " f = f;"; next
       }
       { print }' "$WORK/c/we_block.c" > "$WORK/block-mutated.c"
  cp "$WORK/block-mutated.c" "$WORK/c/we_block.c"
  # Add a second ask to the real key loop, e_eingabe.
  awk 'index($0, "if (e_key_edits_text(c, f) && wpe_window_refuses_edit(f)) continue;") {
         print; print "  if (wpe_window_refuses_edit(f)) continue;"; next
       }
       { print }' "$WORK/c/we_edit.c" > "$WORK/edit-mutated.c"
  cp "$WORK/edit-mutated.c" "$WORK/c/we_edit.c"

  scan_sources "$WORK/c" | sort > "$WORK/selftest-source"
  selftest_name "rule 1" 'we_block.c|r1|wclosed_canary_r1|' "$WORK/selftest-source"
  selftest_name "rule 2 say" 'we_edit.c|r2|wclosed_canary_r2|' "$WORK/selftest-source"
  selftest_name "rule 2 sprintf" 'we_block.c|r2|wclosed_canary_r2_sprintf|' "$WORK/selftest-source"
  selftest_name "rule 4 missing ask" 'we_block.c|r4|e_blck_del|1|no closed-window ask' "$WORK/selftest-source"
  selftest_name "rule 4 action table" 'we_edit.c|r4|wclosed_canary_action|1|unlisted destination for BLOCK_DELETE' "$WORK/selftest-source"
  selftest_name "rule 5" 'we_edit.c|r5|e_eingabe|1|wpe_window_refuses_edit count is 2, expected 1' "$WORK/selftest-source"
  selftest_absent "ins assignment" 'wclosed_negative_assignment' "$WORK/selftest-source"
  selftest_absent "copy uses the silent predicate" 'we_block.c|r1|e_blck_copy|' "$WORK/selftest-source"
  selftest_absent "ask is the first statement" 'we_block.c|r4|e_edt_del|' "$WORK/selftest-source"

  # Restore the block source and plant a declaration initializer before its ask.
  cp "$SRCDIR/we_block.c" "$WORK/c/we_block.c"
  awk 'index($0, "f = e_edit_window(f, wpe_action_name(WPE_ACT_BLOCK_DELETE));") {
         print " W_OPTSTR *wclosed_canary_initializer = e_init_opt_kst(f);";
         print; next
       }
       { print }' "$WORK/c/we_block.c" > "$WORK/block-initializer.c"
  cp "$WORK/block-initializer.c" "$WORK/c/we_block.c"
  scan_sources "$WORK/c" | sort > "$WORK/selftest-initializer"
  selftest_name "rule 4 initializer" 'we_block.c|r4|e_blck_del|1|text-changing call before ask' "$WORK/selftest-initializer"

  # Rule 3 uses a real compiled object, and independently proves the buffer seam.
  mkdir "$WORK/objects" || exit $BAD
  cat > "$WORK/objects/canary.c" <<'EOF'
extern void wpe_ai_window_locked(void);
void wclosed_canary_r3(void) { wpe_ai_window_locked(); }
EOF
  cat > "$WORK/objects/buffer.c" <<'EOF'
extern void wpe_closed_say(void);
void wclosed_buffer_negative(void) { wpe_closed_say(); }
EOF
  if ! ${CC:-cc} -c -o "$WORK/objects/wclosed_canary_r3.o" "$WORK/objects/canary.c" ||
     ! ${CC:-cc} -c -o "$WORK/objects/we_buffer.o" "$WORK/objects/buffer.c"; then
    echo "check-window-closed: selftest could not compile its object canaries" >&2
    fail=1
  else
    saved_objects=$OBJECTS
    OBJECTS="$WORK/objects/wclosed_canary_r3.o"
    scan_symbols > "$WORK/selftest-object"
    selftest_name "rule 3" 'wclosed_canary_r3.o|r3|(object)|1|U wpe_ai_window_locked' "$WORK/selftest-object"
    OBJECTS="$WORK/objects/we_buffer.o"
    scan_symbols > "$WORK/selftest-buffer"
    buffer_allowance='we_buffer.o|r3|(object)|1|U wpe_closed_say'
    selftest_name "buffer backstop is the approved import" "$buffer_allowance" "$WORK/selftest-buffer"
    grep -v -F "$buffer_allowance" "$WORK/selftest-buffer" > "$WORK/selftest-buffer-unapproved"
    selftest_absent "buffer backstop after its allowance" 'we_buffer.o|r3|' "$WORK/selftest-buffer-unapproved"
    OBJECTS=$saved_objects
  fi
fi

[ -n "$fail" ] && exit $BAD
echo "check-window-closed: clean"
exit 0
