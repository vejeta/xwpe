/* we_testseam.h -- the one owner of the seams a test arms through the
 * environment.
 *
 * A test of the running editor asks for a fault (memory refused at a named
 * point) or for a crash through three variables:
 *
 *   XWPE_TEST_SEAMS = "1"                        the guard
 *   XWPE_TEST_FAULT = <fault> { "," <fault> }    the faults, each <name> ":" <N> [ "@" <k> ]
 *   XWPE_TEST_CRASH = <crash>                    the editor kills itself (WpeTestCrash)
 *
 * A step that a test makes fail (a terminal that cannot be made, a file
 * operation that stops half way, a password file that has no home) is one
 * row of the table below, armed with a count of 1.  Several rows may be armed
 * in one run, each named once.
 *
 * What the user gets: a stray XWPE_TEST_FAULT or XWPE_TEST_CRASH left in a
 * shell does nothing to the editor, because both are honoured only when the
 * test harness also sets the guard.  What the test author gets: with the
 * guard, a value that cannot be read (a typo in a fault name, a count that is
 * not a number, a name given twice) stops the editor at its start with one
 * line on stderr and status 2, so a row never runs against an editor that has
 * no fault.
 *
 * Invariants:
 *  I1. Before wpe_test_seams_begin has run, and whenever the guard is off,
 *      every query answers 0: no seam fires in a run that is not a test run.
 *  I2. After a begin that returned 0 with the guard on, each armed fault is
 *      one row of the table with a count in range, named once, or none is
 *      armed.
 *  I3. No other product source reads or names the three variables.
 *  I4. The owner counts nothing and refuses nothing itself.  It answers what
 *      was asked; each seam keeps its own counter and its own effect.
 *
 * The file needs the C library and the formatted-text owner (we_fmt.c) only,
 * so a unit test that links a seam file links the owner and that one file.
 */
#ifndef WE_TESTSEAM_H
#define WE_TESTSEAM_H

#include <stddef.h>

/* Where a seam is built: always, only with the Cairo palette route (which
   is compiled with Cairo and Pango both, and so with X11), or only with the
   native Wayland backend. */
#define WPE_SEAM_ALWAYS 1
#if defined(HAVE_CAIRO) && defined(HAVE_PANGO)
#define WPE_SEAM_CAIRO 1
#else
#define WPE_SEAM_CAIRO 0
#endif
/* ... or only with the native Wayland backend. */
#ifdef HAVE_WAYLAND
#define WPE_SEAM_WAYLAND 1
#else
#define WPE_SEAM_WAYLAND 0
#endif

/* The most a count or an entry may be, and the least. */
#define WPE_TEST_FAULT_COUNT_MAX 1000000
#define WPE_TEST_FAULT_COUNT_MIN 1

/* The status the editor leaves with when a value is refused at start. */
#define WPE_TEST_SEAMS_EXIT 2

/* The one place a fault name is written.  The first ones, up to BEAUTIFY, are the text
   owner's points, in the order of E_BUFFER_FAULT_* (we_buffer.h), which
   we_buffer.c ties to these ids at compile time.
   X(id, name, takes "@k", built, what N counts) */
