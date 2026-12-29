#!/bin/sh
# check-window-life.sh -- a closed window has one owner and one lifetime.
#
# The window owner closes the window the caller names, keeps its storage until
# no action can still hold it, and lets every persistent holder know before the
# window's payload is released.  These checks keep that contract from growing
# a second close wrapper, a second free path, or another private liveness walk.
#
#   check-window-life.sh [--srcdir DIR] [--list] [--selftest]
#
# F1: the temporary top-closing wrapper is gone.
# F2: drop is owner-only apart from the buffer shadow window; reap has exactly
#     its two safe callers, main and e_quit.
# F3: a structured successor walk reports a plain window name used after a
#     closer.  Return ends a path, whole-name reassignment starts a new lifetime,
#     and break/continue/loop back edges retain their real successors.  Closer
#     candidates must be explicitly always-close or may-close.  This is not an
#     alias analysis and does not infer callees that close a window they were
#     not handed; sanitizer poison covers those cases at run time.
# F4: every file-scope or struct-member FENSTER pointer is on the declaration
#     ratchet, with a checked notice route or a bounded lifetime class.
# F5: only the owner and the listed legacy walks compare window stack entries.
# F6: the owner's ended-window poison call remains under its sanitizer macro.
#
# --list prints the measured inventories.  --selftest mutates a copy and also
# checks the required zero- and one-finding structured-flow examples.

set -u

HERE=$(dirname "$0")
. "$HERE/workdir.sh"
work_dir window-life 1
. "$HERE/strip-cache.sh"

# make check runs this from the build folder with automake's srcdir set: the
# sources are read there, not in the folder the scan runs from.
SRCDIR=${srcdir:-.}
LIST=0
SELFTEST=0
while [ $# -gt 0 ]; do
  case "$1" in
    --srcdir) SRCDIR=${2:?--srcdir needs a folder}; shift 2 ;;
    --list) LIST=1; shift ;;
    --selftest) SELFTEST=1; shift ;;
    *) printf 'usage: %s [--srcdir DIR] [--list] [--selftest]\n' "$0" >&2; exit 2 ;;
  esac
done

EXPECTED_REAPS='we_fl_fkt.c:e_quit
we_main.c:main'

ALWAYS_CLOSERS='we_edit.c:e_edit_drop_window
we_edit.c:e_edit_refuse_file
we_fl_unix.c:WpeSaveAsTranscript
we_unix.c:e_recover_into_clipboard'

# These dispatchers close their argument only for some inputs.  A fixed-point
# closer analysis would therefore reject the valid continuation on every other
# key.  Their indirect paths are exercised with ended-window poison instead.
MAY_CLOSERS='we_ai_ui.c:ai_compose_run -- only the confirmed compose action closes its window
we_edit.c:e_tst_dfkt -- only a dispatched close action closes its window
we_edit.c:e_edit_open -- only a refused file drops the window being opened
we_fl_unix.c:WpeHandleFileManager -- only transcript saving closes the input window
we_fl_unix.c:fm_left_behind -- only the add manager closes its window, and nothing of it is read after
we_opt.c:e_clear_desk -- the user may refuse a save and keep the window
we_wind.c:e_sv_window -- only the selected window-list action closes its argument'

