#!/bin/sh
# check-ai-question-net.sh -- every question of the assistant opens through the net.
#
# A question or review of the assistant opens by itself only for a user who
# pressed no key since his last act.  When he went on typing, the question
# opens unarmed: no key but Esc and the arming key answers it.  That holds
# only if every opener reads its answer through wpe_ai_question_key and says
# it opened with wpe_ai_question_opens.  This script names a function of an
# assistant's file that reads a key as a question (wpe_paint_ask_key,
# wpe_paint_modal_getch, wpe_paint_box_key, wpe_paint_letter_getch) and does
# not call both, unless tests/ai-question-net.allow says why it is not one.
#
#   check-ai-question-net.sh [--srcdir DIR] [--selftest]

HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=$(cd "$HERE/.." && pwd)
SELFTEST=0
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift ;;
    --selftest) SELFTEST=1 ;;
  esac
  shift
done
ALLOW="$HERE/ai-question-net.allow"
. "$HERE/workdir.sh"
work_dir aqnet 99

# scan FILE...: print "file function" for each function that reads a key as a
# question and misses the net.
scan() {
  for f in "$@"; do
    awk -v file="$(basename "$f")" '
      function flush() {
        if (fn != "" && reads && !(key && opens)) print file " " fn
      }
      /^[A-Za-z_][A-Za-z0-9_ *]*[ *]([A-Za-z_][A-Za-z0-9_]*)\(/ && $0 !~ /;[ \t]*$/ {
        flush()
        name = $0; sub(/\(.*/, "", name); n = split(name, w, /[ *]+/); fn = w[n]
        reads = 0; key = 0; opens = 0; next
      }
      /wpe_paint_ask_key\(|wpe_paint_modal_getch\(|wpe_paint_box_key\(|wpe_paint_letter_getch\(/ { reads = 1 }
      /wpe_ai_question_key\(/ { key = 1 }
      /wpe_ai_question_opens\(/ { opens = 1 }
      END { flush() }
    ' "$f"
  done
}

problems=0
list=$(ls "$SRCDIR"/we_ai*.c)
scan $list | sort -u > "$WORK/found"
grep -v '^#' "$ALLOW" | awk 'NF >= 2 { print $1 " " $2 }' | sort -u > "$WORK/allowed"
comm -23 "$WORK/found" "$WORK/allowed" > "$WORK/offenders"
comm -13 "$WORK/found" "$WORK/allowed" > "$WORK/stale"
while read -r line; do
  [ -n "$line" ] || continue
  echo "check-ai-question-net: $line reads a key as a question without wpe_ai_question_opens and wpe_ai_question_key"
  problems=$((problems + 1))
done < "$WORK/offenders"
while read -r line; do
  [ -n "$line" ] || continue
  echo "check-ai-question-net: stale allow line (the function is gone or goes through the net): $line"
  problems=$((problems + 1))
done < "$WORK/stale"

# The canary: a planted opener that reads with the plain reader is named, and
# one behind the net is not.
cat > "$WORK/planted.c" <<'EOF'
static int planted_bad(FENSTER *f, WpeAsk *ask)
{
 return wpe_paint_ask_key(ask);
}

static int planted_good(FENSTER *f, WpeAsk *ask)
{
 wpe_ai_question_opens(f);
 return wpe_ai_question_key(ask);
}
EOF
scan "$WORK/planted.c" > "$WORK/planted.out"
if [ "$(cat "$WORK/planted.out")" != "planted.c planted_bad" ]; then
  echo "check-ai-question-net: canary: the scan does not name the planted opener alone: $(cat "$WORK/planted.out")"
  problems=$((problems + 1))
fi

if [ "$problems" -ne 0 ]; then
  echo "check-ai-question-net: FAIL ($problems)"
  exit 1
fi
echo "check-ai-question-net: ok ($(wc -l < "$WORK/found") function(s) read a key as a question, all through the net or allowed)"
exit 0