#define WPE_TEST_FAULTS(X) \
 X(BLOCK_MOVE, "block-move", 1, WPE_SEAM_ALWAYS, "the first block move or delete: allocations refused from the Nth on") \
 X(UNDO_ACTION, "undo", 1, WPE_SEAM_ALWAYS, "the first undo: allocations refused from the Nth on") \
 X(REDO, "redo", 1, WPE_SEAM_ALWAYS, "the first redo: allocations refused from the Nth on") \
 X(BLOCK_COPY, "block-copy", 1, WPE_SEAM_ALWAYS, "the first block copy or paste: allocations refused from the Nth on") \
 X(READ, "read", 1, WPE_SEAM_ALWAYS, "the first read of a file into a window: allocations refused from the Nth on") \
 X(INDENT, "indent", 1, WPE_SEAM_ALWAYS, "the first Tab or Backspace with auto-indent: allocations refused from the Nth on") \
 X(ENTER, "enter", 1, WPE_SEAM_ALWAYS, "the first Enter with auto-indent: allocations refused from the Nth on") \
 X(SHIFT, "shift", 1, WPE_SEAM_ALWAYS, "the first block shift: allocations refused from the Nth on") \
 X(HELP_MARKS, "help-marks", 1, WPE_SEAM_ALWAYS, "the first help-marks command: allocations refused from the Nth on") \
 X(CHANGE_ALL, "change-all", 1, WPE_SEAM_ALWAYS, "the first Search > Replace of all: allocations refused from the Nth on") \
 X(REPLACE, "replace", 1, WPE_SEAM_ALWAYS, "the first edit over a selection: allocations refused from the Nth on") \
 X(COMMENT, "comment", 1, WPE_SEAM_ALWAYS, "the first comment command: allocations refused from the Nth on") \
 X(LINE_BREAKS, "line-breaks", 1, WPE_SEAM_ALWAYS, "the first File > Line Breaks: allocations refused from the Nth on") \
 X(CLIPBOARD, "clipboard", 1, WPE_SEAM_ALWAYS, "the first copy into the clipboard: allocations refused from the Nth on") \
 X(SETTLE, "settle", 1, WPE_SEAM_ALWAYS, "the first key that fills the rows of the lines it changed, at its end: allocations refused from the Nth on") \
 X(BEAUTIFY, "beautify", 1, WPE_SEAM_ALWAYS, "the first Beautify: allocations refused from the Nth on") \
 X(GRID, "grid", 0, WPE_SEAM_ALWAYS, "the Nth grid take that allocates, that one only") \
 X(PALETTE_IMAGE, "palette-image", 0, WPE_SEAM_CAIRO, "the Nth request for picture memory, that one only") \
 X(KEYQ, "keyq", 0, WPE_SEAM_WAYLAND, "the Nth growth of the Wayland key queue, and every one after it") \
 X(WAIT_BOX, "wait-box", 0, WPE_SEAM_ALWAYS, "the assistant's waiting box: every open is refused, as when no window or memory is there") \
 X(PAINT_REFUSE, "paint-refuse", 1, WPE_SEAM_ALWAYS, "the first N keeps of a paint for the key loop are refused, as when the queue is full; @2 refuses only the debugger's stop, @3 only its end") \
 X(DESK_WORK, "desk-work", 0, WPE_SEAM_ALWAYS, "work for the key loop with no key pressed, asked when the test writes to the fifo of XWPE_UI_HOLD=desk-work-quiet=<fifo>: N 1 keeps the notice \"desk work notice\", 2 asks work without a text window, 3 asks work with one and then 2, 4 asks work that ends the window on top, 5 asks work that raises window 1, 6 asks work that opens a dialog with one field and keeps a notice while it is open, 7 asks the assistant's one-line flash on the bar from the callback, 8 asks work that puts a Yes/No box up with e_message and traces test desk question answered <key> (we_edit.c)") \
 X(CALLBACK_SAYS, "callback-says", 1, WPE_SEAM_ALWAYS, "a timer of the loop says one piece from inside its callback, the first time k-1 slots own the screen, starting when the test writes to the fifo of XWPE_UI_HOLD=callback-says-quiet=<fifo> (or at once with no hold): N 1 e_error(text, 0), 2 e_message(0, text), 3 e_message(1, text), 4 e_error(text, 1), 5 the error from a paint replay, 6 e_error(text, 0) with a text that holds control bytes, 7 four numbered errors at once, 8 twelve at once (more than the store keeps), 9 one more numbered error at every round of the loop until the editor ends, 10 four numbered pieces at once, errors and Ok notices alternating, 11 an Ok notice too wide for the screen that ends in its reason, 12 a folder's start that must be asked about, 13 an Ok notice of two lines, 14 a box of the dialog engine; the trace says test callback says kind=N answer=A (we_edit.c)") \
 X(CALLBACK_SAYS_AGAIN, "callback-says-again", 1, WPE_SEAM_ALWAYS, "the same piece as callback-says, starting with the editor, so a second piece can be said while the first one's box is up (a table row may be armed once)") \
 X(VIEW_IN_WALK, "view-in-walk", 0, WPE_SEAM_ALWAYS, "the Nth view made while the layout walk runs, that one only, as when no memory is there") \
 X(START_PLAN_LINE, "start-plan-line", 0, WPE_SEAM_ALWAYS, "the Nth line of a start question's plan is lost, that one only, as when no memory is there (we_wind.c)") \
 X(MESSAGE_NOT_DRAWN, "message-not-drawn", 0, WPE_SEAM_ALWAYS, "the Nth message box is not drawn, that one only, as when no memory is there for its background (we_wind.c)") \
 X(DIALOG_NOT_DRAWN, "dialog-not-drawn", 0, WPE_SEAM_ALWAYS, "the Nth option dialog is not drawn, that one only, as when no memory is there for its background (we_opt.c)") \
 X(CLIP_HANDOVER, "clip-handover", 0, WPE_SEAM_ALWAYS, "the Nth hand-over of a Copy or Cut to other programs is refused, that one only, as when the writer has no memory or no connection (we_block.c)") \
 X(HOST_ANNOUNCE, "host-announce", 0, WPE_SEAM_ALWAYS, "the hosted engine's edit list: allocations refused from the Nth announced edit on, as when no memory is there") \
 X(DIFF, "diff", 0, WPE_SEAM_ALWAYS, "the diff of a change (we_ai_diff.c): its allocations refused from the Nth of the run on, in every diff after it, as when no memory is there") \
 X(GIT_REFUSED, "git-refused", 1, WPE_SEAM_ALWAYS, "a question of the editor's git, N its number in tests/git_questions.py: from its k-th start on no start is made and it ends as a sandbox that would not start does") \
 X(GIT_UNANSWERED, "git-unanswered", 1, WPE_SEAM_ALWAYS, "a question of the editor's git, N its number in tests/git_questions.py: from its k-th start on no start is made and it ends as a git that gave neither answer does") \
 X(GIT_SANDBOX_REFUSED, "git-sandbox-refused", 1, WPE_SEAM_ALWAYS, "as git-refused, and the run remembers the refusal for its side of git as a real refusal makes it remember it") \
 X(DEAF_WAIT, "deaf-wait", 0, WPE_SEAM_ALWAYS, "the key loop's first turn waits in a loop that watches the display but never polls the end request's pipe, as a loop with a bug does: only the end's own deadline can end the editor") \
 X(OPENPTY, "openpty", 0, WPE_SEAM_ALWAYS, "the system has no terminal to give a program: the editor's first N openpty calls are refused (we_child.c)") \
 X(MAKE_KEEPS_FOLDERS, "make-keeps-folders", 0, WPE_SEAM_ALWAYS, "a make run by make does not say which folder it works in unless it is asked, as on macOS (we_prog.c)") \
 X(GDB_LOSES_INTERRUPTS, "gdb-loses-interrupts", 0, WPE_SEAM_ALWAYS, "gdb does not hand a SIGINT on to its program, as on NetBSD, so the program gets it (we_debug.c)") \
 X(GDB_TRAPS_A_CALL, "gdb-traps-a-call", 0, WPE_SEAM_ALWAYS, "a function of the program called where an interrupt cut a step short meets a SIGTRAP, as under FreeBSD's gdb (we_debug.c)") \
 X(GDB_CALL_SLEEPS_ON, "gdb-call-sleeps-on", 0, WPE_SEAM_ALWAYS, "a function of the program called where it was stopped in sigsuspend is not run until a signal comes, as on FreeBSD (we_debug.c)") \
 X(GDB_HOLDS_THE_END,"gdb-holds-the-end", 0, WPE_SEAM_ALWAYS, "gdb holds the program at its exit, as where the system throws away unread text when the program ends (we_debug.c)") \
 X(TERMINAL_OUTLIVES, "terminal-outlives", 0, WPE_SEAM_ALWAYS, "the terminal of a program under Run or jdb is led by a process of the editor's that outlives the program, as where the system throws away unread text when a session's leader ends (we_startplan.c)") \
 X(CONTAIN_WRAPPER, "contain-wrapper", 0,WPE_SEAM_ALWAYS, "the sandbox's wrapper is given an overlay with no source, so bubblewrap stops before the helper (we_contain.c)") \
 X(CONTAIN_NO_SELF_EXE, "contain-no-self-exe", 0, WPE_SEAM_ALWAYS, "the system has no /proc/self/exe, as macOS and OpenBSD (we_contain.c)") \
 X(CONTAIN_NO_LOCK_CALLS, "contain-no-lock-calls", 0, WPE_SEAM_ALWAYS, "the system has none of the calls the helper restricts a command with, as macOS and the BSDs (we_contain.c)") \
 X(CONTAIN_WATCH_NONE,"contain-watch-none", 0, WPE_SEAM_ALWAYS, "the editor cannot make its inotify instance, as when the system's few are used up: an overlay start is refused (we_contain_hold.c)") \
 X(CONTAIN_WATCH_OVERFLOW, "contain-watch-overflow", 0, WPE_SEAM_ALWAYS, "the watch of an overlay start has lost events, as when its queue overflowed: the start is ended (we_contain_hold.c)") \
 X(KEY_BUSY, "key-busy", 1, WPE_SEAM_ALWAYS, "the editor is busy for N ms after the terminal reader took its k-th byte 27 (1 without @k), once, as when a long work holds it between two bytes of a key (we_term.c)") \
 X(FILEOP_CLOSE, "fileop-close", 0, WPE_SEAM_ALWAYS, "a file operation's close of the new file fails (we_fileop.c)") \
 X(FILEOP_RENAME, "fileop-rename", 0, WPE_SEAM_ALWAYS, "a file operation's rename fails (we_fileop.c)") \
 X(FILEOP_REMOVE_SOURCE, "fileop-remove-source", 0, WPE_SEAM_ALWAYS, "a move's removal of the source fails (we_fileop.c)") \
 X(FILEOP_PLANT, "fileop-plant", 0, WPE_SEAM_ALWAYS, "a link is planted at the destination before the rename (we_fileop.c)") \
 X(FILEOP_PLANT_SOURCE, "fileop-plant-source", 0, WPE_SEAM_ALWAYS, "a link is planted at the source before its removal (we_fileop.c)") \
 X(FILEOP_NO_RENAMEAT2, "fileop-no-renameat2", 0, WPE_SEAM_ALWAYS, "the system has no renameat2 (we_fileop.c)") \
 X(FILEOP_NO_LINK, "fileop-no-link", 0, WPE_SEAM_ALWAYS, "the system's file system gives no hard link (we_fileop.c)") \
 X(FILEOP_REFUSE_SPECIAL, "fileop-refuse-special", 0, WPE_SEAM_ALWAYS, "the system refuses to keep the setgid bit (we_fileop.c)") \
 X(FILEOP_OTHER_OWNER, "fileop-other-owner", 0, WPE_SEAM_ALWAYS, "the file looks owned by another user (we_fileop.c)") \
 X(FILEOP_OWNER_UNREADABLE, "fileop-owner-unreadable", 0, WPE_SEAM_ALWAYS, "the file's owner cannot be read (we_fileop.c)") \
 X(NO_PASSWD_HOME, "no-passwd-home", 0, WPE_SEAM_ALWAYS, "the password file's step answers none, so a row with no HOME never reaches the real home (we_places.c)") \
 X(READ_PIPE_ENDS_UNTOLD, "read-pipe-ends-untold", 0, WPE_SEAM_ALWAYS, "every pipe end says it is two-way, as on FreeBSD and OpenBSD (we_read.c)") \
 X(READ_PROBE_PIPE_FAILS, "read-probe-pipe-fails", 0, WPE_SEAM_ALWAYS, "the read owner's probe pipe cannot be made, as when descriptors ran out (we_read.c)") \
 X(SEEN_NO_BIRTH, "seen-no-birth", 0, WPE_SEAM_ALWAYS, "every look drops the birth time, as on a system that has none (we_seen.c)") \
 X(SEEN_BIRTH_BACK_ONLY, "seen-birth-back-only", 0, WPE_SEAM_ALWAYS, "every statx birth counts as back-only, as on FreeBSD (we_seen.c)") \
 X(READ_NO_PIPE_IDENTITY, "read-no-pipe-identity", 0, WPE_SEAM_ALWAYS, "every pipe has no identity, as on NetBSD and OpenBSD (we_seen.c)") \
 X(RESTORE, "restore", 0, WPE_SEAM_ALWAYS, "the restore of the old content after a failed write fails with EIO (we_write.c)") \
 X(SWAP_BAK, "swap-bak", 0, WPE_SEAM_ALWAYS, "another file takes the backup's name before the restore looks at it (we_write.c)") \
 X(WINDOW_FROM_PIPE, "window-from-pipe", 0, WPE_SEAM_ALWAYS, "a file window starts as one read from a pipe (we_write.c)") \
 X(WRITE_OTHER_OWNER, "write-other-owner", 0, WPE_SEAM_ALWAYS, "the replaced file looks owned by another user (we_write.c)") \
 X(OPEN_OTHER_BOOT, "open-other-boot", 0, WPE_SEAM_ALWAYS, "the lines about the run's work and the next start's look take this for another boot (we_ai_ws.c)") \
 X(OPEN_CLOCK_SET, "open-clock-set", 0, WPE_SEAM_ALWAYS, "the clock counts as set back an hour after the first line about the run's work (we_ai_ws.c)") \
 X(REVERT_NOT_HIS, "revert-not-his",0, WPE_SEAM_ALWAYS, "a read-only file or folder a revert meets looks owned by another user (we_ai_ws.c)") \
 X(WRITE_REPLACEMENT_CHECK_NO, "write-replacement-check-no", 0, WPE_SEAM_ALWAYS, "the look that asks whether a replaced file may be asked about says no (we_write.c)") \
 X(EMERGENCY_SAVE_HANGS, "emergency-save-hangs", 0, WPE_SEAM_ALWAYS, "the emergency save blocks before the first byte of its Nth copy, as a save on a dead disk would (we_write.c)") \
 X(EMERGENCY_SAVE_SLOW, "emergency-save-slow", 0, WPE_SEAM_ALWAYS, "N milliseconds pass before each copy of the emergency save, as on a slow disk (we_write.c)") \
 X(SAVE_SLOW, "save-slow", 0, WPE_SEAM_ALWAYS, "N milliseconds pass at every 64 rows of a window's Save, as on a slow disk, and the end of the editor is looked for there (we_write.c)") \
 X(COPY_SLOW, "copy-slow", 0, WPE_SEAM_ALWAYS, "N milliseconds pass at every block of a copy the user may stop, as on a slow disk (we_write.c)") \
 X(REVERT_SLOW, "revert-slow", 0, WPE_SEAM_ALWAYS, "N milliseconds pass before each file a revert takes, as on a slow disk (we_ai_ws.c)") \
 X(COPY_NO_ROOM, "copy-no-room", 0, WPE_SEAM_ALWAYS, "the Nth block of a copy the user may stop finds no space left, as on a full disk (we_write.c)") \
 X(HEAP_ALL_MAX, "heap-all-max", 0, WPE_SEAM_ALWAYS, "N is the most bytes a revert copies into the wastebasket, a smaller bound than the real one (we_fileop.c)") \
 X(WALK_ENTRIES, "walk-entries", 0, WPE_SEAM_ALWAYS, "N is the most names the look for the files that steer git takes, a smaller bound than the real one, as in a project of any size (we_ai_ws.c)") \
 X(KEY_SLOW, "key-slow", 0,WPE_SEAM_ALWAYS, "N milliseconds pass after every key the key loop reads, as when the editor is slow to apply its keys (we_edit.c)") \
 X(FRAME_SLOW, "frame-slow", 0, WPE_SEAM_ALWAYS, "N milliseconds pass between the send of a frame on which a box came or went and the look at what was pressed, as on a slow line to an X server or a terminal (we_click.c)") \
 X(RESCUE_NO_ROOM, "rescue-no-room", 0, WPE_SEAM_ALWAYS, "the emergency copy is refused with no space left, as in a full folder (we_write.c)") \
 X(AI_CHAT_READ_NO_TEXT, "ai-chat-read-no-text", 0, WPE_SEAM_ALWAYS, "the chat's read_file has no text to give, as when memory runs out (we_ai_ui.c)") \
 X(AI_WRITE_BOX_NO_ROWS, "ai-write-box-no-rows", 0, WPE_SEAM_ALWAYS, "the rows of a write box cannot be made, as when memory runs out (we_ai_ui.c)") \
 X(AI_REPLY_LOST, "ai-reply-lost-bytes", 0, WPE_SEAM_ALWAYS, "the first bytes a reply brings are lost, as when memory runs out for them (we_ai_ui.c)") \
 X(AI_DIFF_ROW_LOST, "ai-diff-row-lost", 0, WPE_SEAM_ALWAYS, "the first row of a write box's diff is lost (we_ai_ui.c)") \
 X(AI_DIFF_NO_SEGMENTS, "ai-diff-no-segments", 0, WPE_SEAM_ALWAYS, "the diff of a write box comes back empty although the texts differ (we_ai_ui.c)") \
 X(AI_ANSWER_QUIET, "ai-answer-quiet", 0, WPE_SEAM_ALWAYS, "a question of the assistant takes a plain key after N-1 ticks of silence instead of ten, so a row that is not about the second answers at once (we_ai_ui.c)") \
 X(AI_WRITE_BOX_NOT_DRAWN, "ai-write-box-not-drawn", 0, WPE_SEAM_ALWAYS, "a write box cannot be drawn, as when its window cannot be made (we_ai_ui.c)") \
 X(AI_SWAP_AFTER_LOOK, "ai-swap-after-look", 0, WPE_SEAM_ALWAYS, "a link replaces the folder between the look and the judge (we_ai_ui.c)") \
 X(BSP_WRITE_AFTER_LAUNCHER_ENDS, "bsp-write-after-launcher-ends", 0, WPE_SEAM_ALWAYS, "the first message to the build server's launcher is written only after the launcher has ended, as when it is gone before the editor writes (we_bsp.c)") \
 X(REVERT_SWAP_AFTER_CHECK, "revert-swap-after-check", 0, WPE_SEAM_ALWAYS, "a link replaces the folder of a reverted file after the revert judged the way to it and before it writes or removes there (we_ai_ws.c)") \
 X(AI_READ_SWAP_AFTER_GATE, "ai-read-swap-after-gate", 0, WPE_SEAM_ALWAYS, "a link replaces the file after a read was judged and before it is made (we_ai_ui.c)") \
 X(AI_PLACE_SWAP_BEFORE_OPEN, "ai-place-swap-before-open", 0, WPE_SEAM_ALWAYS, "a link replaces the file or its folder after every check of a read or a write and just before the place is opened (we_ai_ui.c)") \
 X(AI_WALK_SWAP_BEFORE_ENTER, "ai-walk-swap-before-enter", 0, WPE_SEAM_ALWAYS, "a link replaces a folder between the walk reading its entries and entering them (we_ai_ws.c)") \
 X(AI_CHECKPOINT_SWAP_BEFORE_COPY, "ai-checkpoint-swap-before-copy", 0, WPE_SEAM_ALWAYS, "a link replaces the folder of a file after the checkpoint resolved it and before it reads its copy (we_ai_ws.c)") \
 X(AI_DOOR_SWAP_BEFORE_LOOK, "ai-door-swap-before-look", 0, WPE_SEAM_ALWAYS, "a link replaces the folder of a file about to be written before the checkpoint's door looks at it (we_ai_ws.c)") \
 X(AI_HOOK_BOX_NO_ROWS, "ai-hook-box-no-rows", 0, WPE_SEAM_ALWAYS, "the rows of the hooks' question cannot be made, as when memory runs out (we_ai_ws.c)") \
 X(AI_HOOK_EACH_NOT_SHOWN, "ai-hook-each-not-shown", 0, WPE_SEAM_ALWAYS, "the second file's box of the file by file question cannot be drawn (we_ai_ws.c)") \
 X(STORE_FLIP, "store-flip", 0, WPE_SEAM_ALWAYS, "one stored byte of a checkpoint's file is flipped before it is checked (we_ai_ws.c)") \
 X(APPLY_WRITE_FAIL, "apply-write-fail", 0, WPE_SEAM_ALWAYS, "N is the one-based item of an apply whose write fails, so the files are put back (we_ai_ws.c)") \
 X(REVERT_WRITE_FAIL, "revert-write-fail", 0, WPE_SEAM_ALWAYS, "the Nth old text a revert puts back is refused with EIO and nothing is written, as a disk that fails would (we_ai_ws.c)") \
 X(STAGE_FILE_MAX, "stage-file-max", 0,WPE_SEAM_ALWAYS, "N is the most bytes one staged file may hold, a smaller bound than the real one (we_ai_ws.c)") \
 X(COMMIT_FAIL_INFO, "commit-fail-info", 0, WPE_SEAM_ALWAYS, "the commit line fails before the index is written, after the files were applied (we_ai_ws.c)") \
 X(COMMIT_FAIL_REF, "commit-fail-ref", 0, WPE_SEAM_ALWAYS, "another git moves the branch before the commit line moves it (we_ai_ws.c)") \
 X(COMMIT_FAIL_REF_INDEX, "commit-fail-ref-index", 0, WPE_SEAM_ALWAYS, "another git moves the branch and puts an entry in the index before the commit line moves it (we_ai_ws.c)") \
 X(COMMIT_WAIT_HELD, "commit-wait-held", 0, WPE_SEAM_ALWAYS, "the commit line reads from a pipe the test made, xwpe-test-held in git's folder, once it holds the index and before it moves the branch (we_ai_ws.c)") \
 X(COMMIT_WAIT_MOVED, "commit-wait-moved", 0, WPE_SEAM_ALWAYS, "the commit line reads from the same pipe once the branch has moved and before the index is put in place (we_ai_ws.c)") \
 X(WAIT_KEY_QUEUED, "wait-key-queued", 0, WPE_SEAM_ALWAYS, "the assistant's wait is handed one queued key without a readable descriptor (we_ai_wait.c)") \
 X(LEASE_NO_BOUND, "lease-no-bound", 0, WPE_SEAM_ALWAYS, "a start that waits for a command the editor let go sets no timer for the wait's bound, so the wait ends only when the command has left (we_contain.c)") \
 X(CHILD_NO_KILL, "child-no-kill", 0, WPE_SEAM_ALWAYS, "the end ladder leaves out its last step, SIGKILL, once: what ignores the polite signal stays alive until the test ends it (we_child.c)") \
 X(PROCID_START_UNKNOWN, "procid-start-unknown", 0, WPE_SEAM_ALWAYS, "the system's process table refuses every read, so no start time and no state is known (we_procid.c)") \
 X(PROCID_NO_PIN, "procid-no-pin", 0, WPE_SEAM_ALWAYS, "a marked process cannot be held by a descriptor, as on a system without the call, so the start alone is compared (we_procid.c)") \
 X(PROCID_BOOT_UNKNOWN, "procid-boot-unknown", 0, WPE_SEAM_ALWAYS, "the boot id cannot be read this time, so the boot word is empty (we_procid.c)") \
 X(PROCID_MACHINE_UNKNOWN, "procid-machine-unknown", 0, WPE_SEAM_ALWAYS, "the machine id cannot be read, so this machine has no id (we_procid.c)") \
 X(FAR_AGAIN, "far-again", 0, WPE_SEAM_ALWAYS, "N milliseconds stand for the age of the newest asking child from which a request of the user's sends one more (we_far.c)") \
 X(BITS_LOOK_CUT, "bits-look-cut", 0, WPE_SEAM_ALWAYS, "the checkpoint's look at the files git tracks ends after the Nth, as when its time is over (we_ai_ws.c)") \
 X(PROCID_MACHINE_ZEROS, "procid-machine-zeros", 0, WPE_SEAM_ALWAYS, "the system's machine id reads as 32 zeros, an id many machines share (we_procid.c)") \
 X(GIT_ASKED_YES, "git-asked-yes", 0, WPE_SEAM_ALWAYS, "every question of a session's git is answered yes without a box (we_gitserve.c)") \
 X(CONTAIN_LAYER_NO_ROOM, "contain-layer-no-room", 0, WPE_SEAM_ALWAYS, "the folder in memory reads as nearly full, so a command keeps nothing of what it downloads (we_contain.c)") \
 X(CONTAIN_LAYER_SMALL_BOUND, "contain-layer-small-bound", 0, WPE_SEAM_ALWAYS, "the downloads a session keeps may take 1 MB only (we_contain.c)") \
 X(CONTAIN_LAYER_NO_COMPARE, "contain-layer-no-compare", 0, WPE_SEAM_ALWAYS, "the hidden places are not compared with what the session's downloads hold, so the start itself fails on a misfit (we_contain.c)") \
 X(TREE_MOVE_REFUSED, "tree-move-refused", 0, WPE_SEAM_ALWAYS, "the system moves no folder up from the depth limit of a removal, so a deeper tree stays (we_treedrop.c)")

