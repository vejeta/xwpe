/* we_winkind.h -- the one owner of "which kind of window is this, and what
   does it hold".

   A window carries one of four different things behind one field: the text
   of a file, the File Manager's directory lists, a list window's rows (the
   project, the window list, the search results) or a dropdown's.  Nothing
   but convention used to stop a command from reading one as another, and a
   key could reach text code with a window that held none.

   What the user gets from this owner:

   * a command that works on text, asked of a window that has none, says one
     sentence on the status row and changes nothing;
   * a key pressed after a build ended is handled by the window the user is
     looking at, not by the one the key loop fetched before it waited;
   * a window the editor opens itself (Messages, Watches, Stack, Help, the
     clipboard, the assistant's pane) is known by the intent that opened it,
     never by the title it happens to carry, so a file the user names
     "Messages" stays the user's file: it opens as a file, a build never
     writes into it, and the pane the editor opens for itself is a window of
     its own beside it.

   The payload lives in a block this file's module owns: the three pointers
   are separate typed members of a struct no other file may name, so the
   compiler refuses an alias, a macro, a pasted name or a cast that would
   read one kind's payload as another's.

   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#ifndef WE_WINKIND_H
#define WE_WINKIND_H

#include <stddef.h>
#include "we_sanitize.h"

/* A sanitizer build poisons a window from its end to its reap, so a touch of
   an ended window is a report with a stack and not a stale read.  The test
   of the poison asks this macro, so it runs under either compiler. */
#ifdef WPE_BUILT_WITH_ASAN
#define WPE_WINDOW_POISON 1
#endif

struct FNST;
struct CNT;
struct BFF;
struct SCHRM;
struct FLBFF;
struct fl_wnd;

/* What a window holds.  The tag of the held block: it is written by the
   e_window_hold_* functions and by nothing else, so what a window holds and
   which pointer is valid cannot disagree. */
typedef enum {
 WPE_HOLDS_NOTHING = 0,   /* a window built and not yet given its contents */
 WPE_HOLDS_TEXT,          /* the text of a file, or of a pane the editor writes */
 WPE_HOLDS_FILES,         /* the File Manager's directory lists */
 WPE_HOLDS_LIST,          /* a list window's rows */
 WPE_HOLDS_DROPDOWN       /* a dropdown's rows: local to its box, never stacked */
} WpeHolds;

/* Which list a list window shows.  The values are the ones the editor has
   always used: three of them index the project's remembered lists, so they
   are named here and asked through e_project_list_slot instead of by
   arithmetic at each reader.  The spelling keeps clear of the list window's
   key actions, which are WPE_LIST_* of we_listsel.h. */
typedef enum {
 WPE_LISTKIND_NONE = 0,             /* not a list window */
 WPE_LISTKIND_FUNCTIONS = 1,        /* the manual page's function index */
 WPE_LISTKIND_GREP = 2,             /* the hits of a recursive search */
 WPE_LISTKIND_FOUND = 3,            /* the hits of a search in the open files */
 WPE_LISTKIND_PROJECT_FILES = 4,    /* the project's files */
 WPE_LISTKIND_PROJECT_VARIABLES = 5,
 WPE_LISTKIND_PROJECT_INSTALL = 6,
 WPE_LISTKIND_WINDOWS = 7           /* the list of the open windows */
} WpeListKind;

/* The first and last of the three project lists, whose remembered rows are
   kept in a table of their own. */
#define WPE_LISTKIND_PROJECT_FIRST WPE_LISTKIND_PROJECT_FILES
#define WPE_LISTKIND_PROJECT_LAST  WPE_LISTKIND_PROJECT_INSTALL

/* Which window the editor opened itself.  A file the user opened is
   WPE_PANE_FILE whatever its name, so a file called "Messages" is the
   user's file and a build never parses its errors into it. */
