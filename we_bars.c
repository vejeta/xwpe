/* we_bars.c                                              */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The bottom bars, one list each, filled for the key style in use.  See
   we_bars.h. */

#include "edit.h"
#include "we_fit.h"

#define STYLE_B WPE_STYLE_BIT(WPE_STYLE_BORLAND)
#define STYLE_C WPE_STYLE_BIT(WPE_STYLE_MODERN)
#define STYLE_BOTH WPE_STYLES_BOTH

/** One entry of a bar, in the styles of @styles.  An entry bound to an action
    takes its key and the code a click sends from the key table; a fixed entry
    (a mnemonic such as "Edit", the Alt-Q and Alt-A doors, the Help viewer's
    Backspace and Enter) carries its own highlight and click code.  The words
    and the column may differ by style. */
typedef struct {
 int action;                       /* WpeAction, WPE_ACT_NONE for a fixed entry */
 unsigned styles;                  /* the styles that have this entry */
 const char *text[WPE_STYLE_COUNT];/* the words after the key, or a fixed entry's label */
 int x[WPE_STYLE_COUNT];           /* the column the entry starts at */
 int hi;                           /* fixed entry: index of the highlighted letter */
 int n;                            /* fixed entry: how many letters are highlighted */
 int code;                         /* fixed entry: the key a click sends */
} WpeBarSpec;