/* WPE_TEST_FAULT_<ID>: the fault ids, from 0, in the table's order. */
#define WPE_TEST_FAULT_ENUM_ROW(id, name, entry, built, what) WPE_TEST_FAULT_##id,
typedef enum {
 WPE_TEST_FAULTS(WPE_TEST_FAULT_ENUM_ROW)
 WPE_TEST_FAULT_COUNT
} WpeTestFault;

/* Why a value was refused. */
typedef enum {
 WPE_TEST_PARSE_OK = 0,
 WPE_TEST_PARSE_EMPTY,           /* set to the empty string */
 WPE_TEST_PARSE_NO_COLON,        /* no ':' after the name */
 WPE_TEST_PARSE_UNKNOWN_NAME,    /* no row has this name */
 WPE_TEST_PARSE_NOT_BUILT,       /* a row of the table this build lacks */
 WPE_TEST_PARSE_BAD_COUNT,       /* the count is not a number in range */
 WPE_TEST_PARSE_ENTRY_NOT_TAKEN, /* '@' after a fault that takes none */
 WPE_TEST_PARSE_BAD_ENTRY,       /* the entry is not a number in range */
 WPE_TEST_PARSE_BAD_CRASH,       /* XWPE_TEST_CRASH names no crash */
 WPE_TEST_PARSE_DUPLICATE,       /* a row named twice in one value */
 WPE_TEST_PARSE_TOO_LONG         /* one fault of a value is longer than any can be */
} WpeTestFaultParse;

