#!/bin/sh
# check-assistant-focus.sh -- the assistant never changes the window the user types in.
#
# The window in front changes only by the user's key, click or command, in the
# step of that key.  A run that ends, a review that is ready or an answer that
# arrives writes where its window stands and says on the status row which key
# shows it: a pane raised over a user who types takes his letters, and an Enter
# sends a line of his code to the model.  This script names a function of an
# assistant's file (we_ai*.c) that calls something that raises, switches or
# opens a window in front, or one of the assistant's own doors to the pane,
# unless tests/assistant-focus.allow names it with the command it is part of.
#
#   check-assistant-focus.sh [--srcdir DIR] [--allow FILE]
#
# The allow file, one line for each function and name:
#
#   file function called count reason
#
# The count is exact: a line that matches nothing is stale and fails.

HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=$(cd "$HERE/.." && pwd)
ALLOW="$HERE/assistant-focus.allow"
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift ;;
    --allow) ALLOW=$2; shift ;;
  esac
  shift
done
. "$HERE/workdir.sh"
work_dir assistant-focus 99
BLANK_C=$(cat "$HERE/blank-c.awk")

# What puts a window in front, and the bare writer that opens Messages in front.
RAISES='e_switch_window e_window_raise e_window_open e_window_pane_open e_window_view_open e_edit e_edit_outcome e_edit_new_unnamed e_ed_next e_ed_front_to_back e_d_p_message e_ed_zoom'
# The assistant's own doors: each one only from the step of a user's key.
DOORS='ai_chat_go_to_pane ai_chat_offer_input ai_question_go_to_place e_ai_chat_close wpe_ai_cancel'

# scan FILE...: "file function called count" for each function that names one of them.
scan() {
  for f in "$@"; do
    awk -v file="$(basename "$f")" -v names="$RAISES $DOORS" "$BLANK_C"'
      BEGIN { n = split(names, want, " ") }
      FNR == 1 { fn = ""; blank_incom = 0 }
      {
        line = blank_c($0, 0)
        if (line ~ /^[A-Za-z_]/ && line ~ /[(]/) {
          if (line ~ /;[ \t]*$/) next                 # a prototype
          head = line; sub(/[(].*/, "", head)
          k = split(head, w, /[^A-Za-z0-9_]+/)
          while (k > 0 && w[k] == "") k--
          if (k > 0) fn = w[k]
          sub(/^[^(]*[(]/, "", line)
        }
        for (i = 1; i <= n; i++) {
          rest = line
          while ((at = index(rest, want[i])) > 0) {
            before = at > 1 ? substr(rest, at - 1, 1) : " "
            after = substr(rest, at + length(want[i]), 1)
            if (before !~ /[A-Za-z0-9_]/ && after !~ /[A-Za-z0-9_]/) hits[fn " " want[i]]++
            rest = substr(rest, at + length(want[i]))
          }
        }
      }
      END { for (h in hits) print file " " h " " hits[h] }
    ' "$f"
  done | sort
}

problems=0
fail() {
  echo "check-assistant-focus: $1"
  problems=$((problems + 1))
}

scan "$SRCDIR"/we_ai*.c > "$WORK/found"
grep -v '^#' "$ALLOW" | awk 'NF >= 5 { print $1 " " $2 " " $3 " " $4 }' | sort > "$WORK/allowed"
[ -s "$WORK/found" ] || fail "blind: the scan of $SRCDIR/we_ai*.c finds nothing"
comm -23 "$WORK/found" "$WORK/allowed" > "$WORK/offenders"
while read -r line; do
  fail "$line: a window comes in front outside a command of the user (file function called count)"
done < "$WORK/offenders"
stale=$(comm -13 "$WORK/found" "$WORK/allowed")
[ -z "$stale" ] || fail "stale allow line: $stale"

# The canaries: a planted raise, a planted door and a line written by the bare
# writer are named; a call in a comment, in a string or of a longer name is not.
cat > "$WORK/planted.c" <<'EOF'
static void planted_end(ECNT *cn, FENSTER *w)
{
 e_window_raise(cn, w);
}

static void planted_door(FENSTER *f)
{
 ai_chat_go_to_pane(f);
}

static void planted_line(char *line, FENSTER *f)
{
 e_d_p_message(line, f, 0);
}

static void planted_late(void)
{
 wpe_paint_show(e_switch_window, 0, "a kept switch");
}

static void planted_good(FENSTER *f)
{
 /* e_switch_window(1, f) is not called here */
 say("e_window_raise(cn, f)");
 wpe_ai_message("x", f);
 e_window_pane_open_behind(f->ed, WPE_PANE_ASSISTANT);
}
EOF
want="planted.c planted_door ai_chat_go_to_pane 1
planted.c planted_end e_window_raise 1
planted.c planted_late e_switch_window 1
planted.c planted_line e_d_p_message 1"
[ "$(scan "$WORK/planted.c")" = "$want" ] || fail "canary: the scan names $(scan "$WORK/planted.c")"

if [ "$problems" -ne 0 ]; then
  echo "check-assistant-focus: FAIL ($problems)"
  exit 1
fi
echo "check-assistant-focus: ok ($(wc -l < "$WORK/found") call(s), each in the step of a user's key)"
exit 0