/* An action in both styles with the same words and column. */
#define BAR(action, stem, x) \
 { WPE_ACT_##action, STYLE_BOTH, { (stem), (stem) }, { (x), (x) }, 0, 0, 0 }
/* An action in both styles, with the words and column of each. */
#define BAR2(action, stem_b, x_b, stem_c, x_c) \
 { WPE_ACT_##action, STYLE_BOTH, { (stem_b), (stem_c) }, { (x_b), (x_c) }, 0, 0, 0 }
/* An action in the Borland style only. */
#define BAR_B(action, stem, x) \
 { WPE_ACT_##action, STYLE_B, { (stem), (stem) }, { (x), (x) }, 0, 0, 0 }
/* An action in the Modern style only. */
#define BAR_C(action, stem, x) \
 { WPE_ACT_##action, STYLE_C, { (stem), (stem) }, { (x), (x) }, 0, 0, 0 }
/* A fixed entry in both styles with the same label and column. */
#define FIX(text, x, hi, n, code) \
 { WPE_ACT_NONE, STYLE_BOTH, { (text), (text) }, { (x), (x) }, (hi), (n), (code) }
/* A fixed entry in both styles, the column of each. */
#define FIX2(text, x_b, x_c, hi, n, code) \
 { WPE_ACT_NONE, STYLE_BOTH, { (text), (text) }, { (x_b), (x_c) }, (hi), (n), (code) }
/* A fixed entry of one style. */
#define FIX_B(text, x, hi, n, code) \
 { WPE_ACT_NONE, STYLE_B, { (text), (text) }, { (x), (x) }, (hi), (n), (code) }
#define FIX_C(text, x, hi, n, code) \
 { WPE_ACT_NONE, STYLE_C, { (text), (text) }, { (x), (x) }, (hi), (n), (code) }

#define E_SPEC_LEN(spec) ((int)(sizeof(spec) / sizeof((spec)[0])))

/* The editor bar. */
static const WpeBarSpec eblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(SAVE, "Save", 9),
 BAR2(FILE_MANAGER, "Files", 18, "Open", 18),
 BAR2(CLOSE_WINDOW, "Close W.", 28, "Close", 27),
 BAR2(FIND, "Search", 45, "Find", 37),
 BAR2(SEARCH_AGAIN, "S.Again", 56, "Next", 46),
 BAR_C(QUICK_OPEN, "Cmd", 55),
 BAR2(QUIT, "Quit", 68, "Quit", 67)
};

/* The editor bar of the programming modes (wpe, xwpe): F9 builds, as Turbo
   C's bar said, so the bar names it.  "Close" and "Again" are shortened to
   keep every key on an 80-column row; the plain editor (we) has no F9 and
   keeps the bar above.  The Modern style names Alt-M for Make, and its
   keys are shorter, so it has room for the entry too, and for "^P Cmd", the
   key that opens the box where commands and files are found by name.  The
   Messages bar is the one that offers Compile and Make by name. */
static const WpeBarSpec eblst_prog_spec[] = {
 BAR2(HELP_EDITOR, "Help", 0, "Help", 0), BAR2(SAVE, "Save", 9, "Save", 9),
 BAR2(FILE_MANAGER, "Files", 18, "Open", 18),
 BAR2(CLOSE_WINDOW, "Close", 28, "Close", 27), BAR2(FIND, "Search", 37, "Find", 36),
 BAR2(SEARCH_AGAIN, "Again", 48, "Next", 45), BAR2(MAKE, "Build", 58, "Make", 53),
 BAR_C(QUICK_OPEN, "Cmd", 64),
 BAR2(QUIT, "Quit", 68, "Quit", 71)
};

/* Editor bottom bar shown ONLY while an LSP-supported file is the active window
   (chosen per-window in e_edit) -- it swaps the "Search Again" hint for an
   "Alt-Q ? Metals" entry.  The highlighted "Alt-Q ?" (n=7) tells the user how to
   OPEN the action menu from the keyboard, the way every other entry on this bar
   shows its key in red (cf. "Alt-X Quit", "^W Close W.").  "Metals" names the
   server (when clangd/pyright is wired, give it its own variant).  The actions
   themselves run with Alt-Q+letter directly (no menu, no flicker -- the Borland
   Ctrl-K-for-blocks idea); Alt-Q ?, F1, an unknown key, or a click on this entry
   open the menu for discovery.  Alt-Q ("Query the language server") is the only
   collision-free mnemonic: M=Make, L=Install, A=exec-Make are taken and the sole
   free Alt-letter (K) has no tie to a language server.  Positions are packed a
   little tighter than the plain editor bar to fit the longer entry.  The entry
   at index 5 is the one e_lsp_bar_label renames.  The CUA style has no room
   for the Build entry. */
static const WpeBarSpec eblst_lsp_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(SAVE, "Save", 8),
 BAR2(FILE_MANAGER, "Files", 16, "Open", 20),
 BAR2(CLOSE_WINDOW, "Close", 25, "Close", 29),
 BAR2(FIND, "Search", 34, "Find", 40),
 FIX2("Alt-Q ? Metals", 44, 52, 0, 7, WPE_LSP_MENU),
 BAR_B(MAKE, "Build", 59),
 BAR2(QUIT, "Quit", 68, "Quit", 67)
};

#ifdef WPE_AI
/* Editor bottom bar shown while the AI assistant is enabled and the active
   window holds a plain file that did NOT already get the contextual LSP bar.
   It swaps the "Search Again" hint for an "Alt-A AI" entry: the highlighted
   "Alt-A" (n=5) shows the keyboard prefix, and a click on the entry opens the
   AI action menu (handled as WPE_AI_MENU in e_prog_switch).  "Alt-A AI" keeps
   the column of the "Search Again" slot it replaces in the plain editor bar;
   "F9 Build" sits right before it (the CUA style has no room for it). */
static const WpeBarSpec eblst_ai_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(SAVE, "Save", 9),
 BAR2(FILE_MANAGER, "Files", 18, "Open", 22),
 BAR2(CLOSE_WINDOW, "Close", 28, "Close", 32),
 BAR2(FIND, "Search", 37, "Find", 44),
 BAR_B(MAKE, "Build", 47),
 FIX2("Alt-A AI", 56, 57, 0, 5, WPE_AI_MENU),
 BAR2(QUIT, "Quit", 66, "Quit", 67)
};

/* Combined editor bottom bar for a file that has BOTH a language server AND the
   AI assistant enabled: it must show BOTH prefixes so neither feature loses its
   discoverability -- "Alt-Q ? LSP" opens the language-server action menu (the
   "Alt-Q ?" in red shows the keyboard prefix) and "Alt-A AI" opens the AI menu.
   To fit both in 80 columns the "Search Again" and "Search" hints are dropped
   (F4/^L still work); the server name is shown generically as "LSP" since the
   slot is shared.  Alt-Q and Alt-A both keep working regardless -- this only
   restores their on-screen hints.  The entry at index 4 is the one
   e_lsp_bar_label renames. */
static const WpeBarSpec eblst_lspai_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(SAVE, "Save", 8),
 BAR2(FILE_MANAGER, "Files", 16, "Open", 20),
 BAR2(CLOSE_WINDOW, "Close", 25, "Close", 30),
 FIX2("Alt-Q ? LSP", 34, 40, 0, 7, WPE_LSP_MENU),
 FIX2("Alt-A AI", 46, 54, 0, 5, WPE_AI_MENU),
 BAR_B(MAKE, "Build", 55),
 BAR2(QUIT, "Quit", 64, "Quit", 67)
};
#endif