typedef enum {
 WPE_PANE_FILE = 0,     /* a file the user opened, or a new unnamed one */
 WPE_PANE_MESSAGES,     /* the build's output and its list of errors */
 WPE_PANE_WATCHES,      /* the debugger's watched expressions */
 WPE_PANE_STACK,        /* the debugger's call stack */
 WPE_PANE_HELP,         /* the help viewer */
 WPE_PANE_CLIPBOARD,    /* the paste buffer shown as a window */
 WPE_PANE_ASSISTANT,    /* the assistant's pane */
 WPE_PANE_REPORT,       /* a window the editor writes itself and names, such
                           as the language server's Doctor report */
 WPE_PANE_COMPOSER,     /* the assistant's multi-line prompt: a text window
                           the user writes in, never found, one per request */
 WPE_PANE_MANPAGE       /* a manual page shown in a window, named by the word
                           asked for */
} WpePane;

/* The title of the assistant's pane, as the user sees it in the frame. */
#define WPE_PANE_ASSISTANT_TITLE "AI"

/* What a window is asked for.  Every window the editor opens is one of
   these, and one function (e_window_open) finds or makes it: the kind says
   which window is meant, so a name the user typed is never mistaken for a
   pane's and a pane is never made from a user's file.  @pane is
   WPE_PANE_FILE for a file of the user's, whatever it is called. */
typedef struct {
 WpePane pane;
 const char *name;    /* FILE: the path the user gave ("" is a new unnamed
                         file, always made).  REPORT, COMPOSER and MANPAGE:
                         the label, kept as given and never split at a '/'.
                         Any other pane: NULL. */
 const char *dir;     /* FILE, for e_window_find: the folder the path
                         resolves to, with @name then the file's own name.
                         e_window_open fills both from the path it is
                         given; NULL for every other kind. */
 const char *source;  /* a view that shows the text of a file the editor
                         chose: the manual page's formatted text, or the
                         file the user named with -pm for the build's
                         messages.  NULL otherwise; never a name the user
                         typed into an Open box. */
} WpeWindowAsk;

/* What a window holds.  Each answers for one kind and NULL (or
   WPE_LISTKIND_NONE, WPE_PANE_FILE) for every other, so a caller cannot take a
   list's rows for a file's text even with a wrong tag: there is no union to
   reinterpret. */
int e_window_is_text(const struct FNST *f);
struct BFF *e_window_text(const struct FNST *f);
struct SCHRM *e_window_screen(const struct FNST *f);
struct FLBFF *e_window_files(const struct FNST *f);
struct fl_wnd *e_window_list(const struct FNST *f);
WpeListKind e_window_list_kind(const struct FNST *f);
WpePane e_window_pane(const struct FNST *f);
int e_window_is_dock_pane(const struct FNST *f);
WpeHolds e_window_holds(const struct FNST *f);

/* Giving a window what it holds: once per window, at its construction.  A
   hold that cannot allocate its block says so the way the constructors
   already do and leaves the window holding nothing. */
void e_window_held_forget(struct FNST *f);
int e_window_hold_text(struct FNST *f, struct BFF *b, struct SCHRM *s);
int e_window_hold_files(struct FNST *f, struct FLBFF *fb);
int e_window_hold_list(struct FNST *f, struct fl_wnd *fw, WpeListKind kind);
int e_window_hold_dropdown(struct FNST *f, struct fl_wnd *fw);
void e_window_set_pane(struct FNST *f, WpePane pane);

/* A window whose text is replaced (the help and info viewers take the pane's
   own buffer over the one just allocated): the old text is released, then
   the new one is held. */
int e_window_replace_text(struct FNST *f, struct BFF *b);

/* Taking the payload back at close: the pointer is returned for the caller
   to free and the window is left holding nothing, so a stale reader gets
   NULL and not a freed block. */
struct BFF *e_window_release_text(struct FNST *f, struct SCHRM **s);
struct FLBFF *e_window_release_files(struct FNST *f);
struct fl_wnd *e_window_release_list(struct FNST *f);

