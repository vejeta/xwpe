/* we_testdump.h -- the editor's state, written for a test each time the
   editor waits for a key.
   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   A test that drives the editor through a terminal sees only the screen,
   and the screen is drawn when the editor gets to it.  With
   $XWPE_TEST_DUMP_FD naming a descriptor open for writing (a pipe the test
   reads), the editor writes there, just before it blocks for a key, what it
   holds: how many keys it has taken, where the keys are read (the text, a
   prefix, the menu bar, a dialog, a message, the File Manager), every text
   window's lines, cursor, marks, modified count and undo depth, and the
   search strings.  The test then knows the editor has finished with the
   keys it sent, without waiting a fixed time, and reads the state without
   saving the file.

   Unset, nothing is installed: the variable is read once at start and the
   key reader is the display's own.

   The format, one record per line, every field on one line:
     S <seq> ctx=<edit|prefix|menu|dialog:<title>|question:<what>|message|filemanager|window|box|wait> top=<n> autosaved=<0|1> says=<n>
       [dropped=<n> pasted=<0|1>]
       (says: the status lines said since the dump before; dropped and
        pasted, only while a question is read: the presses and the pasted
        text it ignored before it was shown)
     W <n> <name> ro=<0|1> mx=<width> y=<n> x=<n> mb=<y>,<x> me=<y>,<x> ks=<y>,<x>
       ins=<n> flg=<n> save=<n> view=<c.y>,<c.x>,<a.y>,<a.x>,<e.y>,<e.x>
       pt=<x>,<y>/<x>,<y>/... brp=<row>,<row>|- ud=<steps> rd=<steps>
       rows=<first row wider than the margin or not ended as a row ends, -1>
       pos=<-1, or the first position that is not a place: 0 cursor, 1 block
            begin, 2 block end, 3 find start, 4 find end, 5 anchor>
     L <n> <H|S> <bytes>          (one per line of window n; H ends with a
                                   line break, S is a soft row)
     R <row> <text>               (one per screen row that holds anything: the
                                   cells the editor drew, a wide character
                                   once with its spacer left out, no blanks
                                   at the end; a frame's line piece is its
                                   code as \xHH)
     M <bar entry> <rows> <text>|<text>|...     (only while a dropdown is open;
                                   the text of a row is its words and keys)
     F <search> <replace> <sw>
     E <seq>
   Bytes outside printable ASCII, and the backslash, are written \xHH; in
   the W name and the F fields a space is written \x20 as well. */

#ifndef WE_TESTDUMP_H
#define WE_TESTDUMP_H

/* Where the key the editor waits for is read, as the dump names it. */
typedef enum
{
 WPE_TEST_CTX_PREFIX,     /* the letter after Ctrl-K or Ctrl-O */
 WPE_TEST_CTX_MENU,       /* the menu bar or one of its dropdowns */
 WPE_TEST_CTX_DIALOG,     /* a dialog box: its title is named */
 WPE_TEST_CTX_MESSAGE,    /* a message or error box */
 WPE_TEST_CTX_QUESTION    /* a question of its own: its name is given (review,
                             approve).  A message box's question stays MESSAGE
                             and carries what it ignored on that record */
} WpeTestCtx;

void wpe_test_dump_from_env(void);
int  wpe_test_dump_on(void);
void wpe_test_dump_idle(void);
void wpe_test_replay_done(void);
/* A key a waiting box kept is given to a reader: counted as a key the test sent. */
void wpe_test_dump_key_given_back(int c);
/* How many slots own the screen now, for the callback-says seam to find the
   moment its fault names. */
int  wpe_test_slots_owned(void);
void wpe_test_ctx_enter(WpeTestCtx kind, const char *title);
void wpe_test_ctx_leave(void);
/* A question is read: its name, the presses it ignored and whether pasted
   text was among them.  A question of its own gets a context of its own; a
   message box's question leaves the box's `message` and carries the counts.
   Each wpe_test_ctx_ask has its wpe_test_ctx_ask_over. */
void wpe_test_ctx_ask(const char *what, int dropped, int pasted);
void wpe_test_ctx_ask_over(void);
/* The dropdown that is open, for the M record: its place in the bar and its
   rows (OPTK of edit.h). */
struct OPTKAST;
void wpe_test_menu_enter(int nm, const struct OPTKAST *rows, int count);
void wpe_test_menu_leave(void);
void wpe_test_dump_note_autosave(void);
/* A line was said on the status row (the S record's says=). */
void wpe_test_status_said(void);

#endif /* WE_TESTDUMP_H */