EXPECTED_DECLARATIONS='edit.h:BUFFER.f
edit.h:ECNT.f
edit.h:FLWND.f
edit.h:W_OPTSTR.f
we_ai_ui.c:ai_async_op.f
we_ai_ui.c:ai_chat_session.ref
we_ai_ui.c:ai_model_picker.f
we_ai_ui.c:ai_spin.f
we_ai_ui.c:g_ai_chat_pane
we_ai_ui.c:g_ai_compose_win
we_ai_ui.c:g_ai_flash_ask.f
we_ai_ui.c:g_ai_flash_clear_ask.f
we_ai_ui.c:g_ai_paste_owed
we_ai_ui.c:g_ai_queue.f
we_ai_ui.c:g_ai_write_window
we_edit.c:e_text_untold
we_ai_ui.c:g_host_win
we_ai_ui.c:ai_pick_box.f
we_ai_ui.c:ai_ask_box.f
we_ai_ui.c:ai_hook_run.locked
we_ai_ui.c:ai_hook_run.pane
we_ai_wait.h:WpeAiWaitScope.window
we_cmdpal.c:KeyCodes.f
we_cmdpal.c:Palette.f
we_debug.c:E_D_A68G_SPILL.f
we_debug.c:e_lsp_tip.f
we_debug.c:g_lsp_fenster
we_debug.c:g_lsp_pending_ws
we_menue.c:WpeMainmenuBox.f
we_menue.c:WpeSubmenuBox.f
we_mouse.c:ESelectFollow.f
we_mouse.c:EScrollDrag.f
we_mouse.c:EWinDrag.f
we_opt.c:E_COLOR_BOX.f
we_opt.c:E_X_COLOR_PICKER.f
we_unix.c:E_T_COLOR_PICKER.f
we_wind.c:E_OPT_SEC_BOX.f
we_wind.c:EMessageSay.f
we_prog.c:ERunView.mf
we_pmsg.c:g_held.window
we_prog.c:g_msg_press.f
we_write.c:WriteSource.f
we_write.c:WriteEndWatch.f'

ALLOWED_WALKS='we_block.c:e_show_clipboard
we_buffer.c:buffer_is_clipboard_in_front
we_debug.c:e_lsp_on_show_text
we_debug.c:e_lsp_raise_source
we_edit.c:e_window_replaced_text_replay
we_grid_desk.c:e_screen_can_say
we_prog.c:e_build_raise_messages
we_prog.c:e_build_return_to_source
we_wind.c:e_strip_clamp_editors
we_wind.c:e_strip_find_window
we_wind.c:e_strip_split_row'

problems=0

problem() {
  printf 'check-window-life: FAIL: %s: %s\n' "$1" "$2" >&2
  problems=$((problems + 1))
}

count_lines() {
  if [ -z "$1" ]; then
    printf '0\n'
  else
    printf '%s\n' "$1" | wc -l | tr -d ' '
  fi
}

# Run one structured analysis over product C and header files.
scan_tree() {
  scan_mode=$1
  scan_dir=$2
  # What a file must spell for the analysis to have anything to say about it (tests/window-life-flow.awk).
  # Taken from the raw text, which spells all that the blanked text does: a file without the words is not
  # parsed, and the parse is most of the script's time.
  case $scan_mode in
    flow|candidates) scan_words='e_window_close|e_window_discard|e_recover_into_clipboard|WpeSaveAsTranscript|e_edit_drop_window|e_edit_refuse_file' ;;
    walks) scan_words='->[[:space:]]*f[[:space:]]*[[]' ;;
    declarations) scan_words='FENSTER|FNST' ;;
    *) scan_words= ;;
  esac
  for scan_file in "$scan_dir"/*.c "$scan_dir"/*.h; do
    [ -f "$scan_file" ] || continue
    if [ -n "$scan_words" ] && ! grep -Eq -e "$scan_words" "$scan_file"; then continue; fi
    awk -v mode="$scan_mode" -f "$HERE/blank-c.awk" \
      -f "$HERE/window-life-flow.awk" "$scan_file"
  done
}

flow_findings() {
  scan_tree flow "$1" | sort -u
}

# Print each call after blanking comments and literals.  The optional third
# argument includes headers; the fourth matches the bare token, not just a call.
scan_calls() {
  call_name=$1
  call_dir=$2
  call_headers=${3:-0}
  call_token=${4:-0}
  for call_file in "$call_dir"/*.c "$call_dir"/*.h; do
    [ -f "$call_file" ] || continue
    case $call_file:$call_headers in *.h:0) continue ;; esac
    strip_cached 0 "$call_file" | awk -v wanted="$call_name" -v token="$call_token" -v file="${call_file##*/}" '
      {
        line = $0
        if (token) pattern = "(^|[^A-Za-z0-9_])" wanted "([^A-Za-z0-9_]|$)"
        else pattern = "(^|[^A-Za-z0-9_])" wanted "[ \\t]*[(]"
        while (match(line, pattern)) {
          print file ":" FNR
          line = substr(line, RSTART + RLENGTH)
        }
      }
    '
  done
}