/* Freeing the block itself, once the payload has been released: the last
   call before the window's own structure is freed, so a window that is
   closed leaves nothing behind.  Safe for a window that holds nothing. */
void e_window_drop(struct FNST *f);

/* Windows chosen by kind, never by title. */
struct FNST *e_window_top(const struct CNT *cn);
struct FNST *e_window_text_under(const struct CNT *cn);
struct FNST *e_window_top_except_pane(const struct CNT *cn, WpePane pane);
struct FNST *e_window_pane_find(const struct CNT *cn, WpePane pane);
int e_window_slot(const struct CNT *cn, const struct FNST *w);
void e_window_raise(struct CNT *cn, struct FNST *w);

/* The one finder: the window an ask names, or NULL when none is open.  It
   asks only (nothing is raised) and is pure, so a unit test links it alone.
   A FILE ask is answered by a file window with that name in that folder; a
   pane is answered by its tag, a labelled view by its tag and label, a
   composer never. */
struct FNST *e_window_find(const struct CNT *cn, const WpeWindowAsk *ask);

/* The title a labelled view carries: the label as given, cut once to the
   room a file name has.  Returned for the caller to free, NULL when out of
   memory.  The finder compares against the same cut. */
char *e_window_label_title(const char *label);

/* The file-name questions about a window.  Each answers 0 for a window that
   is not a file of the user's, so a pane never answers for a file. */
int e_window_is_file(const struct FNST *f, const char *dir, const char *name);
int e_window_is_path(const struct FNST *f, const char *path, int whole_path);
int e_window_title_is(const struct FNST *f, const char *name);
int e_window_title_ends_with(const struct FNST *f, const char *suffix);
/* The windows other than @f that hold a file called @name, one per call:
   start @at at 0; NULL when there is no other. */
struct FNST *e_window_next_twin(const struct CNT *cn, const struct FNST *f,
                                const char *name, int *at);

/* The window's title as text, for painting, printing and joining into a path:
   "" for a window with none, never NULL.  A question about whether it names
   a file is asked above, never of this text.  e_window_file_name is the text
   of a file the user opened, NULL for every other window, so a command that
   works on files is never answered by a pane's title. */
const char *e_window_title_text(const struct FNST *f);
char *e_window_title_detach(struct FNST *f);
const char *e_window_file_name(const struct FNST *f);

/* The slot of the remembered list a project list kind reads and writes.
   Return: 0 to 2 for the three project lists, -1 for any other kind. */
int e_project_list_slot(WpeListKind kind);

/* A user command that works on text, asked of the window on top.  When that
   window holds no text the command says "<action> needs a text window" on
   the status row, once for this key, and does nothing at all: no box, no
   beep, no change to a file the user is not looking at.
   Return: the window on top, or NULL when the command was refused. */
struct FNST *e_action_text_window(struct FNST *f, const char *action);

/* The refusal's voice, given once at start by the editor, the same way the
   screen's owner is told how to see the desk.  This owner knows which window
   holds no text; the closed-window owner knows how a refusal is worded and
   kept to one line per key.  A test gives its own voice and records what it
   was asked to say, so neither owner has to link the other. */
void e_window_refusal_voice_set(void (*say)(struct FNST *f, const char *action));

/* The window stack and its count.  Every change of what is on top -- a
   window pushed, popped or raised, and a reorder that leaves the number of
   windows alone -- is told to this owner, which counts.  A key loop that
   waited for a key compares the count it saw before the wait: a count, not
   a pointer, because a list window closed and another one opened can get
   the same address from the allocator. */
void e_window_stack_changed(void);
unsigned long e_window_top_count(void);

/* The end of a window.  One owner ends it, so that nothing holds a window
   that is gone without being told, and nothing reads one by accident.
   e_window_close ends the window it is given, never another one, and says
   whether it is gone.  A window that ended is parked, addressable but
   marked and (under a sanitizer) poisoned, until e_window_reap frees it at
   a place where no action that could still hold it is on the C stack. */