/* The File-Manager bar. */
static const WpeBarSpec fblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX2("Edit", 10, 9, 0, 1, AltE),
 FIX_B("Attributes", 17, 0, 1, AltA), FIX_C("RePlace", 15, 2, 1, AltP),
 FIX2("Move", 29, 24, 0, 1, AltM),
 FIX_B("COpy", 35, 1, 1, AltO), FIX_C("DUplicate", 30, 1, 1, AltU),
 FIX("Remove", 41, 0, 1, AltR),
 BAR(CLOSE_WINDOW, "Close W.", 49), BAR2(QUIT, "Quit", 66, "Quit", 63)
};

/* The Messages bar. */
static const WpeBarSpec mblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("PreV. Err.", 9, 3, 1, AltV),
 FIX("NexT Err.", 21, 3, 1, AltT), FIX("Compile", 32, 0, 1, AltC),
 FIX("Make", 41, 0, 1, AltM), FIX("RUn", 47, 1, 1, AltU),
 BAR(CLOSE_WINDOW, "Close", 52), BAR2(QUIT, "Quit", 66, "Quit", 63)
};

/* The Watches bar. */
static const WpeBarSpec dblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(DEBUG_WATCH, "Make Watch", 9),
 BAR(DEBUG_TRACE, "Trace", 25), BAR2(DEBUG_STEP, "Step", 34, "Step", 35),
 BAR2(DEBUG_RUN, "Run", 43, "Run", 44), BAR(CLOSE_WINDOW, "Close", 53),
 BAR2(QUIT, "Quit", 67, "Quit", 64)
};

/* The bar a source window shows while a debug session runs: the keys that
   drive the session, the way Turbo C's bar named them, so the user does not
   have to remember them.  A click sends the key the label names, so "^F10
   Run" would continue and "^F2 Quit" ends the debugger.  The Modern style
   names its own keys (F11 Into, F10 Over, ^F10 Go to cursor, Shift-F5 Stop)
   and has no room for the editor's own Quit, which Ctrl-Q still does. */
static const WpeBarSpec dblst_src_spec[] = {
 BAR2(HELP_EDITOR, "Help", 0, "Help", 0), BAR2(DEBUG_TRACE, "Trace", 8, "Into", 9),
 BAR2(DEBUG_STEP, "Step", 17, "Over", 19),
 BAR2(DEBUG_GOTO_CURSOR, "Go to cursor", 25, "Go to cursor", 29),
 BAR2(DEBUG_WATCH, "Make Watch", 41, "Make Watch", 48),
 BAR2(DEBUG_QUIT, "Quit", 56, "Stop", 64),
 BAR_B(QUIT, "Quit", 66)
};

/* The bar a source window shows while the program runs under the debugger:
   only keys that work then.  F7, F8, F4 and the breakpoint and watch keys are
   refused until the program stops, so they are not named (they come back
   here when breakpoints and watches can change during a run); a click on
   "^Brk Pause" sends Ctrl-Break, so a terminal that never sends that key can
   still pause the program. */
static const WpeBarSpec dblst_run_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(DEBUG_PAUSE, "Pause", 9),
 BAR2(DEBUG_QUIT, "Quit", 21, "Stop", 21)
};
/* The same for a program that has a terminal of its own.  What the user types
   is the program's in Messages only, so the row says where to go for it in
   every other window, and in Messages that it is so.  The last entry is words
   and no key: a click on it does nothing. */
