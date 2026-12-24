#!/bin/sh
# check-lsp-worksheet-close.sh -- a document the editor moves away from is
# closed to the language server before the next one is opened.
#
# A server keeps the text it was first given for a document until it is
# closed.  A Scala file opened with a byte order mark stays held without the
# mark when a worksheet is taken into focus beside it, and its first line's
# columns come out one short.  e_lsp_focus_worksheet (we_debug.c) must call
# e_lsp_did_close before the e_lsp_did_open of the worksheet.
#
#   check-lsp-worksheet-close.sh [--srcdir DIR] [--file FILE]
#   check-lsp-worksheet-close.sh --selftest
#
# The wire part (didClose reaches the server) is a row of test_lsp_requests.

srcdir=${srcdir:-.}
file=
selftest=0
while [ $# -gt 0 ]; do
  case "$1" in
    --srcdir) srcdir=$2; shift 2 ;;
    --file) file=$2; shift 2 ;;
    --selftest) selftest=1; shift ;;
    *) echo "check-lsp-worksheet-close: unknown option $1" >&2; exit 2 ;;
  esac
done

# check_file FILE -- print the problem and return 1, or return 0.
check_file() {
  awk '
    /^static void e_lsp_focus_worksheet\(FENSTER \*f\)$/ { infn = 1; next }
    /^static void e_lsp_open_text\(FENSTER \*f\)$/ { inopen = 1; has_opener = 1; next }
    infn && /^}/ { infn = 0 }
    inopen && /^}/ { inopen = 0 }
    inopen && /e_lsp_did_open[ ]*\(/ { opener_opens = 1 }
    infn && /e_lsp_did_close[ ]*\(/ && !close_at { close_at = NR }
    infn && /(e_lsp_did_open|e_lsp_open_text)[ ]*\(/ && !open_at { open_at = NR }
    END {
      if (!open_at) { print "e_lsp_focus_worksheet: no e_lsp_did_open (or e_lsp_open_text) found (the scan is blind)"; exit 1 }
      if (has_opener && !opener_opens) { print "e_lsp_open_text no longer calls e_lsp_did_open (the scan is blind)"; exit 1 }
      if (!close_at) { print "e_lsp_focus_worksheet opens a second document without closing the first"; exit 1 }
      if (close_at > open_at) { print "e_lsp_focus_worksheet closes the first document after opening the second"; exit 1 }
    }' "$1"
}

if [ "$selftest" = 1 ]; then
  . "$(dirname "$0")/workdir.sh"
  work_dir lsp-ws-close
  tmp=$WORK
  printf 'static void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_did_open(g, p, t);\n}\n' > "$tmp/open_only.c"
  printf 'static void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_did_close(g, p);\n e_lsp_did_open(g, p, t);\n}\n' > "$tmp/good.c"
  printf 'static void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_did_open(g, p, t);\n e_lsp_did_close(g, p);\n}\n' > "$tmp/late.c"
  printf 'static void e_lsp_open_text(FENSTER *f)\n{\n e_lsp_did_open(g, p, t);\n}\nstatic void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_did_close(g, p);\n e_lsp_open_text(f);\n}\n' > "$tmp/via_text.c"
  printf 'static void e_lsp_open_text(FENSTER *f)\n{\n e_lsp_did_open(g, p, t);\n}\nstatic void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_open_text(f);\n}\n' > "$tmp/via_text_open_only.c"
  printf 'static void e_lsp_open_text(FENSTER *f)\n{\n e_lsp_sync(f);\n}\nstatic void e_lsp_focus_worksheet(FENSTER *f)\n{\n e_lsp_did_close(g, p);\n e_lsp_open_text(f);\n}\n' > "$tmp/blind.c"
  check_file "$tmp/via_text.c" >/dev/null || { echo "selftest: a close before the open by e_lsp_open_text failed"; rm -r "$tmp"; exit 1; }
  check_file "$tmp/via_text_open_only.c" >/dev/null && { echo "selftest: an open by e_lsp_open_text with no close passed"; rm -r "$tmp"; exit 1; }
  check_file "$tmp/blind.c" >/dev/null && { echo "selftest: an opener that opens nothing passed"; rm -r "$tmp"; exit 1; }
  check_file "$tmp/open_only.c" >/dev/null && { echo "selftest: an open with no close passed"; rm -r "$tmp"; exit 1; }
  check_file "$tmp/late.c" >/dev/null && { echo "selftest: a close after the open passed"; rm -r "$tmp"; exit 1; }
  check_file "$tmp/good.c" >/dev/null || { echo "selftest: a close before the open failed"; rm -r "$tmp"; exit 1; }
  rm -r "$tmp"
  echo "check-lsp-worksheet-close: selftest ok"
  exit 0
fi

[ -n "$file" ] || file=$srcdir/we_debug.c
if out=$(check_file "$file"); then
  echo "check-lsp-worksheet-close: ok"
  exit 0
fi
echo "check-lsp-worksheet-close: FAIL"
echo "$out"
exit 1