# Attribute reap calls to their enclosing C function, not just their file.
scan_reaps() {
  reap_dir=$1
  for reap_file in "$reap_dir"/*.c; do
    [ -f "$reap_file" ] || continue
    case ${reap_file##*/} in we_winkind.c) continue ;; esac
    strip_cached 0 "$reap_file" | awk -v file="${reap_file##*/}" '
      FNR == 1 { fn = "" }
      {
        line = $0
        if (line ~ /^[A-Za-z_]/ && line ~ /[(]/ && line !~ /;[ \t]*$/) {
          head = line
          sub(/[(].*/, "", head)
          n = split(head, words, /[^A-Za-z0-9_]+/)
          while (n > 0 && words[n] == "") n--
          if (n > 0) fn = words[n]
        }
        if (line ~ /(^|[^A-Za-z0-9_])e_window_reap[ \t]*[(]/)
          print file ":" fn
      }
    '
  done | sort
}

holder_route() {
  case "$1" in
    we_ai_ui.c:ai_async_op.f|we_ai_ui.c:ai_spin.f)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_op_drop_for_window\n' ;;
    we_ai_ui.c:ai_chat_session.ref)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_chat_drop_for_window\n' ;;
    we_ai_ui.c:g_ai_chat_pane)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_chat_input_drop_for_window\n' ;;
    we_ai_ui.c:g_ai_queue.f)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_queue_drop_for_window\n' ;;
    we_ai_ui.c:g_host_win)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_host_drop_for_window\n' ;;
    we_ai_ui.c:ai_hook_run.locked|we_ai_ui.c:ai_hook_run.pane)
      printf 'we_ai_ui.c wpe_ai_window_closing ai_hook_drop_for_window\n' ;;
    we_ai_ui.c:g_ai_compose_win|we_ai_ui.c:g_ai_paste_owed|we_ai_ui.c:g_ai_flash_ask.f|we_ai_ui.c:g_ai_flash_clear_ask.f)
      printf 'we_wind.c e_end_notices wpe_ai_window_closing\n' ;;
    we_debug.c:E_D_A68G_SPILL.f|we_debug.c:g_lsp_fenster|we_debug.c:g_lsp_pending_ws)
      printf 'we_wind.c e_end_notices e_lsp_window_closing\n' ;;
    we_pmsg.c:g_held.window)
      printf 'we_wind.c e_end_notices wpe_pmsg_window_closing\n' ;;
    we_prog.c:g_msg_press.f)
      printf 'we_wind.c e_end_notices e_msg_window_closing\n' ;;
    *) return 1 ;;
  esac
}

holder_class() {
  case "$1" in
    edit.h:BUFFER.f|edit.h:FLWND.f)
      printf 'payload belongs to its owner\n' ;;
    edit.h:ECNT.f)
      printf 'the owner window stack itself\n' ;;
    edit.h:W_OPTSTR.f|we_ai_ui.c:ai_model_picker.f|we_ai_ui.c:ai_pick_box.f|we_ai_ui.c:ai_ask_box.f|we_ai_wait.h:WpeAiWaitScope.window|we_cmdpal.c:KeyCodes.f|we_cmdpal.c:Palette.f|we_debug.c:e_lsp_tip.f|we_wind.c:E_OPT_SEC_BOX.f|we_wind.c:EMessageSay.f|we_opt.c:E_COLOR_BOX.f|we_opt.c:E_X_COLOR_PICKER.f|we_unix.c:E_T_COLOR_PICKER.f)
      printf 'synchronous dialog lifetime\n' ;;
    we_menue.c:WpeMainmenuBox.f|we_menue.c:WpeSubmenuBox.f)
      printf 'synchronous menu lifetime\n' ;;
    we_write.c:WriteSource.f|we_write.c:WriteEndWatch.f|we_ai_ui.c:g_ai_write_window)
      printf 'one synchronous write operation\n' ;;
    we_edit.c:e_text_untold)
      printf 'asked of the open windows before use\n' ;;
    we_mouse.c:EScrollDrag.f|we_mouse.c:EWinDrag.f|we_mouse.c:ESelectFollow.f|we_prog.c:ERunView.mf)
      printf 'synchronous loop lifetime\n' ;;
    *) return 1 ;;
  esac
}