#define E_RUN_WORDS_X 36
static const WpeBarSpec dblst_run_asks_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(DEBUG_PAUSE, "Pause", 9),
 BAR2(DEBUG_QUIT, "Quit", 21, "Stop", 21),
 FIX("Runs: its input in Messages, Ctrl-G P", E_RUN_WORDS_X, 0, 0, 0)
};
static const WpeBarSpec dblst_run_input_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), BAR(DEBUG_PAUSE, "Pause", 9),
 BAR2(DEBUG_QUIT, "Quit", 21, "Stop", 21),
 FIX("You type to the program (Ctrl-D ends it)", E_RUN_WORDS_X, 0, 0, 0)
};

/* The Execute, Write, Read, Add and Show bars. */
static const WpeBarSpec xblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Execute", 19, 0, 1, AltE),
 BAR(CLOSE_WINDOW, "Close W.", 38), BAR2(QUIT, "Quit", 66, "Quit", 63)
};
static const WpeBarSpec wblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Write", 19, 0, 1, AltW),
 BAR(CLOSE_WINDOW, "Close W.", 38), BAR2(QUIT, "Quit", 66, "Quit", 63)
};
static const WpeBarSpec rblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Read", 19, 0, 1, AltR),
 BAR(CLOSE_WINDOW, "Close W.", 38), BAR2(QUIT, "Quit", 66, "Quit", 63)
};
static const WpeBarSpec ablst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Add", 19, 0, 1, AltA),
 BAR(CLOSE_WINDOW, "Close W.", 38), BAR2(QUIT, "Quit", 66, "Quit", 63)
};
static const WpeBarSpec sblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Save", 14, 0, 1, AltS),
 FIX("Change Dir", 25, 0, 1, AltC), BAR(CLOSE_WINDOW, "Close W.", 42),
 BAR(QUIT, "Quit", 66)
};
static const WpeBarSpec gblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Show", 19, 0, 1, AltS),
 BAR(CLOSE_WINDOW, "Close W.", 38), BAR2(QUIT, "Quit", 66, "Quit", 63)
};
static const WpeBarSpec oblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("Add", 14, 0, 1, AltA),
 FIX("Delete", 25, 0, 1, AltD), BAR(CLOSE_WINDOW, "Close W.", 42),
 BAR2(QUIT, "Quit", 66, "Quit", 63)
};

/* The Help viewer's bar: Backspace and Enter are keys of the viewer, not
   bindings. */
static const WpeBarSpec hblst_spec[] = {
 BAR(HELP_EDITOR, "Help", 0), FIX("<BSP> Back", 9, 0, 5, WPE_DC),
 FIX("<CR> Goto", 21, 0, 4, WPE_CR), FIX(" PreVious", 32, 4, 1, AltV),
 FIX(" NexT", 45, 4, 1, AltT), BAR(CLOSE_WINDOW, "Close", 54),
 BAR2(QUIT, "Quit", 68, "Quit", 65)
};

/* The bars themselves: one array each, as long as its list, filled for the
   style in use. */
WOPT eblst_bar[E_SPEC_LEN(eblst_spec)], eblst_prog_bar[E_SPEC_LEN(eblst_prog_spec)];
WOPT eblst_lsp_bar[E_SPEC_LEN(eblst_lsp_spec)];
#ifdef WPE_AI
WOPT eblst_ai_bar[E_SPEC_LEN(eblst_ai_spec)];
WOPT eblst_lspai_bar[E_SPEC_LEN(eblst_lspai_spec)];
#endif
WOPT fblst_bar[E_SPEC_LEN(fblst_spec)], mblst_bar[E_SPEC_LEN(mblst_spec)];
WOPT dblst_bar[E_SPEC_LEN(dblst_spec)];
WOPT dblst_src_bar[E_SPEC_LEN(dblst_src_spec)], dblst_run_bar[E_SPEC_LEN(dblst_run_spec)];
WOPT dblst_run_asks_bar[E_SPEC_LEN(dblst_run_asks_spec)], dblst_run_input_bar[E_SPEC_LEN(dblst_run_input_spec)];
WOPT xblst_bar[E_SPEC_LEN(xblst_spec)], wblst_bar[E_SPEC_LEN(wblst_spec)];
WOPT rblst_bar[E_SPEC_LEN(rblst_spec)], ablst_bar[E_SPEC_LEN(ablst_spec)];
WOPT sblst_bar[E_SPEC_LEN(sblst_spec)], hblst_bar[E_SPEC_LEN(hblst_spec)];
WOPT gblst_bar[E_SPEC_LEN(gblst_spec)], oblst_bar[E_SPEC_LEN(oblst_spec)];