/* One fault as a test asked for it. */
typedef struct {
 WpeTestFault id;
 int count;   /* N */
 int entry;   /* k, 1 without "@k" */
} WpeTestFaultSpec;

/** Read the three variables once.  Return 0, or WPE_TEST_SEAMS_EXIT after it
    wrote the reason on stderr (@program names the editor in it); the caller
    leaves with that status. */
int  wpe_test_seams_begin(const char *program);

/** The same with the three values given (NULL for unset), for a unit test.
    Reads no environment.  Calling it again starts from a clean answer. */
int  wpe_test_seams_begin_from(const char *program, const char *guard,
                               const char *fault, const char *crash);

/** 1 when this run is a test run (the guard was on at begin). */
int  wpe_test_seams_on(void);

/** The count the test gave for this fault, or 0: guard off, variable unset,
    or only other faults named.  A step word of a test that makes a step fail
    is asked the same way: non-zero when it is armed. */
int  wpe_test_fault_count(WpeTestFault id);

/** A test seam of a slow disk or a slow line: spend the fault's N milliseconds; none when it is not armed. */
void wpe_test_slow(WpeTestFault seam);

/** The entry (@k) the test gave for this fault; 1 without one, 0 when the
    fault is not armed. */
int  wpe_test_fault_entry(WpeTestFault id);