check_f1() {
  old_refs=$(scan_calls e_close_window "$SRCDIR" 1 1)
  if [ -n "$old_refs" ]; then
    problem F1 "the removed close wrapper is still named at: $old_refs"
  fi
}

check_f2() {
  drop_calls=$(scan_calls e_window_drop "$SRCDIR")
  buffer_drops=0
  for drop_call in $drop_calls; do
    case $drop_call in
      we_winkind.c:*) ;;
      we_buffer.c:*) buffer_drops=$((buffer_drops + 1)) ;;
      *) problem F2 "window drop outside its owner at $drop_call" ;;
    esac
  done
  if [ "$buffer_drops" -ne 1 ]; then
    problem F2 "we_buffer.c must contain exactly one shadow-window drop; found $buffer_drops"
  fi
  found_reaps=$(scan_reaps "$SRCDIR")
  if [ "$found_reaps" != "$EXPECTED_REAPS" ]; then
    problem F2 "reap callers differ from we_fl_fkt.c:e_quit and we_main.c:main: $found_reaps"
  fi
}

check_f3() {
  flow=$(flow_findings "$SRCDIR")
  if [ -n "$flow" ]; then
    problem F3 "successor analysis found: $flow"
  fi
  candidates=$(scan_tree candidates "$SRCDIR" | sort -u)
  for candidate in $candidates; do
    case "
$ALWAYS_CLOSERS
$MAY_CLOSERS
" in
      *"
$candidate
"*|*"
$candidate --"*) ;;
      *) problem F3 "unclassified window-closing candidate $candidate" ;;
    esac
  done
}

check_f4() {
  declarations=$(scan_tree declarations "$SRCDIR" | sort -u)
  for declaration in $declarations; do
    case "
$EXPECTED_DECLARATIONS
" in
      *"
$declaration
"*) ;;
      *) problem F4 "new persistent window declaration $declaration" ;;
    esac
  done
  for declaration in $declarations; do
    if route=$(holder_route "$declaration"); then
      set -- $route
      route_file=$1
      route_caller=$2
      route_callee=$3
      calls=$(awk -v mode=calls -v callee="$route_callee" \
        -f "$HERE/blank-c.awk" -f "$HERE/window-life-flow.awk" \
        "$SRCDIR/$route_file")
      if [ "$calls" != "$route_file:$route_caller" ]; then
        problem F4 "$declaration needs $route_caller -> $route_callee; found: $calls"
      fi
    elif ! holder_class "$declaration" > /dev/null; then
      problem F4 "$declaration has neither a notice route nor a lifetime class"
    fi
  done
}

check_f5() {
  walks=$(scan_tree walks "$SRCDIR" | sort -u)
  for walk in $walks; do
    case $walk in
      we_winkind.c:*) continue ;;
    esac
    case "
$ALLOWED_WALKS
" in
      *"
$walk
"*) ;;
      *) problem F5 "new private window-stack walk $walk" ;;
    esac
  done
}