/* Each bar with its list and, once filled, how many entries the style in use
   gave it. */
static struct {
 WOPT *bar;
 const WpeBarSpec *spec;
 int n;           /* entries in the list */
 int count;       /* entries in the style in use */
} e_bars[] = {
#define E_BUILD(name) { name##_bar, name##_spec, E_SPEC_LEN(name##_spec), 0 }
 E_BUILD(eblst), E_BUILD(eblst_prog), E_BUILD(eblst_lsp),
#ifdef WPE_AI
 E_BUILD(eblst_ai), E_BUILD(eblst_lspai),
#endif
 E_BUILD(fblst), E_BUILD(mblst), E_BUILD(dblst),
 E_BUILD(dblst_src), E_BUILD(dblst_run),
 E_BUILD(dblst_run_asks), E_BUILD(dblst_run_input),
 E_BUILD(xblst), E_BUILD(wblst), E_BUILD(rblst), E_BUILD(ablst),
 E_BUILD(sblst), E_BUILD(hblst), E_BUILD(gblst), E_BUILD(oblst)
#undef E_BUILD
};

#define E_BARS_COUNT ((int)(sizeof(e_bars) / sizeof(e_bars[0])))

/* The labels of the entries bound to an action: one slot each, kept while the
   style lasts because a bar holds a pointer to its label.  A bar whose labels
   do not fit gets the words alone, so the pool can never be overrun. */
#define E_BAR_LABEL_LEN 40
#define E_BAR_LABELS_MAX 256
static char e_bar_labels[E_BAR_LABELS_MAX][E_BAR_LABEL_LEN];
static int e_bar_labels_used;

/**
 * e_bar_label_slot - The next free slot for the label of an entry.
 * Return: a buffer of E_BAR_LABEL_LEN bytes, NULL when the pool is used up.
 */
static char *e_bar_label_slot(void)
{
 if (e_bar_labels_used >= E_BAR_LABELS_MAX)
  return(NULL);
 return(e_bar_labels[e_bar_labels_used++]);
}

/**
 * e_bar_fill_entry - Make one bar entry from its list entry.
 * @dst: the entry to fill; @spec: what it is made from; @style: the key style.
 *
 * An entry bound to an action reads "<key> <words>": the key and the code a
 * click sends are what the key table names for the action in this style, and
 * the key is the part drawn in the hot colour.
 */
static void e_bar_fill_entry(WOPT *dst, const WpeBarSpec *spec, int style)
{
 char *label = NULL;
 int keylen = 0;

 dst->x = spec->x[style];
 if (spec->action == WPE_ACT_NONE)
 {
  dst->t = (char *)spec->text[style];
  dst->s = spec->hi;
  dst->n = spec->n;
  dst->as = spec->code;
  return;
 }
 label = e_bar_label_slot();
 if (label)
  wpe_bar_entry_text(label, E_BAR_LABEL_LEN, (WpeAction)spec->action, style,
                     spec->text[style], &keylen);
 dst->t = label ? label : (char *)spec->text[style];
 dst->s = 0;
 dst->n = keylen;
 dst->as = wpe_binding_bar_code((WpeAction)spec->action, style);
}

/**
 * e_bar_fill - Fill one bar for a style: the entries the style has, in order.
 * @b: a row of e_bars; @style: the key style.
 */
static void e_bar_fill(int b, int style)
{
 int j, used = 0;

 for (j = 0; j < e_bars[b].n; j++)
 {
  if (!(e_bars[b].spec[j].styles & WPE_STYLE_BIT(style)))
   continue;
  e_bar_fill_entry(&e_bars[b].bar[used++], &e_bars[b].spec[j], style);
 }
 e_bars[b].count = used;
}

void e_bars_use_style(int style)
{
 static int built = -1;
 int b;

 if (built == style)
  return;
 built = style;
 e_bar_labels_used = 0;
 for (b = 0; b < E_BARS_COUNT; b++)
  e_bar_fill(b, style);
}