/** The crashes a test can ask for, by the value of XWPE_TEST_CRASH.  "1": a
    SIGSEGV at the terminal's first wait for a key (we_term.c).  The others
    happen at the first '~' typed, on every backend (we_unix.c): "heap", the C
    library ends the editor from inside free(); "stack", a recursion with no
    end; "nested", the crash handler faults while it writes its file; "hang",
    the crash handler never comes back; "thread" and "thread-stack", a second
    thread faults or uses up its stack. */
typedef enum {
 WPE_TEST_CRASH_NONE = 0,
 WPE_TEST_CRASH_RAISE,
 WPE_TEST_CRASH_HEAP,
 WPE_TEST_CRASH_STACK,
 WPE_TEST_CRASH_NESTED,
 WPE_TEST_CRASH_HANG,
 WPE_TEST_CRASH_THREAD,
 WPE_TEST_CRASH_THREAD_STACK
} WpeTestCrash;

/** The crash the test asked for, WPE_TEST_CRASH_NONE without the guard. */
WpeTestCrash wpe_test_crash(void);

/** 1 when the test asked for the crash of "1". */
int  wpe_test_crash_wanted(void);

/** 1 when the harness says that the home of this run counts as a project folder
    (XWPE_TEST_HOME_IS_A_PROJECT=1).  The harness gives a row one folder that is
    both its HOME and its project, which no user has; a row about the home sets
    it to 0.  Without the guard it is 0: the home is a home. */