check_f6() {
  poison_count=$(strip_cached 0 "$SRCDIR/we_winkind.c" | awk '
    {
      line = $0
      if (line ~ /^[ \t]*#[ \t]*ifdef[ \t]+WPE_WINDOW_POISON/) guarded = 1
      if (line ~ /ASAN_POISON_MEMORY_REGION[ \t]*\([ \t]*f[ \t]*,[ \t]*sizeof[ \t]*\([ \t]*\*f[ \t]*\)/ && guarded)
        count++
      if (line ~ /^[ \t]*#[ \t]*(else|endif)/) guarded = 0
    }
    END { print count + 0 }
  ')
  if [ "$poison_count" -ne 1 ]; then
    problem F6 "expected one guarded ended-window poison call; found $poison_count"
  fi
}

print_inventory() {
  printf '%s\n' 'F3 direct owner closers:' \
    'we_winkind.c:e_window_close
we_winkind.c:e_window_close_top
we_winkind.c:e_window_discard' \
    'F3 always-close candidates:' "$ALWAYS_CLOSERS" \
    'F3 may-close candidates:' "$MAY_CLOSERS" \
    'F4 persistent declarations:' "$EXPECTED_DECLARATIONS" \
    'F5 legacy non-liveness walks:' "$ALLOWED_WALKS"
}

run_checks() {
  scanned=0
  for source_file in "$SRCDIR"/*.c; do
    [ -f "$source_file" ] || continue
    scanned=$((scanned + 1))
  done
  if [ "$scanned" -eq 0 ]; then
    problem F1 "no product C sources were read under $SRCDIR"
    return
  fi
  [ "$LIST" -eq 0 ] || print_inventory
  check_f1
  check_f2
  check_f3
  check_f4
  check_f5
  check_f6
  if [ "$problems" -eq 0 ]; then
    printf 'check-window-life: every rule holds (%s C files; %s declarations; %s legacy walks)\n' \
      "$scanned" "$(count_lines "$EXPECTED_DECLARATIONS")" "$(count_lines "$ALLOWED_WALKS")"
  else
    printf 'check-window-life: %s problem(s)\n' "$problems" >&2
  fi
}

selftest_failed=0

selftest_report() {
  if [ "$2" -eq 0 ]; then
    printf 'ok: %s\n' "$1"
  else
    printf 'FAIL: %s\n' "$1" >&2
    selftest_failed=1
  fi
}

show_case_log() {
  while IFS= read -r log_line; do
    printf '  | %s\n' "$log_line" >&2
  done < "$WORK/case.log"
}

reset_case_files() {
  for reset_file in we_unix.c we_main.c we_buffer.c we_wind.c we_winkind.c; do
    cp "$ORIGINAL_SRCDIR/$reset_file" "$FIXTURE/$reset_file"
  done
}

expect_current_failure() {
  case_name=$1
  case_rule=$2
  if sh "$HERE/check-window-life.sh" --srcdir "$FIXTURE" > "$WORK/case.log" 2>&1; then
    selftest_report "$case_name did not fail" 1
  elif ! grep -q "check-window-life: FAIL: $case_rule:" "$WORK/case.log"; then
    selftest_report "$case_name did not trip $case_rule" 1
    show_case_log
  else
    selftest_report "$case_name trips $case_rule" 0
  fi
  reset_case_files
}

restore_case_file() {
  cp "$ORIGINAL_SRCDIR/$1" "$FIXTURE/$1"
}

mutate_and_expect() {
  case_name=$1
  case_rule=$2
  case_file=$3
  case_program=$4
  restore_case_file "$case_file"
  awk "$case_program" "$ORIGINAL_SRCDIR/$case_file" > "$FIXTURE/$case_file"
  expect_current_failure "$case_name" "$case_rule"
}

flow_case() {
  case_name=$1
  expected_count=$2
  case_text=$3
  printf '%s\n' "$case_text" > "$FIXTURE/we_unix.c"
  case_flow=$(flow_findings "$FIXTURE")
  actual_count=$(count_lines "$case_flow")
  if [ "$actual_count" -ne "$expected_count" ]; then
    selftest_report "$case_name found $actual_count findings, expected $expected_count: $case_flow" 1
    reset_case_files
    return
  fi
  if [ "$expected_count" -eq 0 ]; then
    if sh "$HERE/check-window-life.sh" --srcdir "$FIXTURE" > "$WORK/case.log" 2>&1; then
      selftest_report "$case_name has zero findings and passes" 0
    else
      selftest_report "$case_name has zero findings but the tree failed" 1
      show_case_log
    fi
    reset_case_files
  else
    expect_current_failure "$case_name" F3
  fi
}

selftest() {
  ORIGINAL_SRCDIR=$SRCDIR
  FIXTURE=$WORK/tree
  mkdir "$FIXTURE"
  for fixture_source in "$ORIGINAL_SRCDIR"/*.c "$ORIGINAL_SRCDIR"/*.h; do
    [ -f "$fixture_source" ] || continue
    cp "$fixture_source" "$FIXTURE/${fixture_source##*/}"
  done

  if sh "$HERE/check-window-life.sh" --srcdir "$FIXTURE" > "$WORK/case.log" 2>&1; then
    selftest_report 'unmodified control passes every rule' 0
  else
    printf 'check-window-life: selftest: the unmodified control already fails\n' >&2
    show_case_log
    return 1
  fi

  mutate_and_expect 'old close-wrapper reference' F1 we_unix.c \
    '{ print } END { print "void old_wrapper(FENSTER *f) { e_close_window(f); }" }'
  mutate_and_expect 'window drop outside the owner' F2 we_main.c \
    '{ print } /e_window_reap[ \t]*[(]/ { print "  e_window_drop(f);" }'
  mutate_and_expect 'third reap call' F2 we_main.c \
    '{ print } /e_window_reap[ \t]*[(]/ { print "  e_window_reap(cn);" }'
  mutate_and_expect 'new persistent window pointer' F4 we_buffer.c \
    '{ print } END { print "static FENSTER *g_lifetime_canary;" }'
  mutate_and_expect 'message holder notice removed' F4 we_wind.c \
    '$0 !~ /e_msg_window_closing[ \t]*[(]/ { print }'
  mutate_and_expect 'new private stack walk' F5 we_unix.c \
    '{ print } END { print "static void walk_canary(ECNT *cn, FENSTER *w) { if (cn->f[1] == w) return; }" }'
  mutate_and_expect 'ended-window poison removed' F6 we_winkind.c \
    '$0 !~ /ASAN_POISON_MEMORY_REGION/ { print }'

  flow_case 'close then return does not enter a later case arm' 0 \
    'void e_recover_into_clipboard(FENSTER *f) { switch (c) { case 1: e_window_close(f); return; case 2: use(f); break; } }'
  flow_case 'close in one if arm does not enter the else arm' 0 \
    'void e_recover_into_clipboard(FENSTER *f) { if (c) e_window_close(f); else use(f); }'
  flow_case 'old recover use after close' 1 \
    'void e_recover_into_clipboard(FENSTER *f) { e_window_close(f); f->x = 1; }'
  flow_case 'old manual-loop back edge' 1 \
    'void e_recover_into_clipboard(FENSTER *f) { while (again) { use(f); e_window_close(f); } }'
  flow_case 'close then break continues after the switch' 1 \
    'void e_recover_into_clipboard(FENSTER *f) { switch (c) { case 1: e_window_close(f); break; } use(f); }'
  flow_case 'by-position closer argument is refused' 1 \
    'void e_recover_into_clipboard(FENSTER *f) { e_window_close(f->ed->f[f->ed->mxedt]); }'

  printf '%s\n' 'static void unknown_closer(FENSTER *f) { e_window_close(f); }' \
    > "$FIXTURE/we_unix.c"
  expect_current_failure 'unclassified closer candidate' F3

  if [ "$selftest_failed" -eq 0 ]; then
    printf 'check-window-life: selftest ok\n'
    return 0
  fi
  printf 'check-window-life: selftest FAILED\n' >&2
  return 1
}

if [ "$SELFTEST" -eq 1 ]; then
  selftest
  exit $?
fi

run_checks
[ "$problems" -eq 0 ]