int e_bar_length(WOPT *bar)
{
 int b;

 for (b = 0; b < E_BARS_COUNT; b++)
  if (e_bars[b].bar == bar)
   return(e_bars[b].count);
 return(0);
}

/**
 * e_pack_button_bar - Arrange a status-bar's clickable shortcuts compactly.
 * @bar: the button list to lay out (modified in place).
 * @n:   number of buttons in @bar.
 * @x0:  first column.
 * @gap: blank columns left between adjacent buttons.
 *
 * Gives a window's bottom shortcut bar (F1 Help, Add, Delete, ...) the same
 * tight, left-aligned look as the editor's, instead of wide gaps the user
 * reads as "broken".  Each label is placed right after the previous one with
 * a uniform gap, and the stored position drives both where the label is drawn
 * and where a mouse click on it lands, so what the user sees and what they
 * can click always agree.
 */
void e_pack_button_bar(WOPT *bar, int n, int x0, int gap)
{
 int i, x = x0;

 for (i = 0; i < n; i++)
 {
  bar[i].x = x;
  x += (int)strlen(bar[i].t) + gap;
 }
}

/** The rank of an entry of a bar: 0 is the last to go. */
#define BAR_RANK_QUIT 0
#define BAR_RANK_HELP 1
#define BAR_RANK_OWN_KEY 2
#define BAR_RANK_CLOSE 3
#define BAR_RANK_REST 4          /* and the place of the entry on, so the left ones outlast the right */
#define BAR_RANK_NO_KEY 1000     /* an entry that is a sentence, with no key: it is no way out, and goes first */
#define BAR_CLOSE_WORD "Close"

/**
 * e_bar_last_keyed - The last entry of a bar that has a key: Quit, or what ends the session in its place.
 * @bar: the bar; @n: how many entries it has.
 * Return: its place, -1 when no entry has a key.
 *
 * An entry that is only words (a bar names, besides the keys, what the program under it is doing) has no key
 * and no click answer: it is the last to be missed, and it must never stand where Quit would.
 */
static int e_bar_last_keyed(const WOPT *bar, int n)
{
 int i;

 for (i = n - 1; i >= 0; i--)
  if (bar[i].as != 0)
   return(i);
 return(-1);
}

/**
 * e_bar_rank - How long an entry of a bar stays when the row is short of room.
 * @bar: the bar; @i: the entry; @n: how many entries the bar has; @quit: the last entry that has a key.
 * Return: its rank, 0 the last to go.
 */
static int e_bar_rank(const WOPT *bar, int i, int n, int quit)
{
 (void)n;
 if (bar[i].as == 0)
  return(BAR_RANK_NO_KEY);
 if (i == quit)
  return(BAR_RANK_QUIT);
 if (i == 0)
  return(BAR_RANK_HELP);
 if (strstr(bar[i].t, BAR_CLOSE_WORD) != NULL)
  return(BAR_RANK_CLOSE);
 if (i == 1)
  return(BAR_RANK_OWN_KEY);
 return(BAR_RANK_REST + i);
}

/** The blanks between two entries when the bar is packed for a narrow screen. */
#define BAR_VIEW_GAP 1

void e_bar_view(const WOPT *bar, int n, int rlim, WpeBarView *v)
{
 int cells[E_BAR_VIEW_MAX], rank[E_BAR_VIEW_MAX], shown[E_BAR_VIEW_MAX];
 int i, x = 0, quit;

 v->n = 0;
 if (n > E_BAR_VIEW_MAX)
  n = E_BAR_VIEW_MAX;
 if (n <= 0)
  return;
 if (bar[n - 1].x + (int)strlen(bar[n - 1].t) <= rlim)
 {
  /* The row has room for the bar as it was made: every entry stands where it always stood. */
  for (i = 0; i < n && bar[i].x < MAXSCOL; i++)
  {
   v->idx[v->n] = i;
   v->x[v->n++] = bar[i].x;
  }
  return;
 }
 quit = e_bar_last_keyed(bar, n);
 for (i = 0; i < n; i++)
 {
  cells[i] = (int)strlen(bar[i].t);
  rank[i] = e_bar_rank(bar, i, n, quit);
 }
 (void)wpe_fit_pack_by_rank(cells, rank, n, rlim, BAR_VIEW_GAP, shown);
 for (i = 0; i < n; i++)
 {
  if (!shown[i])
   continue;
  v->idx[v->n] = i;
  v->x[v->n++] = x;
  x += cells[i] + BAR_VIEW_GAP;
 }
}

