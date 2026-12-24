#ifndef WE_BARS_H
#define WE_BARS_H

/* we_bars.h -- the bottom bars (the row of clickable key hints under a window).

   Every bar is one list of entries, each an action of the key table
   (we_bindings.c) or a fixed mnemonic.  The list is turned into the entries a
   window draws and clicks when a key style is chosen: the key a bar names and
   the key a click sends come from the table for that style, so a bar cannot
   name a key the style does not bind.  A bar is one array that every window
   points at; changing the key style fills it again.  Needs edit.h for WOPT. */

extern WOPT eblst_bar[], eblst_prog_bar[];
extern WOPT eblst_lsp_bar[];
#ifdef WPE_AI
extern WOPT eblst_ai_bar[], eblst_lspai_bar[];
#endif
extern WOPT fblst_bar[], mblst_bar[], dblst_bar[];
extern WOPT dblst_src_bar[], dblst_run_bar[];
extern WOPT dblst_run_asks_bar[], dblst_run_input_bar[];   /* the program has a terminal: other windows, Messages */
extern WOPT xblst_bar[], wblst_bar[], rblst_bar[];
extern WOPT ablst_bar[], sblst_bar[], hblst_bar[];
extern WOPT gblst_bar[], oblst_bar[];

/**
 * e_bars_use_style - Fill every bottom bar for a key style.
 * @style: WPE_STYLE_*.
 *
 * The bars keep their address; their entries and their length become the
 * style's.  Asking for the style already in use changes nothing, so the
 * label a language server's bar was given stays.
 */
void e_bars_use_style(int style);

/**
 * e_bar_length - How many entries a bar has in the style in use.
 * @bar: any bottom bar.
 * Return: the number of entries, 0 for an array that is not a bar.
 */
int e_bar_length(WOPT *bar);

/** The entries of a bar the screen has room for, with the column each stands at. */
#define E_BAR_VIEW_MAX 16
typedef struct {
 int n;                         /* how many entries are shown */
 int idx[E_BAR_VIEW_MAX];       /* each one's place in the bar */
 int x[E_BAR_VIEW_MAX];         /* the column it starts at, as WOPT.x */
} WpeBarView;

/**
 * e_bar_view - Which entries of a bar the row has room for, and where they stand.
 * @bar: the bar; @n: how many entries it has; @rlim: the last column the row may use; @v: receives the view.
 *
 * What the user gets: on a screen as wide as the bar was made for the entries stand where they always stood, not
 * one cell changes.  On a narrower one the entries that do not fit go whole, never cut, and the rest are packed
 * to the left: an entry that is only words (no key) goes first, Quit (the last entry that has a key) goes last,
 * then Help, the window's own key, Close, and the others from the left.  The key of
 * an entry that went keeps working, and no click lands on it.  The drawing and the mouse both ask this, so what
 * is drawn is what a click answers.
 */
void e_bar_view(const WOPT *bar, int n, int rlim, WpeBarView *v);

/**
 * e_bars_name_server - Name the language server on the bars that carry it.
 * @server: "Metals", "clangd", "pyright", ...
 *
 * What the user gets: the bar hint reads "Alt-Q ? <server>" for the file in
 * the window, and every entry is laid out again so the last one is whole at
 * 80 columns.  The one place that changes a bar's text after the style fills it.
 */
void e_bars_name_server(const char *server);

#endif /* WE_BARS_H */