typedef enum {
 WPE_CLOSE_GONE,   /* the window is ended: do not touch it again */
 WPE_CLOSE_KEPT    /* it stays open: the user kept it at the save question, a
                      save could not be written, or it is the clipboard
                      and not shown on the desk */
} WpeCloseAnswer;

/* What the owner cannot do alone, given once at start by the editor, the way
   the refusal's voice is: a unit test links the owner with stand-ins.  Each
   is given the window that is ending, still whole, except unshow and
   repaint_top, which run once the window is off the stack. */
typedef struct {
 /* Bring the window at stack position @num to the top. */
 void (*raise)(struct FNST *f, int num);
 /* The questions before the end: save the text? could the project be
    written?  Return nonzero when the user kept the window. */
 int (*confirm)(struct FNST *f);
 /* Would ending this window end work somebody does from it (the assistant's
    task)?  Only reads.  And the question that is asked before the user's own
    close does: return nonzero when the user kept the window. */
 int (*holds_work)(struct FNST *f);
 int (*confirm_work)(struct FNST *f);
 /* Free what the kind's payload, names and copies hold.  Return nonzero when
    the window that is on top afterwards must paint its frame again. */
 int (*release)(struct FNST *f);
 /* Give back the picture the window covered. */
 void (*unshow)(struct FNST *f);
 /* Paint the frame of the window that is on top now, and refresh. */
 void (*repaint_top)(struct FNST *top);
} WpeWindowEnd;

void e_window_end_hooks_set(const WpeWindowEnd *hooks);

/* The notices of an ending window: who keeps a pointer to it lets go (the
   assistant's tasks, the language server's news).  Told for every kind, once
   the end is certain and before anything is released. */
void e_window_notice_hook_set(void (*tell)(struct FNST *f));

/**
 * e_window_close - End a window, and say whether it is gone.
 * The window passed is the one that ends, whatever is on top.  NULL and a
 * window that already ended answer GONE and do nothing (judged by comparing
 * pointers: the window is not read).  The clipboard's window is never
 * released.  Shown on the desk (Alt-Y) it is a view: closing it takes the view
 * off the stack, answers GONE, and the pointer stays good because the
 * clipboard itself lives on.  Hidden, there is no view to end and it answers
 * KEPT.  Return: WPE_CLOSE_GONE or WPE_CLOSE_KEPT.
 */
WpeCloseAnswer e_window_close(struct FNST *f);

/* The same end without the save question: for the quit, after its one
   question said GO.  Nothing else calls it. */
WpeCloseAnswer e_window_close_answered(struct FNST *f);

/* The user closes this window: as e_window_close, and when work is done from
   it (the assistant's task) he is asked first whether that is to end. */
WpeCloseAnswer e_window_close_by_user(struct FNST *f);

/* The editor puts a window away that it opened for itself (an empty Messages,
   the one of the build before).  A window somebody works from is not put
   away, and nobody is asked: it answers KEPT. */
WpeCloseAnswer e_window_put_away(struct FNST *f);

/* Close the window the user sees.  The argument supplies the desk; the
   visible top, not that argument, is the window that ends. */
int e_window_close_top(struct FNST *f);

/* Is this window still on the desk?  The clipboard is, always.  The window
   is never read, so it may be a pointer to a window that ended. */
int e_window_is_open(const struct CNT *cn, const struct FNST *f);

/* Free the windows that ended.  Called only where no action that could hold
   one is on the stack: the top of the editor's main loop and just before the
   editor exits. */
void e_window_reap(struct CNT *cn);

/* When memory for the list of ended windows runs out an ended window is
   kept for good, never freed early; this counts them.  The force function
   makes the next parks behave that way, for a test. */
size_t e_window_ended_lost(void);
void e_window_park_failure_force(int on);

/* Free a window that was made and taken back before anyone else saw it. */
void e_window_discard(struct FNST *f);

#endif /* WE_WINKIND_H */