/** The widest gap between entries that still lets the last one end whole.
    The entries are drawn one column in and the last must end at or before
    the second column from the right edge; a gap of two reproduces the
    hand-tuned spacing, one is the tightest that keeps the entries apart. */
#define BAR_WIDE_GAP 2
#define BAR_TIGHT_GAP 1

/**
 * e_bar_pack_to_fit - Lay a bar out again, tight, so its last entry ends whole.
 * @bar: a bar whose entry text changed (a server's name on the language
 *   server bar).
 *
 * What the user gets: the last entry (Alt-X Quit) is never cut at the right
 * edge, whatever the name of the language server.  The wide gap is used when
 * the row still fits with it, the tight one when it does not.
 */
static void e_bar_pack_to_fit(WOPT *bar)
{
 int i, sum = 0, n = e_bar_length(bar);

 for (i = 0; i < n; i++)
  sum += (int)strlen(bar[i].t);
 e_pack_button_bar(bar, n, 0,
                   (sum + (n - 1) * BAR_WIDE_GAP <= MAXSCOL - 2) ? BAR_WIDE_GAP : BAR_TIGHT_GAP);
}

/* Where the language-server name sits on the two bars that carry it. */
#define BAR_LSP_NAME_ENTRY 5
#define BAR_LSPAI_NAME_ENTRY 4

/** The words before a server's name on its entry. */
#define BAR_LSP_PREFIX "Alt-Q ? "
/** The fewest letters of a server's name kept when the row is short of room. */
#define BAR_NAME_MIN_KEEP 4
/** The mark that says a server's name was cut ("pyright" reads "pyrig~"). */
#define BAR_NAME_CUT_MARK "~"

/**
 * e_bar_name_entry - Name the server on one bar, cutting the name to the room.
 * @bar: the bar; @idx: the entry that carries the name; @label: the text
 *   that entry will keep; @size: its size; @server: the server's name.
 *
 * What the user gets: the entry reads "Alt-Q ? <server>" and the row still
 * ends with a whole Quit.  When the other entries leave too little room for
 * the full name, the name is cut to the room that is left and ends in "~"
 * (pyright shows as "pyrig~" on the Borland bar), never below
 * BAR_NAME_MIN_KEEP letters.  Every entry of the row is packed tight to the
 * room by the same rule, so a server added later needs no change here.
 */
static void e_bar_name_entry(WOPT *bar, int idx, char *label, size_t size,
                             const char *server)
{
 int i, others = 0, n = e_bar_length(bar), len = (int)strlen(server);
 int room, keep = len;
 const char *mark = "";

 for (i = 0; i < n; i++)
  if (i != idx)
   others += (int)strlen(bar[i].t);
 room = MAXSCOL - 2 - others - (n - 1) * BAR_TIGHT_GAP - (int)strlen(BAR_LSP_PREFIX);
 if (len > room)
 {
  keep = room - (int)strlen(BAR_NAME_CUT_MARK);
  if (keep < BAR_NAME_MIN_KEEP)
   keep = BAR_NAME_MIN_KEEP;
  /* a floor that reaches the whole name cuts nothing, so it gets no mark */
  if (keep < len)
   mark = BAR_NAME_CUT_MARK;
 }
 snprintf(label, size, BAR_LSP_PREFIX "%.*s%s", keep, server, mark);
 bar[idx].t = label;
 e_bar_pack_to_fit(bar);
}

void e_bars_name_server(const char *server)
{
 static char label[E_BAR_LABEL_LEN];
#ifdef WPE_AI
 static char label_ai[E_BAR_LABEL_LEN];
#endif

 e_bar_name_entry(eblst_lsp_bar, BAR_LSP_NAME_ENTRY, label, sizeof(label), server);
#ifdef WPE_AI
 e_bar_name_entry(eblst_lspai_bar, BAR_LSPAI_NAME_ENTRY, label_ai, sizeof(label_ai), server);
#endif
}