int  wpe_test_home_is_a_project(void);

/** The name of a fault, as the table writes it ("grid"), or "none" for an id
    out of range.  The buffer's trace lines print it byte for byte. */
const char *wpe_test_fault_name(WpeTestFault id);

/** The pure half of the reader: parse @text, one fault of the value (the
    value is a list of them separated by commas), into @out, or say why not. */
WpeTestFaultParse wpe_test_fault_parse(const char *text, WpeTestFaultSpec *out);

/** The same for XWPE_TEST_CRASH: OK for a crash of WpeTestCrash, else BAD_CRASH. */
WpeTestFaultParse wpe_test_crash_parse(const char *text);

/** Write the stderr line for a refused @variable with value @text into @buf
    (the one place the wording is written).  Return @buf. */
char *wpe_test_seams_reason_line(char *buf, size_t size, const char *program,
                                 const char *variable, const char *text,
                                 WpeTestFaultParse reason);

/** Stop the editor until a test writes into the fifo at @path, or the editor
    is asked to end (@wake_fd readable, or @end_requested true): the one hold
    on a fifo.  0 when it was held and let go, -1 when the fifo cannot be
    opened.  See we_testseam.c. */
int  wpe_test_hold_on_fifo(const char *path, int wake_fd, int (*end_requested)(void));

/** Open a hold's fifo twice, as POSIX defines: for reading, then for writing
    (@keeper), so the editor is a writer and the reading descriptor, the return
    value, never reads as hung up.  -1 when the fifo cannot be opened. */
int  wpe_test_hold_open(const char *path, int *keeper);

/** The test seams of a held start (test runs only), each read from the test's own environment:
    the gate ("WORD:FIFO": the first held start whose command line has the word decides at READY only once
    a test has written to the fifo), the bound of the gated start in milliseconds, and (any value) a start
    that does not hear its helper say READY, so a row reaches the bound with no helper to wedge. */
typedef enum { WPE_TEST_HOLD_GATE, WPE_TEST_HOLD_BOUND_MS, WPE_TEST_HOLD_DEAF } WpeTestHoldSeam;

/** The value of a held start's seam, or NULL when the guard is off or the seam is not named. */
const char *wpe_test_hold_seam(WpeTestHoldSeam which);

/** The lines a trace should carry for this run: the n-th line (from 0), or
    NULL after the last.  With the guard off they name each seam variable
    that was present and ignored; with it on they say the fault and the
    crash.  The caller writes them with the editor's one trace writer. */
const char *wpe_test_seams_note(int n);

#endif /* WE_TESTSEAM_H */
