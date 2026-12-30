/* we_ai_ws.c - the AI assistant's WORKSPACE layer: which files the agent may
 * study (scope), a checkpoint before an unattended run, the changeset review
 * afterwards (navigable with the Next/Prev-Error keys), and sessions tied to
 * the workspace.  Editor-side.  Compiled only under --enable-ai (WPE_AI). */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef WPE_AI

#include "messages.h"
#include "edit.h"
#include "we_rowkey.h"
#include "we_rowread.h"
#include "WeExpArr.h"
#include "progr.h"
#include "we_buffer.h"
#include "we_lineend.h"
#include "we_ai.h"
#include "we_ai_record.h"
#include "we_ai_wait.h"
#include "we_ai_loop.h"
#include "we_ai_path.h"
#include "we_ai_box.h"
#include "we_asktext.h"
#include "we_ai_ckrec.h"
#include "we_ai_ckfolder.h"
#include "we_ai_bits.h"
#include "we_ai_ways.h"
#include "we_ai_kept.h"
#include "we_ai_lines.h"
#include "we_ai_gone.h"
#include "we_ai_openrun.h"
#include "we_ai_rest.h"
#include "we_ai_pace.h"
#include "we_ai_taint.h"
#include "we_ai_budget.h"
#include "we_ai_ownnames.h"
#include "we_contain.h"
#include "we_homehold.h"
#include "we_startcmd.h"
#include "we_contain_face.h"    /* WPE_FACE_EXIT_REFUSED */
#include "we_runmark.h"
#include "we_runhash.h"
#include "we_gitfacts.h"
#include "we_gitscan.h"
#include "we_gitwatch.h"
#include "we_journal.h"
#include "we_read.h"
#include "we_places.h"
#include "we_fdloop.h"
#include "we_paint.h"
#include "we_fmt.h"
#include "we_seen.h"
#include "we_testseam.h"
#include "we_fileop.h"
#include "options.h"

#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <errno.h>
#include <libgen.h>
#include <fcntl.h>
#include <sys/file.h>                   /* flock: the conversation records' lock */
#include <unistd.h>
#include <dirent.h>
#include <limits.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <json-c/json.h>

extern struct dirfile **e_p_df;      /* project member list (we_prog.c)      */

/* ===================== small helpers ===================================== */

static char *ws_strdup(const char *s)
{
 size_t n = strlen(s ? s : "") + 1;
 char *p = malloc(n);
 if (p) memcpy(p, s ? s : "", n);
 return p;
}

/* wpe_ai_shell_quote and wpe_ai_shell_quote_dup, the quoter, are in
   we_ai_quote.c, so a unit test can build them without the review code. */

static void ws_list_push(char ***l, int *n, int *cap, char *s)
{
 if (*n == *cap) { *cap = *cap ? *cap * 2 : 8; *l = realloc(*l, (size_t)(*cap) * sizeof **l); }
 (*l)[(*n)++] = s;
}

static int ws_list_has(char **l, int n, const char *s)
{
 int i;
 for (i = 0; i < n; i++) if (!strcmp(l[i], s)) return 1;
 return 0;
}

void wpe_ai_free_list(char **list, int n)
{
 int i;
 if (!list) return;
 for (i = 0; i < n; i++) free(list[i]);
 free(list);
}

/* The noun the read owner's sentences use for a file this layer reads. */
#define WS_READ_WHAT WPE_AI_READ_WHAT
/* Test-only hook step (see wpe_ai_test_swap_at): between the walk reading a
   folder's entries and entering the folders it found. */
#define WS_TEST_SWAP_BEFORE_ENTER WPE_TEST_FAULT_AI_WALK_SWAP_BEFORE_ENTER
/* Test-only hook step: after a revert judged the way to its file, before it
   writes or removes there. */
#define WS_TEST_SWAP_AFTER_REVERT_CHECK WPE_TEST_FAULT_REVERT_SWAP_AFTER_CHECK

/**
 * ws_test_value - The value a test run gave one of this layer's valued test variables.
 * @name: the variable (the hooks' planted paths, their time limit, the apply's hold).
 *
 * What the user gets: such a variable left in a shell changes nothing, because it is read only
 * when the test harness has also set the seam owner's guard (we_testseam.h).
 * Return: the value, or NULL outside a test run or when it is unset.
 */
static const char *ws_test_value(const char *name)
{
 if (!wpe_test_seams_on()) return NULL;
 return getenv(name);
}

/**
 * ws_read_file - The first @maxlen bytes of a file, for a caller that only shows or compares them.
 * @path: the file; @maxlen: the most bytes taken.
 *
 * What the user gains: the review compares what a run left at a name, and a
 * link the run planted there is compared by the file it leads to, as it
 * always was; the link is followed once, here, and the read owner then opens
 * the place it led to without following another, so a pipe or a device at
 * the end is refused and never waited for.
 * Return: the malloc'd text, NULL when the file cannot be read.
 */
static char *ws_read_file(const char *path, size_t maxlen)
{
 char real[WPE_PATH_SIZE];
 WpeReadOutcome o;
 if (wpe_path_resolve_for_read(path, real, sizeof real) != 0) return NULL;
 return wpe_path_read_judged(real, maxlen, WPE_READ_CUT, NULL, &o);
}

/**
 * ws_read_before_image - A file whole, for a copy that will be written back.
 * @path: the file; @len: receives the count; @o: receives why nothing was read.
 *
 * A file over WPE_AI_BEFORE_IMAGE_MAX is refused, never cut: an image cut short
 * would be restored short.
 * Return: the malloc'd bytes, NULL with @o saying why.
 */
static char *ws_read_before_image(const char *path, size_t *len, WpeReadOutcome *o)
{
 return wpe_path_read_judged(path, WPE_AI_BEFORE_IMAGE_MAX, WPE_READ_WHOLE_OR_REFUSE, len, o);
}

/**
 * ws_write_state_bytes - Write @len bytes to a file in the editor's state folder.
 * @sub: the folder below the state folder (NULL, or one or two names);
 * @leaf: the file's name; @text/@len: the bytes; @o: receives the outcome.
 *
 * Every file this layer keeps for itself is one the user relies on later: the
 * conversation to resume, the before image and the recorded mode a revert
 * puts back.  The owner of the editor's own folders makes the folder private
 * to the user, judges every component of it, and writes the file new and
 * private (wpe_write_own_bytes), so a link or a file somebody else put there
 * is never written through, and a disk that filled up or a device that went
 * away is a failure and not a half file.
 * Return: 0 when the file holds the bytes, -1 with the reason in @o (and
 * errno).
 */
static int ws_write_state_bytes(const char *sub, const char *leaf, const char *text, size_t len,
                                WpeWriteOutcome *o)
{
 if (wpe_write_own_bytes(WPE_OWN_STATE, sub, leaf, text, len, o) == 0) return 0;
 errno = o->err ? o->err : EIO;
 return -1;
}

/** ws_write_state_file - ws_write_state_bytes for a string. */
static int ws_write_state_file(const char *sub, const char *leaf, const char *text,
                               WpeWriteOutcome *o)
{
 return ws_write_state_bytes(sub, leaf, text, strlen(text), o);
}

/**
 * ws_state_file_path - Where a file of the state folder is, for reading it.
 * @sub: the folder below the state folder; @leaf: the file's name;
 * @path/@sz: receive the full path.
 * Return: 0 with the path, -1 with errno ENOENT when the folder is not there
 * (no home folder, or nothing was ever kept), and no folder made.
 *
 * What the user gets: reading what the editor kept never leaves an empty
 * folder behind, and never looks in a folder somebody else owns.
 */
static int ws_state_file_path(const char *sub, const char *leaf, char *path, size_t sz)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_STATE, sub, WPE_OWN_LOOK, &d, &o) != 0) {
  errno = o.err ? o.err : ENOENT;
  return -1;
 }
 if (wpe_path_join(path, sz, d.path, leaf) != 0) {
  errno = ENAMETOOLONG;
  return -1;
 }
 return 0;
}

/** Why the editor has no state folder of its own to keep a run's files in. */
#define WS_NO_HOME_REASON "no home folder is known (HOME is not set)"

/**
 * ws_say_failed -Tell the user one file this layer could not do what it promised.
 * @f: any window of the editor; @what: the job as a verb phrase ("restore",
 * "save the conversation to"); @path: the file it was about; @reason: why it
 * did not happen, in the words of whoever refused.
 *
 * A conversation, a before image or a restored file that never reached the disk
 * looks exactly like one that did, and the next thing the user does depends on
 * which it was.  So the pane says it in the error colour, naming the path
 * (where to look) and the reason (what to fix: a full disk, a folder that is
 * not one, a file left read-only, a workspace that refused).  Every failure
 * this layer reports comes through here, so one shape covers whatever refused:
 * the kernel, a command the workspace owns, or a checkpoint holding nothing.
 * The sentence is built in memory of its own: it names a path, and a line of a
 * fixed size cut the reason off a long one.
 */
static void ws_say_failed(FENSTER *f, const char *what, const char *path, const char *reason)
{
 char *line = wpe_fmt_dup("could not %s %s: %s", what, path, reason);

 if (!line)
  return;
 wpe_ai_pane_error(f, line);
 free(line);
}

/**
 * ws_say_left_out - Tell the user a file has no before image, and why.
 * @f: any window of the editor; @path: the file; @o: the read owner's refusal.
 *
 * A file the checkpoint could not read whole (a pipe, a socket, a link, a
 * folder, a file over the bound) is left out of it and named here, so the
 * user knows a revert will not put that file back.  A file that is not there
 * yet has nothing to save and is not mentioned.
 */
static void ws_say_left_out(FENSTER *f, const char *path, const WpeReadOutcome *o)
{
 char reason[WPE_PATH_MSG_MAX], line[WPE_AI_REFUSAL_LINE_MAX];
 if (wpe_read_outcome_missing(o)) return;
 (void)wpe_read_reason(reason, sizeof reason, o);
 snprintf(line, sizeof line, "left out of the checkpoint: %s: %s", path, reason);
 wpe_ai_pane_error(f, line);
}

/**
 * ws_write_failed - Tell the user one file this layer could not write.
 * @f: any window of the editor; @what: the file's job as a verb phrase
 * ("save the conversation to"); @path: where it was to go; @err: the errno the
 * failed call left.
 *
 * A write is refused by the kernel, so its reason is the errno's own words.
 */
static void ws_write_failed(FENSTER *f, const char *what, const char *path, int err)
{
 ws_say_failed(f, what, path, strerror(err));
}

/**
 * ws_output_reason - The first non-empty line of a command's output.
 * @out: what the command printed, NULL when it printed nothing; @status: its
 * exit status; @buf/@sz: where the reason goes.
 *
 * A restore the workspace refused is refused by the workspace's own tool, so
 * the reason is that tool's sentence and not an errno: git says why it would
 * not put the file back ("error: unable to unlink old 't.c': Permission
 * denied"), and that is the line the user can act on.  One line is enough
 * because the pane is where the user reads it, and the review's summary counts
 * the files that kept the change.
 */
static void ws_output_reason(const char *out, int status, char *buf, size_t sz)
{
 const char *p = out;
 while (p && *p) {
  const char *e = strchr(p, '\n');
  size_t l = e ? (size_t)(e - p) : strlen(p);
  while (l && (p[l - 1] == '\r' || p[l - 1] == ' ')) l--;
  if (l) {
   if (l >= sz) l = sz - 1;
   memcpy(buf, p, l);
   buf[l] = '\0';
   return;
  }
  if (!e) break;
  p = e + 1;
 }
 snprintf(buf, sz, "the command failed (status %d)", status);
}

/**
 * ws_state_folder_make - Make the state folder a feature is about to write into.
 * @f: any window of the editor; @sub: the folder below the state folder;
 * @path/@sz: receive its path.
 * Return: 0 when it is the user's own private folder afterwards.
 *
 * The result used to be dropped: every write below it then failed too, and
 * the user was told nothing about either.  Checking turns that into one pane
 * line naming the folder and the reason, before the writes that need it are
 * attempted, so a folder that is missing is reported once and not once per
 * file that would have gone into it.  With no home folder there is no state
 * folder, which is said instead of a folder made under the working folder.
 */
static int ws_state_folder_make(FENSTER *f, const char *sub, char *path, size_t sz)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_STATE, sub, WPE_OWN_MAKE, &d, &o) == 0) {
  if (wpe_path_copy(path, sz, d.path) == 0) return 0;
  ws_write_failed(f, "create the folder", d.path, ENAMETOOLONG);
  return -1;
 }
 path[0] = '\0';
 if (o.no_place)
  ws_say_failed(f, "make", "the editor's state folder", WS_NO_HOME_REASON);
 else
  ws_write_failed(f, "create the folder", o.path, o.err);
 return -1;
}

/* The workspace root: the project dir when a .prj is open, else the file's. */
static char *ws_root(FENSTER *f)
{
 char *d = e_build_dir(f);
 if (d && *d) return d;
 free(d);
 return ws_strdup(f->dirct ? f->dirct : ".");
}

/**
 * wpe_ai_workspace_root - The workspace folder the assistant's scope uses.
 * @f: any window of the editor.
 * Return: the malloc'd folder (the project's when one is open, else the file's).
 */
char *wpe_ai_workspace_root(FENSTER *f)
{
 return ws_root(f);
}

/* ===================== scope ============================================= */

/* The title a new, unsaved file carries until it is given a name. */
#define WS_UNNAMED_TITLE "Noname"

/**
 * ws_is_real_file_window - Is this window a file the user opened and named?
 * @w: the window.
 *
 * What the user gains: the assistant's scope lists the user's files and never
 * the editor's own panes, lists or an unsaved scratch window.  A pane is told
 * by the tag the editor gave it when it opened it, so a file the user named
 * "Messages" or "Help" is still a file of theirs.
 * Return: 1 for a named file, 0 for anything else.
 */
static int ws_is_real_file_window(FENSTER *w)
{
 if (!w || !w->datnam || !*w->datnam || !w->dirct) return 0;
 if (!DTMD_ISTEXT(w->dtmd)) return 0;
 if (!e_window_is_text(w)) return 0;
 if (e_window_pane(w) != WPE_PANE_FILE) return 0;
 return !e_window_title_is(w, WS_UNNAMED_TITLE);
}

/**
 * wpe_ai_window_is_editable_file - May the assistant rewrite this window's text?
 * @w: the window an Edit, a Complete or a Multi-file edit was asked from.
 *
 * What the user gains: the assistant edits files and nothing else.  The AI
 * pane, the Messages window and every other tool pane are text windows to the
 * editor (they are buffers with a name), and the pane is where the focus rests
 * after a chat reply or a cancelled task; without this question the next Alt-A
 * e diffed the pane's own transcript and "y" overwrote it with a file.  A
 * window is editable here when it is a real file window (ws_is_real_file_window:
 * a text buffer backed by a path, not one of the editor's named panes) whose
 * text the user may change as well: the read-only viewers (Help, the clipboard,
 * a locked file on disk) and the output panes all carry WPE_INS_READONLY.
 *
 * Return: 1 for a file window the assistant may edit, 0 for anything else.
 */
int wpe_ai_window_is_editable_file(FENSTER *w)
{
 if (!ws_is_real_file_window(w)) return 0;
 if (w->ins == WPE_INS_READONLY) return 0;
 return 1;
}

/**
 * ws_scope_skips_dotfile - Is this file of the open file's folder left out of the files the run may edit by default?
 * @name: a name in that folder.
 *
 * What the user gets: the settings and tool files of a project (.envrc,
 * .eslintrc) are never offered as files the assistant may change on its own;
 * they are named in the scope only when the user opens one.  This chooses
 * what the run may edit, not what the review shows: the review lists every
 * path the run changed, whatever its name.
 */
static int ws_scope_skips_dotfile(const char *name)
{
 return wpe_own_scope_skips(name);
}

static int ws_source_like(const char *name)
{
 const char *ext = strrchr(name, '.');
 static const char *ok[] = { ".c", ".h", ".cc", ".cpp", ".hpp", ".py", ".go",
   ".rs", ".java", ".scala", ".js", ".ts", ".sh", ".md", ".txt", ".mk",
   ".am", ".ac", ".pl", ".f", ".pas", ".cob", NULL };
 int i;
 if (!ext) return !strcmp(name, "Makefile");
 for (i = 0; ok[i]; i++) if (!strcasecmp(ext, ok[i])) return 1;
 return 0;
}

/**
 * ws_entry_is_listable - May an entry of the scope's folder be offered as a file?
 * @kind: what wpe_read_entry_kind said.
 *
 * What the user gains: a folder that happens to be called d.c is not listed
 * as a file, so no empty before image is kept for it.  A pipe, a socket, a
 * device or a link called t.c is listed, so that the checkpoint can leave it
 * out and name it in the pane with the reason, instead of saying nothing.
 */
static int ws_entry_is_listable(mode_t kind)
{
 return kind != 0 && kind != S_IFDIR;
}

int wpe_ai_scope_files(FENSTER *f, int with_project, int with_folder, char ***out)
{
 ECNT *cn = f->ed;
 char **l = NULL;
 int n = 0, cap = 0, i;

 for (i = cn->mxedt; i > 0; i--) {
  FENSTER *w = cn->f[i];
  char *p;
  if (!ws_is_real_file_window(w)) continue;
  p = e_mkfilename(w->dirct, w->datnam);
  if (p && !ws_list_has(l, n, p)) ws_list_push(&l, &n, &cap, p); else free(p);
 }
 if (with_project && e_project_is_open() && e_p_df && e_p_df[0]) {
  char *root = ws_root(f);
  int k;
  for (k = 0; k < wpe_listsel_count(e_p_df[0], 1); k++) {
   const char *m = wpe_listsel_entry(e_p_df[0], k, 1);
   char *p;
   if (!m || !*m) continue;
   if (m[0] == '/') p = ws_strdup(m);
   else { size_t L = strlen(root) + strlen(m) + 2; p = malloc(L); if (p) snprintf(p, L, "%s/%s", root, m); }
   if (p && !ws_list_has(l, n, p)) ws_list_push(&l, &n, &cap, p); else free(p);
  }
  free(root);
 }
 if (with_folder && f->dirct) {
  WpeReadAsk ask = WPE_READ_ASK_FOLDER(WS_READ_WHAT);
  WpeReadOutcome ro;
  DIR *d = wpe_read_folder(f->dirct, &ask, &ro);
  struct dirent *de;
  int added = 0;
  while (d && (de = readdir(d)) && added < 60) {
   char *p;
   size_t L;
   if (ws_scope_skips_dotfile(de->d_name) || !ws_source_like(de->d_name)) continue;
   if (!ws_entry_is_listable(wpe_read_entry_kind(d, de->d_name))) continue;
   L = strlen(f->dirct) + strlen(de->d_name) + 2;
   p = malloc(L);
   if (!p) continue;
   snprintf(p, L, "%s/%s", f->dirct, de->d_name);
   if (!ws_list_has(l, n, p)) { ws_list_push(&l, &n, &cap, p); added++; } else free(p);
  }
  if (d) closedir(d);
 }
 *out = l;
 return n;
}

/* A prompt block naming the files currently OPEN in the editor, with the one the
   user is focused on marked, so every AI mode is handed the working set directly
   instead of having to discover it (e.g. by inspecting running processes).
   Writes into buf (empty string when nothing qualifies) and returns it.
   A file line that does not fit is left out whole; the block never carries a
   cut line or a mark into the request. */

/* The room a file line needs before the next window is looked at. */
#define WS_OPEN_LINE_ROOM 96
#define WS_OPEN_HEADER \
 "FILES OPEN IN THE EDITOR (the user's working set right now; prefer these " \
 "when the request does not name a file):\n"
#define WS_OPEN_FOCUSED "   <- focused (the file the user is looking at)"

char *wpe_ai_open_windows_block(FENSTER *f, char *buf, size_t n)
{
 ECNT *cn = f->ed;
 char **seen = NULL;
 WpeFmtText t;
 /* When AI is invoked, f is often the AI pane rather than a file window, so mark
    the topmost real file window as focused; when f IS a file window, mark it. */
 int i, nseen = 0, cap = 0, count = 0, f_real = ws_is_real_file_window(f);

 wpe_fmt_begin_block(&t, buf, n);
 for (i = cn->mxedt; i > 0 && wpe_fmt_room(&t) >= WS_OPEN_LINE_ROOM; i--) {
  FENSTER *w = cn->f[i];
  char *p;
  int focused;
  if (!ws_is_real_file_window(w)) continue;
  p = e_mkfilename(w->dirct, w->datnam);
  if (!p) continue;
  if (ws_list_has(seen, nseen, p)) { free(p); continue; }   /* one entry per file */
  ws_list_push(&seen, &nseen, &cap, p);                     /* takes ownership of p */
  if (count == 0)
   (void) wpe_fmt_add_block(&t, "%s", WS_OPEN_HEADER);
  focused = f_real ? (w == f) : (count == 0);
  if (focused)
   (void) wpe_fmt_add_block(&t, "  %s%s\n", p, WS_OPEN_FOCUSED);
  else
   (void) wpe_fmt_add_block(&t, "  %s\n", p);
  count++;
 }
 wpe_ai_free_list(seen, nseen);
 return buf;
}

/**
 * ws_window_text - A window's text as the model reads a file: LF line breaks.
 * @w: the window.
 *
 * The line-ending owner writes it, so a line the editor folded over several
 * rows is one line, as it is in the file: a plan or a read_file counts the
 * lines the file has, not the pieces the window keeps them in.
 * Return: the text, malloc'd, or NULL when memory ran out.
 */
static char *ws_window_text(FENSTER *w)
{
 BUFFER *b = e_window_text(w);
 char *t = NULL;

 e_eol_text(b, 0, 0, b->mxlines, 0, E_EOL_LF, 0, &t);
 return t;
}

static FENSTER *ws_find_window(FENSTER *f, const char *path)
{
 ECNT *cn = f->ed;
 int i;
 for (i = cn->mxedt; i > 0; i--) {
  FENSTER *w = cn->f[i];
  char *p;
  int same;
  if (!ws_is_real_file_window(w)) continue;
  p = e_mkfilename(w->dirct, w->datnam);
  same = p && !strcmp(p, path);
  free(p);
  if (same) return w;
 }
 return NULL;
}

/**
 * wpe_ai_read_scope_file - A workspace file as the editor has it now.
 * @f: any window of the editor; @path: the file, as the model named it.
 *
 * An open window wins over the disk, unsaved edits included, so a plan's
 * read_file and the approval box's counts see the text Apply all will
 * replace.  The path is resolved the way the window table spells it, so a
 * relative "t.c" finds the open "/home/u/proj/t.c" instead of falling back
 * to the disk copy that lacks the user's last keystrokes.
 *
 * Return: malloc'd text, or NULL when the file is neither open nor on disk.
 */
char *wpe_ai_read_scope_file(FENSTER *f, const char *path)
{
 return wpe_ai_read_scope_file_state(f, path, NULL);
}

/**
 * wpe_ai_read_scope_file_state - The same text, and a number that says which state it is.
 * @f: any window of the editor; @path: the file, as the model named it;
 * @state: receives the number (never 0), or NULL for none.
 *
 * What the user gets: a plan's read is asked about once, taken once, and
 * known by one number, the hash of the text it got.  A window's own count of
 * changes would not do: a window closed and opened again can sit at the same
 * address with the count begun anew, and other text would pass as already
 * read.  Two reads that give the same number saw the same text.
 * Return: malloc'd text, or NULL when the file is neither open nor on disk.
 */
char *wpe_ai_read_scope_file_state(FENSTER *f, const char *path, unsigned long *state)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 FENSTER *w = ws_find_window(f, full);
 char *text;
 if (w) text = ws_window_text(w);
 else   text = ws_read_file(full, 200000);
 if (state) *state = wpe_ai_loop_stamp(0,text ? text : "", text ? strlen(text) : 0);
 return text;
}

/* ===================== checkpoint ======================================== */

static int    ck_mode;                 /* 0 none, 1 git ref, 2 snapshot copies */
#define WS_CK_NONE     0
#define WS_CK_GIT      1
#define WS_CK_SNAPSHOT 2
#define WS_CK_KEPT     3               /* a review an earlier editor left: the list and the copies in its folder */
/* Whether he has seen the review of the checkpoint that is held.  Nothing takes
   the checkpoint's place before that (wpe_ai_changeset_unseen). */
static int           ck_seen;
static unsigned long ck_serial;        /* counts the checkpoints: another number is another run's */
static WpeKeptList   ck_kept;          /* the review as the folder keeps it (we_ai_kept.h) */
static int           ck_back_way;      /* what the held list undoes: 0 none, else WS_BACK_* */
#define WS_BACK_REVERTED 1             /* his revert: r brings the assistant's work back */
#define WS_BACK_BROUGHT  2             /* that in its turn: r reverts it again */
#define WS_LOOK_NONE (-1)
static int           ck_look_files = WS_LOOK_NONE;   /* how many files the last look found, or WS_LOOK_NONE */
static int           ck_look_unknown;  /* how many places the last look could not see */
static int           ck_places_said;   /* how many places it could not open the review he read last named */
static int           ck_kept_current;  /* ck_kept was made since the run last wrote: it says how the run left the files */
static int           ck_kept_unwritten;   /* the last try to put ck_kept on disk failed */
static int           ck_look_again;    /* something may have been written after that list: the next look reads the files, and the list stays */
static time_t        ck_look_since;    /* and when that may have begun */
static int           ws_look_was_cut;     /* the last look was stopped before its end (Esc, the editor's end) */
static char   ck_ref[160];
static char   ck_priv_objects[WPE_PATH_SIZE];   /* the checkpoint commit's own object folder (scratch), "" when none */
static char   ck_alt_objects[WPE_PATH_SIZE];    /* the repository's object folder: its alternate */
static char   ck_priv_index[WPE_PATH_SIZE];     /* the checkpoint's own index (scratch): what the work tree is compared with, "" when none */
static char   ck_dir[WPE_PATH_SIZE];
/* the workspace folder as it really was when the checkpoint was taken, and the
   folder itself, held open from then on; a revert trusts the folder only while
   the name still leads to the one held (a held folder cannot have its number
   given to another folder, so a folder removed and made again is not it) */
static char   ck_rdir[WPE_PATH_RESOLVED_MAX];
static WpeSeenHeld ck_root = WPE_SEEN_HELD_NONE;
static char   ck_snapdir[WPE_PATH_SIZE];
static int    ck_n;                    /* before images taken: the next image's number */
static char **ck_dirs;    static int ck_dirs_n;    /* dirs watched for new   */
/* What the checkpoint knows about each path, at the checkpoint and again when
   the review opens: the one record (we_ai_ckrec.c) that says a path was
   created, removed, moved, replaced or stayed, or that nobody can say.  In
   git mode it holds what git listed as untracked and as ignored, so a file
   that was the user's is never taken for the run's. */
static WpeCkRecord *ck_rec;
/* The checkpoint's folder below the state folder ("checkpoints/<time>": the
   before images, and the modes recorded for them), and what the assistant's
   own writes leave behind: the files whose permission bits were recorded
   before its first write to them (the list position is the record's number).
   The .bak copies those writes made are the record's (wpe_ckrec_kept): they
   are the price of a write being a Save, not the run's work, so the review
   never lists them and a revert never removes them. */
#define WS_LEAF_MAX 96
#define WS_ENGINE_MAX 96          /* the bytes of a hosted engine's name kept in its talk's record */
/* The most a conversation's file holds, and the most the reader takes: a save drops the oldest turns until the file
   is within it, so what was written is always read back. */
#define WS_SESSION_FILE_MAX 1900000
#define WS_SESSION_READ_LIMIT 2000000
/* The most one turn of a hosted talk keeps; a longer one is cut at a whole letter with a mark that says so. */
#define WS_HOSTED_TURN_MAX 65536
#define WS_HOSTED_CUT_MARK "\n[the rest of this turn is not kept: it was longer than the kept talk holds]"
static char   ck_leaf[WS_LEAF_MAX];
static char **ck_mode_paths; static int ck_mode_n, ck_mode_cap;

/** The two names a checkpoint's folder gets: a snapshot's, made at the checkpoint, and a git
    checkpoint's, made at its first before image or recorded mode.  Both hold the same things. */
enum { WS_CK_IMAGES, WS_CK_MODES_ONLY };

/**
 * ws_checkpoint_sub - The folder of a new checkpoint, below the state folder.
 * @sub/@sz: receive "checkpoints/<time>-<pid>" (with "-modes" for a git
 * checkpoint); @kind: WS_CK_IMAGES or WS_CK_MODES_ONLY.
 *
 * The process number makes the name this editor's own: two editors that start
 * a checkpoint in the same second no longer share a folder and overwrite each
 * other's before images.
 */
static void ws_checkpoint_sub(char *sub, size_t sz, int kind)
{
 long now = (long)time(NULL), pid = (long)getpid();

 if (kind == WS_CK_MODES_ONLY)
  snprintf(sub, sz, "checkpoints/%ld-%ld-modes", now, pid);
 else
  snprintf(sub, sz, "checkpoints/%ld-%ld", now, pid);
}
int wpe_ai_checkpoint_active(void) { return ck_mode != 0; }

/** wpe_ai_changeset_unseen, _seen, _stale, wpe_ai_checkpoint_serial - See we_ai.h. */
int wpe_ai_changeset_unseen(void) { return ck_mode != WS_CK_NONE && !ck_seen; }
int wpe_ai_changeset_seen(void) { return ck_mode != WS_CK_NONE && ck_seen; }

/** ws_look_stale - What the last look said is no longer how the files are. */
static void ws_look_stale(void)
{
 ck_look_files = WS_LOOK_NONE;
 ck_kept_current = 0;
 ck_look_again = 0;
}

static void ws_open_rest_over(void);

/** wpe_ai_changeset_stale - See we_ai.h. */
void wpe_ai_changeset_stale(void)
{
 ws_look_stale();
 ws_open_rest_over();
}

/** wpe_ai_changeset_look_again - See we_ai.h. */
void wpe_ai_changeset_look_again(time_t since)
{
 ck_look_files = WS_LOOK_NONE;
 ck_look_again = ck_kept_current;
 ck_look_since = since;
}
unsigned long wpe_ai_checkpoint_serial(void) { return ck_serial; }

/**
 * ws_root_forget - Let go of the workspace folder the checkpoint held.
 *
 * Called when a checkpoint is cleared and when one is refused after its folder
 * was held, so the descriptor never outlives the checkpoint that wanted it and
 * a removable or network workspace can be unmounted again.
 */
static void ws_root_forget(void)
{
 wpe_seen_release(&ck_root);
 ck_rdir[0] = '\0';
}

static void ws_sentences_forget(void);
static void ws_store_drop(void);
static void ws_hash_forget(void);
static void ws_hash_record_then(void);
static void ws_rest_refresh(const char *path);
static void ws_cut_forget(void);
static void ws_bits_forget(void);
static void ws_left_folders_forget(void);
static void ws_opened_forget(void);
static void ws_bits_note_tracked(char *const *names, int n);
static int  ws_bits_then(const char *path, mode_t *bits);
static int  ws_bits_of_his(const char *path, mode_t *bits);
static int  ws_bits_forbid_reading(const char *path);
static int  ws_bits_differ(const char *path);
static int  ws_is_just_opened(const char *path);
static int  ws_bits_name_order(const void *a, const void *b);
static int  ws_folder_is_the_runs(const char *path);
/** Whose is the file at a tracked name? */
typedef enum {
 WS_HIS_NO,           /* the run's work on the old one, or nothing speaks for him */
 WS_HIS_MAYBE,        /* its text has a date from before the run: his from another disk, or unpacked by the run */
 WS_HIS_OLDER         /* another file, made before the run */
} WsHis;
static WsHis ws_is_his_in_its_place(const char *path, int changed);
static int  ws_revert_his_stays(FENSTER *f, const char *path, const char *unshown);
static int  ws_his_goes_to_basket(FENSTER *f, const char *path, WsHis whose);
static int  ws_his_came_back(FENSTER *f, const char *path, int rc);
static void ws_visit_new_closed(const char *path, void *data);
static void ws_new_closed_forget(void);
static void ws_folders_read_back(void);
static void ws_visit_any_folder(const char *path, void *data);
/** What a walk of the workspace calls for each file, or for each folder. */
typedef void (*WsWalkVisit)(const char *path, void *data);
static int  ws_walk_tree(const char *top, WsWalkVisit visit, WsWalkVisit visit_dir, void *data);
static int  ws_bits_now(const char *path, mode_t *bits, WpeSeen *look);
static int  ws_is_out_of_reach(const char *path);
static int  ws_note_was_there(const WpeCkNote *now);
static void ws_look_for_closed(void);
static int  ws_revert_and_note(FENSTER *f, const char *path, WpeCkVerdictKind kind);
static long ws_now_ms(void);

/* The commit message `c` asks for.  It lives as long as the checkpoint, so the words a user typed
   are still there when a `c` that made no commit shows the review again. */
#define WS_COMMIT_MSG_DEFAULT "AI-assisted change"
static char ws_commit_msg[256] = WS_COMMIT_MSG_DEFAULT;

/* The checkpoint's folder below the state folder has a record of its own (we_ai_ckfolder.c): which
   editor made it and whether anything waits for the user.  ck_claimed: the record was written for
   ck_leaf; ck_settled: the review was answered (or found nothing) and no write came after it. */
static int ck_claimed, ck_settled;

/**
 * ws_ck_claim - Write the record of the checkpoint's folder, as unreviewed, once the folder is made.
 *
 * What the user gets: the folder says which editor owns it, so no other editor removes the copies of a run
 * that is still going on, and a later start can tell a finished review from one nobody answered.  A record
 * that cannot be written leaves the folder without one, and a folder without one is never removed.
 */
static void ws_ck_claim(void)
{
 ck_settled = 0;
 ck_claimed = wpe_ckf_mark(ck_leaf, WPE_CKF_UNREVIEWED) == 0;
}

/**
 * ws_kept_names_add - Add the files whose copies were made for the kept review to a list of names.
 * @names/@n: the list, malloc'd with malloc'd names, or empty.
 * Return: how many it holds now.
 */
static int ws_kept_names_add(char ***names, int n)
{
 int i, had, cap = n > 0 ? n : 0;

 if (n < 0) n = 0;
 for (i = 0, had = n; i < ck_kept.n; i++)
  if (ck_kept.file[i].image != WPE_KEPT_NO_IMAGE && !ws_list_has(*names, had, ck_kept.file[i].path))
   ws_list_push(names, &n, &cap, ws_strdup(ck_kept.file[i].path));
 return n;
}

/**
 * ws_ck_index_write - Write the list of the user's files whose copies the folder holds.
 *
 * What the user gets: the question that asks whether to drop a folder nobody answered can name the first
 * files it would remove and how many more.  A list that cannot be written leaves the question without names.
 */
static void ws_ck_index_write(void)
{
 WpeWriteOutcome wo;
 size_t need = 1, at = 0;
 char *text, **names = NULL;
 int i, n;

 if (!ck_leaf[0] || !ck_rec) return;
 n = wpe_ckrec_held_names(ck_rec, &names);       /* the record names each file once, whatever its spelling */
 n = ws_kept_names_add(&names, n);
 if (n <= 0) return;
 for (i = 0; i < n; i++) need += strlen(names[i]) + 1;
 text = malloc(need);
 if (text) {
  for (i = 0; i < n; i++) {
   size_t l = strlen(names[i]);

   memcpy(text + at, names[i], l);
   at += l;
   text[at++] = '\n';
  }
  text[at] = '\0';
  (void)ws_write_state_file(ck_leaf, WPE_CKF_INDEX, text, &wo);
  free(text);
 }
 wpe_ai_free_list(names, n);
}

/** ws_ck_set_state - Rewrite the record of the checkpoint's folder when its state is not already @settled. */
static void ws_ck_set_state(int settled)
{
 if (!ck_claimed || ck_settled == settled) return;
 if (wpe_ckf_mark(ck_leaf, settled ? WPE_CKF_SETTLED : WPE_CKF_UNREVIEWED) == 0) {
  ck_settled = settled;
  return;
 }
 if (!settled) {          /* "unreviewed" could not be written: the record is gone and the folder stays as it is */
  ck_claimed = 0;
  ck_settled = 0;
 }
}

static void ws_open_end(void);

/* The names of the new files a commit's line made known to git, in the checkpoint's folder until it is settled. */
#define WS_ADDED_LEAF "added"

static int ws_open_path(const char *leaf, char *out, size_t n);

/**
 * ws_added_waits - Are there still new files of a killed commit marked in the index, for this kept review to unmark?
 *
 * What the user gets: the list of their names is in the review's folder, so an answer given while git holds the index
 * removes neither: the next start takes the marks back and offers what is left.
 */
static int ws_added_waits(void)
{
 char path[WPE_PATH_SIZE];

 return ck_mode == WS_CK_KEPT && ws_open_path(WS_ADDED_LEAF, path, sizeof path) == 0 && access(path, F_OK) == 0;
}

static int ws_review_unsettled(FENSTER *f);
static int ws_cut_unread(void);

/**
 * ws_review_must_stay - Is something of this review still owed to him, so that its list and its old texts stay?
 *
 * What the user gets: an answer, a quit and the next start give the old texts up only when this says no.  A run
 * that was cut off and that nobody could read yet is owed whole.
 */
static int ws_review_must_stay(void)
{
 return ws_cut_unread() || ws_added_waits() || ws_review_unsettled(NULL) > 0;
}

/** ws_ck_settle - The review was answered, or found nothing to answer: the copies serve nothing more. */
static void ws_ck_settle(void)
{
 if (ws_review_must_stay()) {
  ws_ck_set_state(0);
  return;
 }
 ws_ck_set_state(1);
 ws_open_end();
}

/** ws_ck_unsettle - Something was written after the review: the folder waits for the user again. */
static void ws_ck_unsettle(void)
{
 ws_look_stale();
 ws_ck_set_state(0);
}

/**
 * wpe_ai_checkpoint_end - Finish the checkpoint's folder: remove it when nothing waits for the user.
 *
 * What the user gets: the copies of their files do not pile up.  A checkpoint whose review was answered
 * leaves no folder behind; one with changes nobody reviewed stays, and the next start names it.  Called when
 * a new checkpoint begins and when the editor ends.
 */
void wpe_ai_checkpoint_end(void)
{
 if (ck_claimed && ck_settled) (void)wpe_ckf_drop(ck_leaf);
 ck_claimed = 0;
 ck_settled = 0;
}

/** ws_ck_abandon - A checkpoint that was not taken, or was stopped before the run: its folder holds nothing to review. */
static void ws_ck_abandon(void)
{
 ws_ck_settle();
 wpe_ai_checkpoint_end();
}

/** wpe_ai_checkpoint_folders_sweep - See we_ai.h. */
void wpe_ai_checkpoint_folders_sweep(void)
{
 wpe_ckf_sweep(time(NULL));
}

static void ws_answered_forget(void);
static void ws_back_forget(void);

static void ck_clear(void)
{
 WPE_FMT_SHOWN(ws_commit_msg, "%s", WS_COMMIT_MSG_DEFAULT);
 wpe_ckrec_free(ck_rec);
 ck_rec = NULL;
 ws_sentences_forget();
 ws_answered_forget();
 ws_back_forget();
 ws_hash_forget();
 ws_store_drop();
 ws_cut_forget();
 ws_bits_forget();
 ws_left_folders_forget();
 ws_opened_forget();
 wpe_ai_free_list(ck_dirs, ck_dirs_n);
 wpe_ai_free_list(ck_mode_paths, ck_mode_n);
 ck_mode_paths = NULL; ck_mode_n = ck_mode_cap = 0;
 wpe_kept_free(&ck_kept);
 ck_seen = 0;
 ck_look_unknown = 0;
 ws_look_stale();
 ck_leaf[0] = '\0';
 ck_n = 0;
 ck_dirs = NULL; ck_dirs_n = 0;
 ck_mode = 0; ck_ref[0] = '\0'; ck_priv_objects[0] = '\0'; ck_alt_objects[0] = '\0'; ck_priv_index[0] = '\0';
 wpe_contain_root_set(NULL);
 ws_root_forget();
}

/**
 * ws_root_unchanged - Is the workspace folder still the one the checkpoint saw?
 *
 * What the user gets: if a command moved the workspace folder aside and put a
 * link to another place under its name, the review lists nothing from that
 * place and a revert writes and removes nothing there.  The folder is judged
 * by its resolved name against the folder the checkpoint holds open, so a
 * workspace opened through a link keeps working: the link was followed once,
 * at the checkpoint, and only the real folder is compared afterwards.  A link
 * put at the resolved name, or a different folder under it, is not the held
 * one, even when the folder was removed and made again and the file system
 * handed its old number to the new one: while the descriptor is open the
 * number cannot be given back.
 * Return: 1 while it is the same folder, 0 when it was replaced or is gone.
 */
static int ws_root_unchanged(void)
{
 if (!ck_rdir[0]) return 0;
 return wpe_seen_held_is(&ck_root, ck_rdir);
}

static void ws_strip_slash(char *d);

/**
 * ws_trace_line - Hand the record's trace lines to the run's trace.
 * @line: one line of the walk's own words.
 */
static void ws_trace_line(const char *line)
{
 wpe_ai_trace("%s", line);
}

/**
 * ws_before_enter - The test seam of the walk: a test may swap a folder here.
 *
 * Does nothing unless the test names the hook, so a real run is not changed.
 */
static void ws_before_enter(void)
{
 wpe_ai_test_swap_at(WS_TEST_SWAP_BEFORE_ENTER);
}

/** The record's pane lines for one side's notes, and how many are said before "and n more". */
static int ws_notes_shown(int total)
{
 return total > WPE_CK_NOTES_SHOWN ? WPE_CK_NOTES_SHOWN : total;
}

/**
 * ws_say_notes - Tell the user every place that was not reached, and why.
 * @f: any window of the editor; @side: the checkpoint or the review;
 * @stage: "checkpoint" or "changeset", the first word of each trace line.
 *
 * What the user gets: a folder that could not be read, a bound that stopped the
 * walk, a replaced workspace, a git that did not answer, are each one
 * sentence in the pane, and a line in the trace.  The pane shows the first
 * few; the others are counted, and every one is in the trace.
 * Return: how many places there are.
 */
static int ws_say_notes(FENSTER *f, WpeCkSide side, const char *stage)
{
 const WpeCkNote *notes;
 char line[WPE_CK_SENTENCE_MAX];
 int total = wpe_ckrec_notes(ck_rec, side, &notes), shown = ws_notes_shown(total), i;
 for (i = 0; i < total; i++) {
  wpe_ckrec_note_trace(line, sizeof line, &notes[i], stage);
  wpe_ai_trace("%s", line);
  if (i >= shown) continue;
  wpe_ckrec_note_sentence(line, sizeof line, &notes[i]);
  wpe_ai_pane_error(f, line);
 }
 if (total > shown) {
  wpe_ckrec_more_notes(line, sizeof line, total - shown);
  wpe_ai_pane_error(f, line);
 }
 return total;
}

/* The pane sentences of the files the run moved, replaced or removed that r
   leaves alone or cannot put back, kept while the review's rows are built and
   said once after them. */
static char **ws_sentences;
static int    ws_sentences_n, ws_sentences_cap;

/** ws_sentences_forget - Let go of the sentences of the last review. */
static void ws_sentences_forget(void)
{
 wpe_ai_free_list(ws_sentences, ws_sentences_n);
 ws_sentences = NULL;
 ws_sentences_n = ws_sentences_cap = 0;
}

/**
 * ws_keep_sentence - Keep the sentence the pane says for one verdict, if it has one.
 * @v: the verdict.
 */
static void ws_keep_sentence(const WpeCkVerdict *v)
{
 char line[WPE_CK_SENTENCE_MAX];
 if (wpe_ckrec_sentence(line, sizeof line, v) <= 0) return;
 ws_list_push(&ws_sentences, &ws_sentences_n, &ws_sentences_cap, ws_strdup(line));
}

/**
 * ws_say_sentences - Say the kept sentences in the pane: the first few, and a count.
 * @f: any window of the editor.
 *
 * Every sentence is in the trace, so a run that moved a hundred files does
 * not fill the pane and nothing is lost.
 */
static void ws_say_sentences(FENSTER *f)
{
 char line[WPE_CK_SENTENCE_MAX];
 int shown = ws_notes_shown(ws_sentences_n), i;
 for (i = 0; i < ws_sentences_n; i++) {
  wpe_ai_trace("changeset %s", ws_sentences[i]);
  if (i < shown) wpe_ai_pane_error(f, ws_sentences[i]);
 }
 if (ws_sentences_n > shown) {
  wpe_ckrec_more_sentences(line, sizeof line, ws_sentences_n - shown);
  wpe_ai_pane_error(f, line);
 }
}

/**
 * ws_new_record - Make the record of a checkpoint.
 *
 * The walk's bound, its trace and its test seam are the editor's.  The
 * editor's own folders are the owner's (ws_name_own_places), not the record's.
 */
static WpeCkRecord *ws_new_record(void)
{
 WpeCkAsk ask;
 memset(&ask, 0, sizeof ask);
 ask.bound = WPE_CK_WALK_MAX;
 ask.trace = ws_trace_line;
 ask.before_enter = ws_before_enter;
 return wpe_ckrec_new(&ask);
}

/**
 * ws_name_own_place - Tell the owner of the editor's own names about one folder of the editor's.
 * @kind: which folder; @how: WPE_OWN_MAKE to make it when missing, WPE_OWN_LOOK to leave it.
 *
 * A folder the editor cannot name (no home, a refusal) is not a place: the
 * review then shows more, never less.
 */
static void ws_name_own_place(WpeOwnKind kind, WpeOwnHow how)
{
 WpeOwnDir own;
 WpeWriteOutcome o;

 if (wpe_own_dir(kind, NULL, how, &own, &o) == 0) wpe_own_place(own.path);
}

/** ws_name_wastebasket - The wastebasket is no part of a project that is the home folder: no review lists it.  One that is not there is not made. */
static void ws_name_wastebasket(void)
{
 char home[WPE_PATH_SIZE], path[WPE_PATH_SIZE];

 if (wpe_user_home(home, sizeof home) == 0 && wpe_path_join(path, sizeof path, home, WPE_FILEOP_WASTEBASKET) == 0) wpe_own_place(path);
}

/**
 * ws_name_own_places - Name the folders the editor keeps its own files in, once per run.
 *
 * What the user gets: the session files, the checkpoint's copies, the records
 * of running commands and the run folder are never listed as the run's
 * changes, in a git workspace or a plain one, contained or not, even when the
 * workspace holds those folders (a HOME or a TMPDIR inside it).  The state
 * folder is made now when missing, because the checkpoint puts its copies
 * there; the run folder is made when the editor starts and only looked at.
 * The configuration folder is not named: its files are the user's own text,
 * and a change of them is a row.  Called straight after wpe_own_begin, before
 * either side of the record is filled.
 */
static void ws_name_own_places(void)
{
 ws_name_own_place(WPE_OWN_STATE, WPE_OWN_MAKE);
 ws_name_own_place(WPE_OWN_RUN, WPE_OWN_LOOK);
 ws_name_wastebasket();
}

/**
 * ws_own_run_begin - Start the editor's own names for a run, whatever workspace the run has.
 * @workspace: the workspace folder, or NULL when the system cannot hold it.
 *
 * What the user gets: the editor's own folders are told apart from the run's
 * changes (and a write into them is asked about) even when the checkpoint is
 * then refused, for example for a workspace path the system cannot hold.  The
 * previous run's names are always forgotten first.
 */
static void ws_own_run_begin(const char *workspace)
{
 wpe_own_begin(workspace);         /* the names the editor makes in this run are its own; a repository's .git only at the workspace */
 ws_name_own_places();             /* and the folders it keeps its files in, wherever they lie */
}

/**
 * ws_record_side - Fill one side of the record from every watched folder.
 * @side: the checkpoint or the review.
 *
 * What the user gets: the checkpoint and the review look at the workspace the
 * same way.  A workspace folder replaced since the checkpoint is not walked
 * at all, because whatever its name leads to now is not the run's work, and
 * the record says so instead of listing nothing.
 */
static void ws_record_side(WpeCkSide side)
{
 int k;
 if (side == WPE_CK_NOW) {
  wpe_ckrec_now_begin(ck_rec);
  if (!ws_root_unchanged()) {
   wpe_ckrec_unreached(ck_rec, WPE_CK_NOW, WPE_CK_WHY_ROOT_REPLACED, ck_dir, NULL);
   return;
  }
 }
 for (k = 0; k < ck_dirs_n; k++) wpe_ckrec_walk(ck_rec, side, ck_dirs[k]);
}

/* Drop trailing slashes so the same directory always has ONE spelling (the
 * root may arrive as ".../dir/" while a file's dirname is ".../dir"). */
static void ws_strip_slash(char *d)
{
 size_t l = strlen(d);
 while (l > 1 && d[l - 1] == '/') d[--l] = '\0';
}

/* Is `dir` the root or somewhere below it? */
static int ws_dir_under_root(const char *dir)
{
 size_t l = strlen(ck_dir);
 if (strncmp(dir, ck_dir, l) != 0) return 0;
 return dir[l] == '\0' || dir[l] == '/';
}

/* The directories to watch for NEW files: the root, walked as deep as it goes,
   plus the directory of every scope file that lives outside it. */
static void ws_watch_dirs(char **scope, int nscope)
{
 int i, cap = 0;
 wpe_ai_free_list(ck_dirs, ck_dirs_n);
 ck_dirs = NULL; ck_dirs_n = 0;
 ws_list_push(&ck_dirs, &ck_dirs_n, &cap, ws_strdup(ck_dir));
 for (i = 0; i < nscope; i++) {
  const char *sl = strrchr(scope[i], '/');
  char *d;
  if (!sl) continue;
  d = ws_strdup(scope[i]);
  d[sl - scope[i]] = '\0';
  if (!d[0]) { free(d); d = ws_strdup("/"); }
  ws_strip_slash(d);
  if (!ws_dir_under_root(d) && !ws_list_has(ck_dirs, ck_dirs_n, d))
   ws_list_push(&ck_dirs, &ck_dirs_n, &cap, d);
  else free(d);
 }
}

/* The most a git file list may hold, in bytes (16 MB: some 200,000 names). */
#define WS_GIT_LIST_MAX 16000000L
/* What wpe_ai_shell_quote needs beyond the quoted text itself: room it keeps
   free for the last escape, the closing quote and the terminating NUL. */
#define WS_QUOTE_SLACK WPE_AI_QUOTE_SLACK
/* The room a path needs once quoted for the shell (we_ai.h). */
#define WS_QUOTED_PATH_SIZE WPE_AI_QUOTED_PATH_SIZE
/* A command that names two such paths, with the words around them. */
#define WS_COMMAND_WORDS_ROOM 256
#define WS_TWO_PATHS_COMMAND_SIZE (2 * WS_QUOTED_PATH_SIZE + WS_COMMAND_WORDS_ROOM)
/* The checkpoint's ref, a colon, "./" and a path: the name git is asked for
   one file of the checkpoint by.  A path that does not fit is refused. */
#define WS_REF_SPEC_SIZE (sizeof ck_ref + WPE_PATH_SIZE + 4)

/**
 * ws_quote_whole - Shell-quote a path only when all of it fits.
 * @dst/@sz: the quoted result; @src: the path.
 *
 * wpe_ai_shell_quote stops at the end of its buffer and still closes the
 * quote, which turns a long name into a shorter one: a removal would then hit
 * whatever file has that shorter name.  Every command that removes or
 * restores a file builds its paths here, so a name that does not fit is
 * refused instead of cut.
 * Return: 0 with @dst holding all of @src, -1 when it would not fit.
 */
static int ws_quote_whole(char *dst, size_t sz, const char *src)
{
 size_t need = 2;
 const char *p;
 for (p = src; *p; p++) need += (*p == '\'') ? 4 : 1;
 if (need + WS_QUOTE_SLACK > sz) return -1;
 wpe_ai_shell_quote(dst, sz, src);
 return 0;
}

/**
 * wpe_ai_shell_quote_whole - Shell-quote one argument, or refuse when it is too long.
 * @dst/@sz: the quoted result; @src: the argument as the user knows it.
 *
 * For a command the user reads and the shell runs, such as the Build & fix
 * line: a name that does not fit is refused, never cut to a shorter name.
 * Return: 0 with @dst holding all of @src, -1 when it would not fit.
 */
int wpe_ai_shell_quote_whole(char *dst, size_t sz, const char *src)
{
 return ws_quote_whole(dst, sz, src);
}

/* A command built here is written with WPE_FMT_WHOLE and run only when all of
   it fits: a command cut short can still be a valid one that does something
   else (the tail of "-- 'name' 2>&1" cut to "-- 'name' 2" removes a file
   called 2), so every caller runs nothing when the write is refused. */

/**
 * ws_rel_stays_inside - Is a workspace-relative path really below the workspace?
 * @rel: a path as git prints it for the workspace folder.
 *
 * A path that is empty, absolute or climbs out with ".." is not a file of the
 * workspace, so nothing built from it may be listed or removed.
 * Return: 1 when it names something under the workspace, 0 otherwise.
 */
static int ws_rel_stays_inside(const char *rel)
{
 const char *p = rel;
 if (!rel || !*rel || *rel == '/') return 0;
 while (*p) {
  const char *e = strchr(p, '/');
  size_t l = e ? (size_t)(e - p) : strlen(p);
  if (l == 2 && p[0] == '.' && p[1] == '.') return 0;
  if (!e) break;
  p = e + 1;
 }
 return 1;
}

/**
 * ws_join_workspace - The one place a workspace-relative path becomes a full path.
 * @rel: the path git printed from inside the workspace; @out/@sz: the result.
 *
 * Every file the review lists in git mode is named through here, so a path
 * that would land outside the workspace is dropped before it can be shown to
 * the user or handed to a revert.
 * Return: 0 with @out filled, -1 when @rel leaves the workspace or does not fit.
 */
static int ws_join_workspace(const char *rel, char *out, size_t sz)
{
 if (!ws_rel_stays_inside(rel)) return -1;
 if (wpe_fmt_whole(out, sz, "%s/%s", ck_dir, rel) != WPE_FMT_OK) return -1;
 return 0;
}

/**
 * ws_workspace_rel - The part of a full path below the workspace, or NULL.
 * @path: a full path as a review row holds it.
 *
 * The reverse of ws_join_workspace: a revert acts on what this returns, so a
 * row that somehow names a place outside the workspace cannot reach it.
 */
static const char *ws_workspace_rel(const char *path)
{
 size_t dl = strlen(ck_dir);
 if (strncmp(path, ck_dir, dl) != 0 || path[dl] != '/') return NULL;
 if (!ws_rel_stays_inside(path + dl + 1)) return NULL;
 return path + dl + 1;
}

/**
 * ws_parse_nul_list - Split a NUL-terminated name list into full workspace paths.
 * @buf/@len: the bytes git wrote with -z; @l/@n: receives the paths.
 *
 * A name with a newline or leading blanks arrives whole, because only a NUL
 * ends a name.  A name that would leave the workspace is skipped.
 */
static void ws_parse_nul_list(const char *buf, size_t len, char ***l, int *n)
{
 size_t i = 0;
 int cap = 0;
 while (i < len) {
  const char *name = buf + i;
  size_t nl = strnlen(name, len - i);
  char full[WPE_PATH_SIZE];
  if (nl && ws_join_workspace(name, full, sizeof full) == 0)
   ws_list_push(l, n, &cap, ws_strdup(full));
  i += nl + 1;
 }
}

/* ---- the room of a start of the editor's git ----------------------------------------------

   Every start of the editor's git runs in a room of its own (we_contain.h): the editor
   writes what the line reads into the room's `in/`, the line writes its answers into the
   room's `out/`, the editor reads the answers when the start is over, and the room is dropped.
   A line names the two folders by the variables below, so no line holds a path of a room and
   nothing a start wrote is found again by a later start.  The checkpoint's room is the one that
   is kept: it is sealed into a store, and later reads are shown its objects and index read-only. */
#define WS_ROOM_IN_VAR   "WS_IN"
#define WS_ROOM_OUT_VAR  "WS_OUT"
#define WS_ROOM_STAGE_VAR "WS_STAGE"  /* the `in/` of the held stage a commit line reads */
#define WS_STAGE_TREE         "tree"       /* the stage's files, laid out as the repository's top */
#define WS_STAGE_LIST_LEAF    "list"
#define WS_STAGE_GONE_LEAF    "gone"
#define WS_STAGE_LIST_LIT     "list.lit"
#define WS_STAGE_GONE_LIT     "gone.lit"
#define WS_STAGE_ADD_LIT      "add.lit"    /* the listed paths that are not removals, for the hooks' own `git add` */
#define WS_STAGE_LIST_TOP     "list.top"   /* the commit with the hooks on his own files: `:(top,literal)` names, no folder
                                              that a listed file now lies below */
#define WS_STAGE_MSG_LEAF     "msg"
#define WS_ROOM_OBJECTS  "obj"      /* where a read's own git writes an object, in its `out/` */
#define WS_GIT_ROOM_REFUSED 127     /* the status of a start that could not be made: no room, no line */
#define WS_STORE_DAMAGED     97     /* the status of a restore line whose stored bytes are not their name's */
#define WS_STORE_NO_PATH     98     /* the status of a restore line whose commit has no such path */
#define WS_STORE_IN_SUBMODULE 96    /* the status of a restore line whose path lies inside a submodule */
/* The test seam store-flip (we_testseam.h) flips one stored byte before it is checked. */

/** One file the editor writes into `in/` of the room before the start. */
typedef struct { const char *leaf; const char *bytes; size_t len; } WsRoomInput;

/** One file the editor reads from `out/` after a start that succeeded, before its room goes:
    through @ask, or whole up to @whole_max bytes and refused (never cut) when larger. */
typedef struct { const char *leaf; const WpeReadAsk *ask; size_t whole_max; char *text; size_t len; } WsRoomAnswer;

/** What a start needs of its room besides its line. */
typedef struct {
 const WsRoomInput *in; size_t nin;      /* files for `in/` */
 const char *const *in_folders;          /* empty folders of `in/`, NULL-ended, or NULL */
 const char *const *out_folders;         /* empty folders of `out/` for the line to fill, NULL-ended, or NULL */
 WsRoomAnswer *ans; size_t nans;         /* files of `out/` read back */
 WpeContainRoom *keep;                   /* the checkpoint's: sealed into this store, not dropped */
 const WpeContainRoom *held;             /* the commit's stage: shown read-only, named by $WS_STAGE, or NULL */
 int cut_too;                            /* read `ans` also when the start did not end well: the caller tells what is whole */
} WsGitRoom;

/** The checkpoint's store: what its objects and its index were written into, shown read-only to the reads after it. */
static WpeContainRoom ws_store;

#define WS_ANSWER_LEAF  "answer"    /* the file of `out/` a line writes its one answer to */
#define WS_OUT_ANSWER   "\"$" WS_ROOM_OUT_VAR "/" WS_ANSWER_LEAF "\""

/** ws_git_answer_use - A room use that reads back the one file, `answer`, of @ask's bound. */
static void ws_git_answer_use(WsGitRoom *use, WsRoomAnswer *ans, const WpeReadAsk *ask)
{
 memset(use, 0, sizeof *use);
 memset(ans, 0, sizeof *ans);
 ans->leaf = WS_ANSWER_LEAF;
 ans->ask = ask;
 use->ans = ans;
 use->nans = 1;
}

/**
 * ws_store_drop - Remove the checkpoint's store.
 *
 * Called when a new checkpoint starts and when the review of a run is over: nothing of a
 * run's objects or index is kept past it.
 */
static void ws_store_drop(void)
{
 wpe_contain_room_drop(&ws_store);
 memset(&ws_store, 0, sizeof ws_store);
}

/* ---- the one builder of every shell line that runs git ----------------------------------

   A template names git with WS_GIT_WORD; ws_git_fmt puts the editor's pinned
   git (we_contain.c: found outside every folder a command can write, kept by
   device and inode) in its place, quoted; ws_git_run is the one caller of the
   capture functions, so no editor git is found along a PATH. */
#define WS_GIT_WORD "@git@"
/* In a sandbox the git is found along the PATH the sandbox is given, which
   holds no folder a command can write (we_contain.c) and shows the others
   read-only: a git kept in a folder the sandbox does not show (a home) is
   seen there as the farm of programs the PATH holds.  The one run on the host
   (the user's own config files) names the pinned absolute path itself. */
#define WS_GIT_HOST_WORD "@git-host@"
#define WS_GIT_SANDBOX_NAME "git"
#define WS_GIT_TEMPLATE_MAX 3200
/* A git line that names @paths paths (each a path of up to WPE_PATH_SIZE
   bytes once quoted): the words of the line plus room for the paths.  A line
   that does not fit (a long name full of quotes) is refused by ws_git_fmt,
   never run cut. */
#define WS_GIT_COMMAND_SIZE(paths) (WS_GIT_TEMPLATE_MAX + (paths) * WPE_PATH_SIZE)
#define WS_GIT_KIND_READ        0   /* the review's reads and the checkpoint */
#define WS_GIT_KIND_COMMIT      1   /* the user's stage and commit, from the review */
#define WS_GIT_KIND_FACTS_REPO  2   /* what the repository's git reads and runs */
#define WS_GIT_KIND_FACTS_USER  3   /* the user's own config files, asked on the host */
#define WS_GIT_KIND_CHECKPOINT  4   /* the checkpoint: the read view, before its commit exists */
#define WS_GIT_KIND_PLAIN       5   /* a read of the repository itself: no private index or objects are told to git */

/** ws_git_say_missing - Say once that there is no git the editor may run. */
static void ws_git_say_missing(void)
{
 static int said;

 if (said) return;
 said = 1;
 wpe_ai_trace("%s", WPE_CONTAIN_NO_GIT_LINE);
}

/**
 * ws_git_expand - Copy a template, replacing each WS_GIT_WORD with the pinned git.
 * @out/@n: the expanded template, its percent signs kept for the formatter.
 * Return: 0, or -1 when there is no git the editor may run or the text does not fit.
 */
static int ws_git_expand(char *out, size_t n, const char *tpl)
{
 char program[WPE_PATH_SIZE], quoted[WS_QUOTED_PATH_SIZE];
 size_t used = 0, host = strlen(WS_GIT_HOST_WORD), word = strlen(WS_GIT_WORD);

 /* A git must exist outside every folder a command can write, and be the
    one found first (device and inode kept): checked for every line. */
 if (wpe_contain_git_program(program, sizeof program) != 0) { ws_git_say_missing(); return -1; }
 if (wpe_ai_shell_quote_whole(quoted, sizeof quoted, program) != 0) return -1;
 if (strchr(quoted, '%')) return -1;      /* a program path the formatter would read as a conversion is refused */
 while (*tpl) {
  const char *piece = NULL;
  size_t skip = 0, take = 1;

  if (strncmp(tpl, WS_GIT_HOST_WORD, host) == 0) { piece = quoted; skip = host; }
  else if (strncmp(tpl, WS_GIT_WORD, word) == 0) { piece = WS_GIT_SANDBOX_NAME; skip = word; }
  if (piece) take = strlen(piece);
  if (used + take + 1 > n) return -1;
  if (piece) { memcpy(out + used, piece, take); tpl += skip; }
  else out[used] = *tpl++;
  used += take;
 }
 out[used] = '\0';
 return 0;
}

/**
 * ws_git_fmt - Build one shell line that runs the editor's git.
 * @cmd/@n: the line; @tpl: a printf template that names git with WS_GIT_WORD.
 * Return: WPE_FMT_OK, or another value when it did not fit or there is no git.
 *
 * What the user gets: the checkpoint, the review, the restore and the commit
 * all run the one git the editor trusts, whatever a command left on the PATH.
 */
static int ws_git_fmt(char *cmd, size_t n, const char *tpl, ...) WPE_FMT_PRINTF(3, 4) WPE_FMT_MUST_READ;
static int ws_git_fmt(char *cmd, size_t n, const char *tpl, ...)
{
 char expanded[WS_GIT_TEMPLATE_MAX + WPE_PATH_SIZE];
 va_list ap;
 int rc;

 if (ws_git_expand(expanded, sizeof expanded, tpl) != 0) { cmd[0] = '\0'; return WPE_FMT_FAILED; }
 va_start(ap, tpl);
 rc = wpe_fmt_vwhole(cmd, n, expanded, ap);
 va_end(ap);
 return rc;
}

/**
 * ws_git_room_prepare - Put into a start's room what its line reads.
 * @room: the START room; @use: its inputs and folders (may be NULL); @with_store: a read of the checkpoint.
 * Return: 0, or -1 when something could not be made.
 */
static int ws_git_room_prepare(WpeContainRoom *room, const WsGitRoom *use, int with_store)
{
 size_t i;

 if (with_store && wpe_contain_room_out_folder(room, WS_ROOM_OBJECTS) != 0)
  return -1;
 for (i = 0; use && i < use->nin; i++)
  if (wpe_contain_room_write_in(room, use->in[i].leaf, use->in[i].bytes, use->in[i].len) != 0)
   return -1;
 for (i = 0; use && use->in_folders && use->in_folders[i]; i++)
  if (wpe_contain_room_in_folder(room, use->in_folders[i]) != 0)
   return -1;
 for (i = 0; use && use->out_folders && use->out_folders[i]; i++)
  if (wpe_contain_room_out_folder(room, use->out_folders[i]) != 0)
   return -1;
 return 0;
}

/**
 * ws_git_store_exports - The words a read of the checkpoint is given: where it writes an object, where it finds the
 * checkpoint's objects and the repository's, and which index it compares with.
 * @out/@n: receive them.  Return: 0, or -1 when they do not fit.
 */
static int ws_git_store_exports(char *out, size_t n)
{
 char alt[2 * WPE_PATH_SIZE + 2], qa[WS_QUOTED_PATH_SIZE], qi[WS_QUOTED_PATH_SIZE];

 if (WPE_FMT_WHOLE(alt, "%s:%s", ck_priv_objects, ck_alt_objects) != WPE_FMT_OK ||
     wpe_ai_shell_quote_whole(qa, sizeof qa, alt) != 0 || wpe_ai_shell_quote_whole(qi, sizeof qi, ck_priv_index) != 0)
  return -1;
 return wpe_fmt_whole(out, n, "export GIT_OBJECT_DIRECTORY=\"$" WS_ROOM_OUT_VAR "/" WS_ROOM_OBJECTS "\" "
                      "GIT_ALTERNATE_OBJECT_DIRECTORIES=%s GIT_INDEX_FILE=%s; ", qa, qi) == WPE_FMT_OK ? 0 : -1;
}

/**
 * ws_git_line_make - The line a start runs: the room's two variables, a read's exports, then @cmd.
 * @room: the START room; @cmd: the line built by ws_git_fmt; @with_store: a read of the checkpoint.
 * Return: the malloc'd line, or NULL.
 */
static char *ws_git_line_make(const WpeContainRoom *room, const WpeContainRoom *held, const char *cmd, int with_store)
{
 char in[WPE_PATH_SIZE], out[WPE_PATH_SIZE], qi[WS_QUOTED_PATH_SIZE], qo[WS_QUOTED_PATH_SIZE];
 char stage[WPE_PATH_SIZE], qs[WS_QUOTED_PATH_SIZE], stage_export[WS_QUOTED_PATH_SIZE + 32] = "";
 char exports[4 * WPE_PATH_SIZE] = "";
 size_t cap = strlen(cmd) + sizeof exports + 3 * WS_QUOTED_PATH_SIZE + 128;
 char *line;

 if (wpe_contain_room_in(room, "", in, sizeof in) != 0 || wpe_contain_room_out(room, "", out, sizeof out) != 0 ||
     wpe_ai_shell_quote_whole(qi, sizeof qi, in) != 0 || wpe_ai_shell_quote_whole(qo, sizeof qo, out) != 0 ||
     (with_store && ws_git_store_exports(exports, sizeof exports) != 0))
  return NULL;
 if (held && (wpe_contain_room_in(held, "", stage, sizeof stage) != 0 || wpe_ai_shell_quote_whole(qs, sizeof qs, stage) != 0 ||
              WPE_FMT_WHOLE(stage_export, " " WS_ROOM_STAGE_VAR "=%s", qs) != WPE_FMT_OK))
  return NULL;
 line = malloc(cap);
 if (!line)
  return NULL;
 if (wpe_fmt_whole(line, cap, "export " WS_ROOM_IN_VAR "=%s " WS_ROOM_OUT_VAR "=%s%s; %s%s", qi, qo, stage_export, exports, cmd) != WPE_FMT_OK) {
  free(line);
  return NULL;
 }
 return line;
}

/** ws_git_start - Start the line as its kind says, and wait for it. */
static char *ws_git_start(const char *line, int *status, int kind, int signing)
{
 if (kind == WS_GIT_KIND_COMMIT)
  return wpe_ai_run_capture_git_commit_status(line, status, signing);
 if (kind == WS_GIT_KIND_FACTS_REPO)
  return wpe_ai_run_capture_git_facts_status(line, status, 0);
 if (kind == WS_GIT_KIND_FACTS_USER)
  return wpe_ai_run_capture_git_facts_status(line, status, 1);
 return wpe_ai_run_capture_git_status(line, status);
}

/**
 * ws_git_room_finish - A start is over and reaped: read its answers, then drop its room or keep it as the store.
 * @room: the START room; @use: what to read and keep (may be NULL); @answers_whole: the run ended by itself and
 * its answers are whole (a git line passes "its status is 0", the hooks "ended by itself, whatever the status":
 * their raw difference is wanted after a refusal; after a timeout or an Esc nothing is read).
 */
static void ws_git_room_finish(WpeContainRoom *room, WsGitRoom *use, int answers_whole)
{
 WpeReadOutcome ro;
 char path[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; use && answers_whole && i < use->nans; i++) {
  WsRoomAnswer *a = &use->ans[i];

  if (wpe_contain_room_out(room, a->leaf, path, sizeof path) != 0)
   continue;
  if (a->whole_max)
   a->text = wpe_path_read_judged(path, a->whole_max, WPE_READ_WHOLE_OR_REFUSE, &a->len, &ro);
  else
   a->text = wpe_read_text(path, a->ask, &a->len, &ro);
 }
 if (use && use->keep && answers_whole) {
  *use->keep = *room;
  if (wpe_contain_room_seal(use->keep) == 0)
   return;
  wpe_contain_room_drop(use->keep);
  memset(use->keep, 0, sizeof *use->keep);
  return;
 }
 wpe_contain_room_drop(room);
}

/* ---- the owner of every question put to the editor's git ------------------------------------
   A question is a line of the editor's git that ends with an exit number the editor reads, and
   only here:

     0  yes (a list, a value or an action: it was answered or done)
     1  no
     3  git ran and gave neither (a fatal error, a folder that is not there): the line says it itself
     69 the sandbox that holds git could not hold or begin the start; the capture owner sets it, never a line

   Every other number (126, 127, 128 and above, a line's own named exit) is "not answered".  A start
   that was refused or not answered prints nothing, and "nothing" is a legal answer of a question
   that is read from words, so no question is read from the words of its output: the line computes
   its answer in the shell and the editor reads its exit number through ws_git_reply_of.  The names
   and numbers of the questions are written once, in WS_GIT_QUESTIONS; tests/git_questions.py holds
   the same numbers, and the test seam addresses a question by its number. */
#define WS_GIT_EXIT_NEITHER 3   /* git ran and gave neither answer: the line's own exit, and the seam's "not answered" */

/** The one place a question is named.  X(id, number, name): the numbers are never reused. */
#define WS_GIT_QUESTIONS(X) \
 X(INSIDE,        1,  "inside") \
 X(IGNORED,       2,  "ignored") \
 X(TRACKED,       3,  "tracked") \
 X(UNTRACKED,     4,  "untracked") \
 X(IGNORED_LIST,  5,  "ignored-list") \
 X(UNBORN,        6,  "unborn") \
 X(CHECKPOINT,    7,  "checkpoint") \
 X(EDIT_LIST,     8,  "edit-list") \
 X(DIFF,          9,  "diff") \
 X(HASH,          10, "hash") \
 X(FILTER,        11, "filter") \
 X(LINK,          12, "link") \
 X(SHOW,          13, "show") \
 X(SIGNING,       14, "signing") \
 X(WHERE,         15, "where") \
 X(CLEAN,         16, "clean") \
 X(REF,           17, "ref") \
 X(STAGE_IGNORED, 18, "stage-ignored") \
 X(COMMIT,        19, "commit") \
 X(FACTS,         20, "facts") \
 X(MARKS,         21, "marks") \
 X(TOOL_IGNORED,  22, "tool-ignored") \
 X(KEPT_TEXTS,    23, "kept-texts") \
 X(TAKE_UP,       24, "take-up") \
 X(REST,          25, "rest")

#define WS_GITQ_ENUM_ROW(id, number, name) WS_GITQ_##id,
/** What a start of the editor's git asks. */
typedef enum { WS_GIT_QUESTIONS(WS_GITQ_ENUM_ROW) WS_GITQ_COUNT } WsGitQ;

#define WS_GITQ_NUMBER_ROW(id, number, name) number,
#define WS_GITQ_NAME_ROW(id, number, name) name,
static const int ws_gitq_number[WS_GITQ_COUNT] = { WS_GIT_QUESTIONS(WS_GITQ_NUMBER_ROW) };
static const char *const ws_gitq_name[WS_GITQ_COUNT] = { WS_GIT_QUESTIONS(WS_GITQ_NAME_ROW) };

/** What a question got: an answer (YES or NO), or a reason it got none. */
typedef enum {
 WS_GIT_YES,         /* the line ended 0: yes, or "answered" for a list, a value or an action */
 WS_GIT_NO,          /* the line ended 1 */
 WS_GIT_REFUSED,     /* the sandbox that holds git could not hold or begin the start (WPE_FACE_EXIT_REFUSED) */
 WS_GIT_UNANSWERED   /* everything else: not made, stopped, late, git's own fatal error */
} WsGitReply;

/** Did the user's Esc stop the question that got the last reply?  Said in the words of a reply that is no answer. */
static int ws_git_last_stopped;

/* How a shell says that a program it found cannot be run; one that is not there ends as a start with no room. */
#define WS_GIT_EXIT_NOT_RUN 126
/** Did the question that got the last reply end before any git ran?  It can be asked again when git is there. */
static int ws_git_last_never_ran;

/* The status of a start that was not made because a folder mounted in the workspace does not answer. */
#define WS_GIT_EXIT_SILENT (-2)
/** Was the question that got the last reply not put to git for that reason? */
static int ws_git_last_silent;
/** The mounted folder that kept git from the last question about the whole workspace; "" when none did. */
static char ws_git_silent_folder[WPE_PATH_SIZE];
/** The last folder that kept git from any question: a later question need not have looked at it. */
static char ws_git_silent_once[WPE_PATH_SIZE];

/** How far git looks at the files for a question. */
typedef enum {
 WS_WALKS_NOWHERE,      /* git's own folder, or the files the line names */
 WS_WALKS_WORKSPACE,    /* below the opened folder */
 WS_WALKS_REPOSITORY    /* the whole index is compared with the files, those beside the opened folder too */
} WsGitWalk;

/**
 * ws_gitq_walks - How far does git look at the files for this question?
 * @q: the question.
 * Git answers the list of the tracked files from its index, but the editor then looks at each of them.
 */
static WsGitWalk ws_gitq_walks(WsGitQ q)
{
 switch (q) {
  case WS_GITQ_TRACKED:
  case WS_GITQ_UNTRACKED:
  case WS_GITQ_IGNORED_LIST:
  case WS_GITQ_EDIT_LIST:
  case WS_GITQ_TOOL_IGNORED:
  case WS_GITQ_REST:
   return WS_WALKS_WORKSPACE;
  case WS_GITQ_CHECKPOINT:
  case WS_GITQ_TAKE_UP:
  case WS_GITQ_CLEAN:
  case WS_GITQ_COMMIT:
  case WS_GITQ_MARKS:
   return WS_WALKS_REPOSITORY;
  default:
   return WS_WALKS_NOWHERE;
 }
}

/** ws_is_repository_top - Does @folder hold a git folder, or the file that stands for one?  One that does not answer counts. */
static int ws_is_repository_top(const char *folder)
{
 char path[WPE_PATH_SIZE];
 WpeSeen s;

 if (wpe_git_entry_path(folder, path, sizeof path) != 0) return 0;
 if (wpe_read_path_silent(path)) return 1;
 if (wpe_seen_look_name(path, 1, &s) != 0) return 0;
 return S_ISREG(wpe_seen_kind(&s)) || wpe_git_has_shape(path);
}

/**
 * ws_repository_top - The top folder of the repository the workspace lies in, found without git.
 * @top: receives it.  Return: 0, or -1 when no folder from the workspace up holds a git folder.
 */
static int ws_repository_top(char top[WPE_PATH_SIZE])
{
 char *cut;

 if (!ck_rdir[0] || wpe_path_copy(top, WPE_PATH_SIZE, ck_rdir) != 0) return -1;
 while (!ws_is_repository_top(top)) {
  cut = strrchr(top, '/');
  if (!cut || !top[1]) return -1;
  cut[cut == top] = '\0';                /* the last step up is "/" itself */
 }
 return 0;
}

/** ws_git_silent_note - wpe_read_mounts_below_silent: keep the first folder for the sentence. */
static void ws_git_silent_note(const char *point, void *data)
{
 (void)data;
 if (!ws_git_silent_folder[0]) WPE_FMT_SHOWN(ws_git_silent_folder, "%s", point);
 WPE_FMT_SHOWN(ws_git_silent_once, "%s", ws_git_silent_folder);
}

/**
 * ws_git_would_sleep - Would git sleep in a dead mount of the repository over this question?
 * @q: the question.
 *
 * What the user gets: a network folder of the project that has died costs the checkpoint or the review about
 * two seconds and a sentence with its name, not a git that waits for it until the tool limit.  One beside the
 * folder he opened costs only the questions that compare the whole repository: his review is read all the same.
 */
static int ws_git_would_sleep(WsGitQ q)
{
 WsGitWalk walks = ws_gitq_walks(q);
 char top[WPE_PATH_SIZE];

 if (walks == WS_WALKS_NOWHERE || !ck_dir[0]) return 0;
 ws_git_silent_folder[0] = '\0';
 if (wpe_read_mounts_below_silent(ck_dir, ws_git_silent_note, NULL) > 0) return 1;
 if (walks != WS_WALKS_REPOSITORY || ws_repository_top(top) != 0) return 0;
 return wpe_read_mounts_below_silent(top, ws_git_silent_note, NULL) > 0;
}

/** ws_git_ask_silent_again - He asks for a review or a run: the folder that kept git from the last question is asked anew.
 *
 * What the user gets: a network folder that came back is seen by the key he presses, also when the first
 * children sent to it never wake.  One that is still silent costs one wait here and next to none after it.
 */
static void ws_git_ask_silent_again(void)
{
 if (ws_git_silent_once[0]) (void)wpe_read_path_silent_asked(ws_git_silent_once);
}

/**
 * ws_git_reply_of - The one place the status of a start of the editor's git becomes a reply.
 * @status: what the capture owner gave for the start.
 *
 * What the user gets: a git that could not be asked is never taken for a "no" (a file that is not
 * ignored, a repository that does not sign), because no other code reads the number.
 */
static WsGitReply ws_git_reply_of(int status)
{
 ws_git_last_stopped = 0;
 ws_git_last_silent = status == WS_GIT_EXIT_SILENT;
 ws_git_last_never_ran = status == WS_GIT_ROOM_REFUSED || status == WS_GIT_EXIT_NOT_RUN;
 if (status == 0) return WS_GIT_YES;
 if (status == 1) return WS_GIT_NO;
 if (status == WPE_FACE_EXIT_REFUSED) return WS_GIT_REFUSED;
 ws_git_last_stopped = wpe_ai_wait_scope_stopped_by_key();
 return WS_GIT_UNANSWERED;
}

/* How git ends when it cannot read what it was asked about: a broken config, a folder that is no repository. */
#define WS_GIT_EXIT_FATAL 128

/** ws_git_said_fatal - Did git itself end the question, not a sandbox, a limit or a key?  Its next start would say the same. */
static int ws_git_said_fatal(int status)
{
 return status == WS_GIT_EXIT_FATAL;
}

/**
 * ws_git_reply_of_done - The reply of a start that makes a value or does something, which has no "no".
 * @status: what the capture owner gave for the start.
 * Return: YES when it was done, REFUSED or UNANSWERED otherwise.
 */
static WsGitReply ws_git_reply_of_done(int status)
{
 WsGitReply reply = ws_git_reply_of(status);

 return reply == WS_GIT_NO ? WS_GIT_UNANSWERED : reply;
}

#define WS_GIT_SILENT_WORDS "git did not answer"
#define WS_GIT_ABSENT_WORDS "git did not start"

/** ws_git_silent_words - The words for a git that was not asked since a folder of the workspace does not answer. */
static const char *ws_git_silent_words(void)
{
 static char words[WPE_PATH_SIZE + 64];

 WPE_FMT_SHOWN(words, "the folder %s is not answering, and git would wait for it", ws_git_silent_folder);
 return words;
}

/**
 * ws_git_reply_words - The words of a reply that is not an answer, for a sentence.
 * @r: the reply.
 */
static const char *ws_git_reply_words(WsGitReply r)
{
 if (r == WS_GIT_REFUSED) return "the sandbox that holds git could not be started on this system";
 if (r == WS_GIT_UNANSWERED && ws_git_last_stopped) return "you stopped it";
 if (r == WS_GIT_UNANSWERED && ws_git_last_silent) return ws_git_silent_words();
 if (r == WS_GIT_UNANSWERED) return WS_GIT_SILENT_WORDS;
 return "";
}

/** The reply's word in the trace line. */
static const char *ws_git_reply_trace_word(WsGitReply r)
{
 return r == WS_GIT_REFUSED ? "refused" : "unanswered";
}

#define WS_GIT_SEAM_NONE (-1)    /* no seam row asks for this start */

/** How many starts of each question the seam rows have counted (a row says "from the k-th start on"). */
static int ws_gitq_started[WS_GITQ_COUNT];

/**
 * ws_git_seam_status - The status a test asks this start to end with, before any room is made.
 * @q: the question; @remembered: set to 1 when the end is a refusal the run must remember for its side
 * (git-sandbox-refused), as a real refusal makes it, else 0.
 * Return: WS_GIT_SEAM_NONE, or the status of a sandbox that would not start (git-refused,
 * git-sandbox-refused) or of a git that gave neither answer (git-unanswered), from the k-th start of the
 * question the row names.
 *
 * What a test gets: the same end a real refusal makes, at one question and one start of it, so the
 * sentence the user reads is shown without breaking every other start of the editor's git.
 */
static int ws_git_seam_status(WsGitQ q, int *remembered)
{
 int refused = wpe_test_fault_count(WPE_TEST_FAULT_GIT_REFUSED) == ws_gitq_number[q];
 int real = wpe_test_fault_count(WPE_TEST_FAULT_GIT_SANDBOX_REFUSED) == ws_gitq_number[q];
 int neither = wpe_test_fault_count(WPE_TEST_FAULT_GIT_UNANSWERED) == ws_gitq_number[q];
 int from;

 *remembered = 0;
 if (!refused && !real && !neither) return WS_GIT_SEAM_NONE;
 if (refused) from = wpe_test_fault_entry(WPE_TEST_FAULT_GIT_REFUSED);
 else if (real) from = wpe_test_fault_entry(WPE_TEST_FAULT_GIT_SANDBOX_REFUSED);
 else from = wpe_test_fault_entry(WPE_TEST_FAULT_GIT_UNANSWERED);
 if (++ws_gitq_started[q] < from) return WS_GIT_SEAM_NONE;
 *remembered = !refused && real;
 return (refused || real) ? WPE_FACE_EXIT_REFUSED : WS_GIT_EXIT_NEITHER;
}

/*
 * The containment plan a start is held by decides what the sandbox refuses.  The reads of the checkpoint
 * and the review (and the facts about the repository) share one side; a commit is held by a plan of its
 * own for each signing agent it reaches, so a refusal of one is no news of the others.
 */
#define WS_GIT_SIDE_READ        0                                  /* every start that is not a commit */
#define WS_GIT_SIDE_COMMIT      1                                  /* a commit, plus WPE_CONTAIN_SIGN_* */
#define WS_GIT_SIDE_COUNT       (WS_GIT_SIDE_COMMIT + WPE_CONTAIN_SIGN_GPG + 1)

/** Has a start of each side of the editor's git in this run ended as the sandbox's own refusal? */
static int ws_git_refused_in_run[WS_GIT_SIDE_COUNT];

/**
 * ws_git_side_of - The side whose latch a start of this kind and signing belongs to.
 * @kind: WS_GIT_KIND_*; @signing: WPE_CONTAIN_SIGN_* (a commit only).
 * Return: an index below WS_GIT_SIDE_COUNT.
 *
 * What the user gets: the sandbox refusing the commit's start does not stop the review's reads, which are
 * held by another plan.
 */
static int ws_git_side_of(int kind, int signing)
{
 if (kind != WS_GIT_KIND_COMMIT) return WS_GIT_SIDE_READ;
 if (signing == WPE_CONTAIN_SIGN_SSH || signing == WPE_CONTAIN_SIGN_GPG) return WS_GIT_SIDE_COMMIT + signing;
 return WS_GIT_SIDE_COMMIT;
}

/** ws_git_run_forget - A new checkpoint: a refusal of the sandbox in the run before does not bind this one. */
static void ws_git_run_forget(void)
{
 int side;

 for (side = 0; side < WS_GIT_SIDE_COUNT; side++) ws_git_refused_in_run[side] = 0;
}

#define WS_GIT_SAID_MAX 120    /* bytes of git's own first line that one trace line carries */

/**
 * ws_git_said_first_line - Copy the first line git printed, bounded and printable, for one trace line.
 * @out: what the start printed (may be NULL); @said/@sz: receive the line, "" when git printed nothing.
 *
 * What a person reading a red CI log gets: git's own reason ("Author identity unknown", "fatal: not a git
 * repository") next to the status, so a start that ended 128 does not have to be reproduced to be read.
 */
static void ws_git_said_first_line(const char *out, char *said, size_t sz)
{
 size_t n = 0, limit = sz - 1 < WS_GIT_SAID_MAX ? sz - 1 : WS_GIT_SAID_MAX;
 WpeFmtText text;

 wpe_fmt_begin_whole(&text, said, sz);
 while (out && (*out == '\n' || *out == '\r')) out++;
 while (out && out[n] && out[n] != '\n' && out[n] != '\r' && n < limit) {
  wpe_fmt_add(&text, "%c", (unsigned char)out[n] < ' ' ? ' ' : out[n]);
  n++;
 }
 if (wpe_fmt_end(&text, NULL) != WPE_FMT_OK)
  return;                   /* the line is refused whole and said is "" */
}

/**
 * ws_git_trace_reply - One trace line for a question that got no answer.
 * @q: the question; @status: how the start ended; @out: what the start printed, or NULL when none ran.
 *
 * What a person reading a red CI log gets: the name of the question, why it got no answer and, when git
 * ran and said something, its first line.
 */
static void ws_git_trace_reply(WsGitQ q, int status, const char *out)
{
 WsGitReply reply = ws_git_reply_of(status);
 char said[WS_GIT_SAID_MAX + 1];

 if (reply == WS_GIT_YES || reply == WS_GIT_NO) return;
 ws_git_said_first_line(out, said, sizeof said);
 if (said[0] == '\0') {
  wpe_ai_trace("git question %s reply=%s status=%d", ws_gitq_name[q], ws_git_reply_trace_word(reply), status);
  return;
 }
 wpe_ai_trace("git question %s reply=%s status=%d said=%s", ws_gitq_name[q], ws_git_reply_trace_word(reply), status, said);
}

/** Could the last start of git not be made because the disk had no block, or he no quota, for its room? */
static int ws_git_last_disk_full;

/** ws_git_note_disk_full - The room of a start could not be made or filled, and the system said @err. */
static void ws_git_note_disk_full(int err)
{
 ws_git_last_disk_full = err == ENOSPC || err == EDQUOT;
}

/**
 * ws_git_run_with - Run one line built by ws_git_fmt in a room of its own, held as its kind says.
 * @q: the question the line asks; @cmd: the line; @status: receives how the start ended (never NULL);
 * @kind: WS_GIT_KIND_*; @signing: WPE_CONTAIN_SIGN_* (a commit only);
 * @use: the files the line reads and writes in its room (may be NULL).
 * Return: the malloc'd output, as the capture functions give it ("" with status
 * WS_GIT_ROOM_REFUSED when the room could not be made).
 *
 * What the user gets: a git of the editor writes only into a folder made for that start, which is
 * removed when the start is over, so what a command or a hook wrote is never found again by a later
 * start.  The only place that starts a git of the checkpoint or the review.  A start that got no
 * answer is one line of the trace that names its question.
 */
static char *ws_git_run_with(WsGitQ q, const char *cmd, int *status, int kind, int signing, WsGitRoom *use)
{
 WpeContainRoom room;
 const WpeContainRoom *read_only[3] = { NULL, NULL, NULL };
 const WpeContainRoom *held = use ? use->held : NULL;
 int with_store = kind == WS_GIT_KIND_READ && ws_store.path[0] && ck_priv_objects[0] && ck_priv_index[0];
 char *line, *out;
 int remembered, st = WS_GIT_ROOM_REFUSED, seam = ws_git_seam_status(q, &remembered);

 *status = st;
 ws_git_last_disk_full = 0;
 if (seam != WS_GIT_SEAM_NONE) {
  *status = seam;
  if (remembered) ws_git_refused_in_run[ws_git_side_of(kind, signing)] = 1;   /* as the end of a real start does */
  ws_git_trace_reply(q, seam, NULL);
  return ws_strdup("");
 }
 if (ws_git_refused_in_run[ws_git_side_of(kind, signing)]) {   /* the sandbox would not start this plan in this run: no question of it starts again */
  *status = WPE_FACE_EXIT_REFUSED;
  ws_git_trace_reply(q, *status, NULL);
  return ws_strdup("");
 }
 if (wpe_ai_wait_start_refused()) {        /* the family this start belongs to was stopped or ran out of time: no room, no start */
  ws_git_trace_reply(q, *status, NULL);
  return ws_strdup("");
 }
 if (ws_git_would_sleep(q)) {
  *status = WS_GIT_EXIT_SILENT;
  ws_git_trace_reply(q, *status, NULL);
  return ws_strdup("");
 }
 if (wpe_contain_room_make(&room, WPE_ROOM_START) != 0) {
  ws_git_note_disk_full(errno);
  ws_git_trace_reply(q, *status, NULL);
  return ws_strdup("");
 }
 errno = 0;
 line = ws_git_room_prepare(&room, use, with_store) == 0 ? ws_git_line_make(&room, held, cmd, with_store) : NULL;
 if (!line) {
  ws_git_note_disk_full(errno);
  ws_git_room_finish(&room, NULL, 0);
  ws_git_trace_reply(q, *status, NULL);
  return ws_strdup("");
 }
 if (with_store) read_only[0] = &ws_store;
 if (held) read_only[with_store ? 1 : 0] = held;
 wpe_contain_start_gives(&room, read_only);
 out = ws_git_start(line, &st, kind, signing);
 wpe_contain_start_gives(NULL, NULL);
 free(line);
 *status = st;
 if (ws_git_reply_of(st) == WS_GIT_REFUSED) ws_git_refused_in_run[ws_git_side_of(kind, signing)] = 1;
 ws_git_trace_reply(q, st, out);
 ws_git_room_finish(&room, use, st == 0 || (use && use->cut_too));
 return out;
}

/** ws_git_run - Run a line that reads and writes no file of its own (ws_git_run_with with no @use). */
static char *ws_git_run(WsGitQ q, const char *cmd, int *status, int kind, int signing)
{
 return ws_git_run_with(q, cmd, status, kind, signing, NULL);
}

/**
 * ws_git_ask - Ask git a yes/no question and take only its reply.
 * @q: the question; @cmd: the line, which ends 0 for yes and 1 for no; @kind: WS_GIT_KIND_*.
 * Return: YES, NO, REFUSED or UNANSWERED.  The line's output is dropped: nothing is read from words.
 */
static WsGitReply ws_git_ask(WsGitQ q, const char *cmd, int kind)
{
 int status = 0;
 char *out = ws_git_run(q, cmd, &status, kind, WPE_CONTAIN_SIGN_NONE);

 free(out);
 return ws_git_reply_of(status);
}

/**
 * ws_git_list - Ask git for a list of files in the workspace, whatever their names.
 * @git_args: the git words after "git --literal-pathspecs", ending in -z output;
 * @l/@n: receives the full paths, in git's order.
 *
 * The answer goes through a file in the start's own room, not through the
 * command's captured text: the capture is cut at a few thousand bytes and a
 * list cut short would let a file that was there all along look like one the
 * run made.  git runs from the workspace, so its paths are relative to it.
 * The room is new for this start, so no other editor, and no link left at a
 * known name, decides where git's answer is written.
 * @question: which question the list answers (its number is what a test arms).
 * Return: YES when git answered in full (an empty list is an answer), else REFUSED or UNANSWERED (it
 * failed, or the answer did not fit): never NO.  The caller then takes the safe side.
 */
static WsGitReply ws_git_list(const char *git_args, char ***l, int *n, WsGitQ question)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_TWO_PATHS_COMMAND_SIZE], *out;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, (size_t)WS_GIT_LIST_MAX);
 WsGitRoom use;
 WsRoomAnswer ans;
 WsGitReply reply;
 int status = 0;
 *l = NULL; *n = 0;
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, "cd %s && " WS_GIT_WORD " --literal-pathspecs %s > " WS_OUT_ANSWER " 2>/dev/null",
                q, git_args) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 ws_git_answer_use(&use, &ans, &ask);
 out = ws_git_run_with(question, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE, &use);
 free(out);
 reply = ws_git_reply_of_done(status);
 if (reply != WS_GIT_YES) { free(ans.text); return reply; }
 if (!ans.text) return WS_GIT_UNANSWERED;
 ws_parse_nul_list(ans.text, ans.len, l, n);
 free(ans.text);
 return WS_GIT_YES;
}

static void ws_say_start_notes(FENSTER *f);

#define WS_GIT_TELL_MAX 400    /* room for one sentence of a question that got no answer */

/**
 * ws_git_tell - Say, once, that a question put to git got no answer, and what that costs the user.
 * @f: any window of the editor; @r: the reply of the question; @what: the first word of the sentence
 * ("checkpoint"); @so: what the user is left with, as the second half of the sentence.
 *
 * What the user gets: a git that could not be asked is a sentence in the pane that names the cause (the
 * sandbox that holds git could not be started, or git did not answer) and what is kept instead, never a
 * silent fall back and never worded as something the user did.  A git that did not answer is followed by
 * the notes the containment layer set aside about that start (another command still ending in the
 * workspace, say).  Nothing is said for an answer, or when the wait family was stopped: the stop is
 * said by whoever stopped it.
 */
static void ws_git_tell(FENSTER *f, WsGitReply r, const char *what, const char *so)
{
 char line[WS_GIT_TELL_MAX];

 if (r != WS_GIT_REFUSED && r != WS_GIT_UNANSWERED) return;
 if (wpe_ai_wait_scope_over()) {
  wpe_ai_trace("%s through git not run: the wait was stopped, said by the one who stopped it", what);
  return;
 }
 wpe_ai_trace("%s through git not run: %s", what,
              r == WS_GIT_REFUSED ? "the sandbox refused the start" : ws_git_reply_words(r));
 if (WPE_FMT_WHOLE(line, "%s: %s, %s", what, ws_git_reply_words(r), so) != WPE_FMT_OK) return;
 wpe_ai_pane_error(f, line);
 if (r == WS_GIT_UNANSWERED) ws_say_start_notes(f);
}

/* The lines of the two questions that decide whether git keeps the workspace.  Each ends 0 for yes and
   1 for no; a git that fails, or a folder that is not there, ends 3 (a repository that is not one is
   git's 128, which here is "no"). */
#define WS_INSIDE_LINE \
 "cd %s || exit 3; T=$(" WS_GIT_WORD " rev-parse --is-inside-work-tree 2>/dev/null); R=$?; " \
 "[ $R -eq 0 ] || { [ $R -eq 128 ] && exit 1; exit 3; }; [ \"$T\" = true ]"
#define WS_IGNORED_LINE \
 "cd %s || exit 3; " WS_GIT_WORD " check-ignore -q . 2>/dev/null; R=$?; [ $R -le 1 ] || exit 3; exit $R"

/**
 * ws_git_tracks_workspace - Is git really keeping this workspace?
 * @q: the shell-quoted workspace.
 *
 * Git mode puts a revert in git's hands, which is right only when git tracks
 * the files the run will change.  A workspace inside a folder an outer repo
 * ignores answers "inside a work tree" yet holds nothing of that repo, so the
 * review would list the repo's own files; one with nothing committed has no
 * before image to revert to.  Both are better served by the snapshot copies.
 * Return: YES when the workspace is inside a work tree, not ignored by it, and holds at least one
 * tracked file; NO when it is not (or is empty of tracked files); REFUSED or UNANSWERED at the first
 * question git did not answer (the folder being ignored included), so the caller can say so instead of
 * taking the workspace for untracked.
 */
static WsGitReply ws_git_tracks_workspace(const char *q)
{
 char cmd[WS_GIT_COMMAND_SIZE(1)], **tracked;
 int ntracked;
 WsGitReply reply;

 if (ws_git_fmt(cmd, sizeof cmd, WS_INSIDE_LINE, q) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 reply = ws_git_ask(WS_GITQ_INSIDE, cmd, WS_GIT_KIND_READ);
 if (reply != WS_GIT_YES) return reply;
 if (ws_git_fmt(cmd, sizeof cmd, WS_IGNORED_LINE, q) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 reply = ws_git_ask(WS_GITQ_IGNORED, cmd, WS_GIT_KIND_READ);
 if (reply == WS_GIT_YES) return WS_GIT_NO;
 if (reply != WS_GIT_NO) return reply;
 reply = ws_git_list("ls-files -z -- .", &tracked, &ntracked, WS_GITQ_TRACKED);
 if (reply != WS_GIT_YES) return reply;
 ws_bits_note_tracked(tracked, ntracked);
 wpe_ai_free_list(tracked, ntracked);
 return ntracked > 0 ? WS_GIT_YES : WS_GIT_NO;
}

/* The index is copied with its own modification time (cp -p): git decides which
   entries are "racily clean" by comparing them with the index file's time, and
   a copy made now would call a file the user saved a moment ago unchanged.

   The checkpoint's git works on a private copy of the index and writes into a
   private object folder, both in the `out/` of its own room (the editor made the
   object folder before the start); the repository's own objects are its
   alternate.  The git folder is read-only whole, so nothing a filter or the
   checkpoint itself runs can leave a thing in it.  When the start is over the
   room is sealed into the store the later reads are shown read-only.  The line
   prints the checkpoint commit and then the repository's object folder, which
   every later read is told as the alternate.  The commit's own objects, those
   the repository has not, are written once more as one pack: the file an
   editor that ends in the middle of the run leaves for the next one. */
#define WS_CHECKPOINT_OBJECTS "ckobj"
#define WS_CHECKPOINT_INDEX   "ckindex"
#define WS_CHECKPOINT_BASE    "ckbase"
#define WS_CHECKPOINT_IDENTITY \
 "GIT_AUTHOR_NAME=xwpe GIT_AUTHOR_EMAIL=xwpe@localhost GIT_COMMITTER_NAME=xwpe GIT_COMMITTER_EMAIL=xwpe@localhost"
#define WS_CHECKPOINT_LINE \
 "cd %s && S=\"$" WS_ROOM_OUT_VAR "\" && " \
 "A=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path objects) && " \
 "I=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path index) && " \
 "{ cp -p -- \"$I\" \"$S/" WS_CHECKPOINT_INDEX "\" 2>/dev/null || :; } && " \
 "export GIT_INDEX_FILE=\"$S/" WS_CHECKPOINT_INDEX "\" GIT_OBJECT_DIRECTORY=\"$S/" WS_CHECKPOINT_OBJECTS "\" " \
 "GIT_ALTERNATE_OBJECT_DIRECTORIES=\"$A\" " WS_CHECKPOINT_IDENTITY " && " \
 "{ " WS_GIT_WORD " update-index -q --refresh >/dev/null 2>&1; :; } && " \
 WS_GIT_WORD " add -u -- . >/dev/null 2>&1 && " \
 "T=$(" WS_GIT_WORD " write-tree) && C=$(" WS_GIT_WORD " commit-tree -p HEAD -m checkpoint \"$T\") && " \
 "{ " WS_GIT_WORD " rev-list --objects --no-object-names \"$C\" --not HEAD 2>/dev/null | " \
 WS_GIT_WORD " pack-objects -q --stdout > \"$S/" WS_CHECKPOINT_BASE "\" 2>/dev/null; :; } && " \
 "echo ref=\"$C\" && echo alt=\"$A\""
#define WS_CHECKPOINT_REF_KEY "ref="     /* the line of the checkpoint's output that holds its commit */
#define WS_CHECKPOINT_ALT_KEY "alt="     /* the line that holds the repository's object folder */

static int ws_line_value(const char *out, const char *prefix, char *value, size_t sz);

/**
 * ws_checkpoint_answer_read - Take the commit and the object folder out of the checkpoint line's output.
 * @out: the output; @ref/@refsz: receive the commit's name; @alt/@altsz: receive the object folder.
 * Return: 0 when both are there and well formed (a hex name, an absolute folder), -1 otherwise.
 */
static int ws_checkpoint_answer_read(const char *out, char *ref, size_t refsz, char *alt, size_t altsz)
{
 size_t l;

 if (ws_line_value(out, WS_CHECKPOINT_REF_KEY, ref, refsz) != 0 || ws_line_value(out, WS_CHECKPOINT_ALT_KEY, alt, altsz) != 0)
  return -1;
 l = strlen(ref);
 if (l == 0 || strspn(ref, "0123456789abcdef") != l) return -1;
 return alt[0] == '/' ? 0 : -1;
}

/**
 * ws_git_stash_ref - Save the workspace as git sees it, as the revert's reference.
 * @q: the shell-quoted workspace.
 *
 * `git stash create` writes the worktree's uncommitted edits into a commit and
 * prints its name, or prints nothing when there is nothing to save, in which
 * case HEAD is the image.  When it fails (a merge stopped on a conflict,
 * another git process holding the index, nothing committed yet) there is no
 * image of the user's uncommitted edits at all: HEAD in its place would list
 * them as the run's and `r` would throw them away.  So a failure is a failure,
 * and the caller takes the snapshot copies instead.
 *
 * The index is refreshed first: a file whose timestamp changed but whose
 * content did not (saved again, touched, rewritten by a checkout) makes the
 * first `git stash create` after it exit 1 with nothing printed, which would
 * pass for a failure and silently turn the review's commit key off.
 * Return: YES with ck_ref set, REFUSED when the sandbox that holds git would not start (decided by the
 * exit number of the start, never by its words), UNANSWERED when git could not save the worktree.
 */
static WsGitReply ws_git_stash_ref(const char *q)
{
 char cmd[WS_GIT_COMMAND_SIZE(1)], *out, ref[sizeof ck_ref], alt[WPE_PATH_SIZE];
 static const char *const folders[] = { WS_CHECKPOINT_OBJECTS, NULL };
 WsGitRoom use;
 WsGitReply reply;
 int status = 0;

 ws_store_drop();                 /* a new checkpoint: the old store goes first */
 ck_priv_objects[0] = '\0'; ck_priv_index[0] = '\0'; ck_alt_objects[0] = '\0';
 if (ws_git_fmt(cmd, sizeof cmd, WS_CHECKPOINT_LINE, q) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 memset(&use, 0, sizeof use);
 use.out_folders = folders;
 use.keep = &ws_store;
 out = ws_git_run_with(WS_GITQ_CHECKPOINT, cmd, &status, WS_GIT_KIND_CHECKPOINT, WPE_CONTAIN_SIGN_NONE, &use);
 reply = ws_git_reply_of_done(status);
 if (reply != WS_GIT_YES || !out || ws_checkpoint_answer_read(out, ref, sizeof ref, alt, sizeof alt) != 0) {
  free(out);
  ws_store_drop();
  return reply == WS_GIT_REFUSED ? WS_GIT_REFUSED : WS_GIT_UNANSWERED;
 }
 free(out);
 if (wpe_contain_room_out(&ws_store, WS_CHECKPOINT_OBJECTS, ck_priv_objects, sizeof ck_priv_objects) != 0 ||
     wpe_contain_room_out(&ws_store, WS_CHECKPOINT_INDEX, ck_priv_index, sizeof ck_priv_index) != 0 ||
     wpe_path_copy(ck_alt_objects, sizeof ck_alt_objects, alt) != 0) {
  ws_store_drop();
  ck_priv_objects[0] = '\0'; ck_priv_index[0] = '\0'; ck_alt_objects[0] = '\0';
  return WS_GIT_UNANSWERED;
 }
 strcpy(ck_ref, ref);
 return WS_GIT_YES;
}

/**
 * ws_git_name_is_folder - Did git print this ignored entry as a whole folder?
 * @name: a name from `ls-files --directory`, which ends in a slash for a folder.
 */
static int ws_git_name_is_folder(const char *name)
{
 size_t l = strlen(name);
 return l > 0 && name[l - 1] == '/';
}

/**
 * ws_git_record_listed_name - Record one name of git's list of untracked files.
 * @side: the checkpoint or the review; @name: the full path git listed.
 *
 * git lists a folder that holds a repository of its own (one the user cloned
 * there, or one the run made) as one name with a slash and nothing of what
 * is in it.  That folder is read whole, as the snapshot checkpoint reads any
 * folder, so a file the run makes in it, or the config of a repository it
 * makes there, is a row like any other.
 */
static void ws_git_record_listed_name(WpeCkSide side, const char *name)
{
 wpe_ckrec_listed(ck_rec, side, name);
 if (ws_git_name_is_folder(name)) wpe_ckrec_walk(ck_rec, side, name);
}

/**
 * ws_git_record_dot_git_names - Put every `.git` below the workspace's root into the record.
 * @side: the checkpoint or the review.
 *
 * git never lists a name `.git` as an untracked file, whatever it is: a
 * repository the run makes in a subfolder, a gitfile that names one, a link
 * named so.  Each is what git run in that folder would take for a repository
 * (and read a program from), so the git-entry scan finds them and the record
 * keeps them: a new one is a row, and `r` takes it away.  The git folder at
 * the repository's root is the editor's own name and stays out.
 */

static void ws_git_record_dot_git_names(WpeCkSide side)
{
 WpeGitScan s;
 size_t i;

 if (wpe_git_scan(ck_dir, &s) != 0) return;
 for (i = 0; i < s.n; i++) {
  const WpeGitEntry *e = &s.v[i];
  const char *rel = e->outside || e->kind == WPE_GIT_BARE ? NULL : ws_workspace_rel(e->path);

  if (!rel || wpe_own_path_passes(ck_dir, rel)) continue;
  wpe_ckrec_listed(ck_rec, side, e->path);
  if (e->kind == WPE_GIT_FOLDER) wpe_ckrec_walk(ck_rec, side, e->path);
 }
 wpe_git_scan_free(&s);
}

/**
 * ws_git_record_untracked - Put the files git does not track into the record.
 * @side: the checkpoint or the review.
 *
 * What the user gets: every untracked file is looked at where it stands, so a
 * file of the user's renamed by the run is the same object under its new name
 * and is never called new.  At the checkpoint git's ignored files go in too, a
 * whole ignored folder as a place nobody read: a run that edits .gitignore
 * can make them show up as untracked, and they are still the user's.  The
 * list is complete for the whole workspace, so what it does not name is not
 * there.  When git cannot list them the review could not tell them from the
 * run's: the checkpoint does not take git mode, and the review says so.
 * Both moments are filled from the same two lists (untracked, and ignored), so
 * an ignored file is reached on both sides and a user's `*.o` is never "removed".
 * An ignored file the run makes is never offered for removal, as before.
 * Return: YES when git answered both lists, else the reply of the first list it did not answer.
 */
static WsGitReply ws_git_record_untracked(WpeCkSide side)
{
 char **names;
 int n, i;
 WsGitReply reply;
 wpe_ckrec_tool_begin(ck_rec, side, ck_dir);
 reply = ws_git_list("ls-files --others --exclude-standard -z -- .", &names, &n, WS_GITQ_UNTRACKED);
 if (reply != WS_GIT_YES) return reply;
 for (i = 0; i < n; i++) ws_git_record_listed_name(side, names[i]);
 wpe_ai_free_list(names, n);
 ws_git_record_dot_git_names(side);
 reply = ws_git_list("ls-files --others --ignored --exclude-standard --directory -z -- .",
                     &names, &n, WS_GITQ_IGNORED_LIST);
 if (reply != WS_GIT_YES) return reply;
 for (i = 0; i < n; i++) {
  if (ws_git_name_is_folder(names[i])) wpe_ckrec_unread(ck_rec, side, names[i]);
  else                                 wpe_ckrec_listed_ignored(ck_rec, side, names[i]);
 }
 wpe_ai_free_list(names, n);
 wpe_ckrec_complete(ck_rec, side, ck_dir);
 return WS_GIT_YES;
}

static void ws_note_git_unread(WsGitReply r);

/** ws_record_silent - wpe_read_mounts_below_silent: the review names @point, and no later look of it goes in there. */
static void ws_record_silent(const char *point, void *data)
{
 (void)data;
 wpe_ckrec_silent_folder(ck_rec, WPE_CK_NOW, point);
}

/**
 * ws_record_side_git - Fill the review's side of the record from git's list.
 *
 * What the user gets: a git that does not answer after the run is a sentence
 * in the pane and a trace line, never a review that lists nothing.
 */
static void ws_record_side_git(void)
{
 WsGitReply reply;

 wpe_ckrec_now_begin(ck_rec);
 if (!ws_root_unchanged()) {
  wpe_ckrec_unreached(ck_rec, WPE_CK_NOW, WPE_CK_WHY_ROOT_REPLACED, ck_dir, NULL);
  return;
 }
 reply = ws_git_record_untracked(WPE_CK_NOW);
 if (reply == WS_GIT_YES) return;
 ws_note_git_unread(reply);
 if (ws_git_last_silent) (void)wpe_read_mounts_below_silent(ck_dir, ws_record_silent, NULL);
}

/**
 * ws_record_root - Note which real folder the workspace is, for the revert.
 *
 * Resolves the workspace folder once, through any link it was opened by, and
 * keeps its real name and the folder itself, open, until the checkpoint ends.
 * What the user gets: a review that can tell the workspace from a link, or from
 * another folder made under its name later, even one that got its number.  The
 * open folder keeps a removable or network workspace mounted until the next
 * checkpoint or the end of the editor.  When the folder cannot be resolved or
 * held, no checkpoint is taken and the trace says which, rather than a revert
 * with nothing to hold it to.
 * Return: 0 when recorded, -1 when not (nothing is held).
 */
static int ws_record_root(void)
{
 if (wpe_path_resolve(ck_dir, ck_rdir, sizeof ck_rdir) != WPE_PATH_RESOLVED) {
  ck_rdir[0] = '\0';
  wpe_ai_trace("checkpoint refused: workspace folder cannot be resolved");
  return -1;
 }
 if (wpe_seen_hold_dir(ck_rdir, &ck_root) != 0) {
  int err = errno;
  ck_rdir[0] = '\0';
  wpe_ai_trace("checkpoint refused: workspace folder cannot be held: %s", strerror(err));
  return -1;
 }
 wpe_ai_trace("checkpoint holds workspace folder %s", ck_rdir);
 return 0;
}

/* The line of the question whether HEAD names a branch with no commit: a detached HEAD or a commit is
   "no" (exit 1), a branch that names nothing is "yes" (exit 0), a git that fails is 3. */
#define WS_UNBORN_LINE \
 "cd %s || exit 3; " WS_GIT_WORD " symbolic-ref -q HEAD >/dev/null 2>&1; R=$?; " \
 "[ $R -eq 1 ] && exit 1; [ $R -eq 0 ] || exit 3; " \
 WS_GIT_WORD " rev-parse -q --verify HEAD >/dev/null 2>&1; R=$?; " \
 "[ $R -eq 1 ] && exit 0; [ $R -eq 0 ] && exit 1; exit 3"

/**
 * ws_git_head_unborn - Is this repository one with nothing committed yet?
 * @q: the shell-quoted workspace.
 * Return: YES when HEAD names a branch that has no commit, NO when it has one (or HEAD is detached), else
 * the reply of a git that did not answer.
 */
static WsGitReply ws_git_head_unborn(const char *q)
{
 char cmd[WS_GIT_COMMAND_SIZE(1)];

 if (ws_git_fmt(cmd, sizeof cmd, WS_UNBORN_LINE, q) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 return ws_git_ask(WS_GITQ_UNBORN, cmd, WS_GIT_KIND_READ);
}

#define WS_CHECKPOINT_COPIES_ONLY \
 "so only the files open in the editor are kept. The review cannot see changes to other files."

/**
 * ws_say_checkpoint_copies_only - Say why the checkpoint holds copies of the open files only.
 * @f: any window of the editor; @r: the reply of the question git did not answer.
 *
 * What the user gets: a checkpoint that could not go through git says whether the sandbox that holds git
 * could not be started or git did not answer, and that the review sees only the files open in the editor.
 * Nothing for an answer (a repository that is not git's is not a failure).
 */
static void ws_say_checkpoint_copies_only(FENSTER *f, WsGitReply r)
{
 ws_git_tell(f, r, "checkpoint", WS_CHECKPOINT_COPIES_ONLY);
}

/**
 * ws_say_checkpoint_fell_back - Say that the checkpoint holds copies of the open files only.
 * @f: any window of the editor; @q: the shell-quoted workspace; @stash: what ws_git_stash_ref returned
 * (REFUSED when the sandbox that holds git would not start, anything else when git could not save or was
 * not asked because a folder does not answer).
 *
 * In a repository with nothing committed yet the words say so and say that the review's `c` comes
 * after the first commit, so the missing key is not read as a failure.
 *
 * What the user gets: git keeps this workspace but could not take the
 * checkpoint (a filter or program of yours may need to write into the git
 * folder, which the review keeps out of reach, or git itself failed).  The
 * review then sees only the files open in the editor, and a change to any
 * other file is neither listed nor restored.  Said in the pane, never
 * silently.
 */
static void ws_say_checkpoint_fell_back(FENSTER *f, const char *q, WsGitReply stash)
{
 WsGitReply unborn;

 if (stash == WS_GIT_REFUSED || ws_git_last_silent) {    /* first: a refused sandbox must not be started again to look for a commit */
  ws_say_checkpoint_copies_only(f, stash);
  return;
 }
 unborn = ws_git_head_unborn(q);
 if (unborn == WS_GIT_YES) {
  wpe_ai_trace("checkpoint: nothing committed yet, snapshot copies of the open files only");
  wpe_ai_pane_error(f, "checkpoint: this repository has no commit yet, so the checkpoint keeps copies of the files open "
                    "in the editor and the review cannot see changes to other files. The review's c (commit) comes "
                    "after the first commit.");
  return;
 }
 if (unborn == WS_GIT_REFUSED) {   /* the sandbox gave out between the two questions: it is said, as for the first */
  ws_say_checkpoint_copies_only(f, unborn);
  return;
 }
 wpe_ai_trace("checkpoint through git failed: snapshot copies of the open files only");
 wpe_ai_pane_error(f, "checkpoint: git could not save the workspace, so only the files open in the editor "
                   "are kept. The review cannot see changes to other files.");
}

/**
 * ws_checkpoint_git_taken - Take the git checkpoint of a workspace git keeps: the lists, then the image.
 * @f: any window of the editor; @q: the shell-quoted workspace.
 * Return: 1 when the checkpoint is a git one.  0 when it is not, with the sentence said that tells why the
 * checkpoint holds copies only (a list or the image git did not give), unless the wait was stopped.
 */
static int ws_checkpoint_git_taken(FENSTER *f, const char *q)
{
 WsGitReply listed = ws_git_record_untracked(WPE_CK_THEN);
 WsGitReply stash;

 if (listed != WS_GIT_YES) {
  ws_say_checkpoint_copies_only(f, listed);
  return 0;
 }
 stash = ws_git_stash_ref(q);
 if (stash == WS_GIT_YES) {
  ck_mode = WS_CK_GIT;
  wpe_ai_trace("checkpoint git ref=%s dir=%s", ck_ref, ck_dir);
  ws_say_notes(f, WPE_CK_THEN, "checkpoint");
  return 1;
 }
 if (!wpe_ai_wait_scope_over())    /* a stopped git is not a git that failed: the stop is said by the caller */
  ws_say_checkpoint_fell_back(f, q, stash);
 return 0;
}

/**
 * ws_checkpoint_try_git - Take a git checkpoint when git keeps this workspace.
 * @q/@qsz: room for the shell-quoted workspace.
 *
 * Git mode needs the workspace tracked, the user's untracked and ignored
 * files on record, and an image of the worktree to go back to; short of any
 * of them the caller takes snapshot copies, and what git left in the record
 * is forgotten.
 * Return: 1 when the checkpoint is a git one, 0 when it is not.
 */
static int ws_checkpoint_try_git(FENSTER *f, char *q, size_t qsz)
{
 WsGitReply keeps;

 ws_git_ask_silent_again();
 keeps = ws_quote_whole(q, qsz, ck_dir) == 0 ? ws_git_tracks_workspace(q) : WS_GIT_UNANSWERED;
 ws_say_checkpoint_copies_only(f, keeps);    /* a question git did not answer is said, never taken for "not tracked" */
 if (keeps == WS_GIT_YES && ws_checkpoint_git_taken(f, q)) return 1;
 wpe_ckrec_then_begin(ck_rec);
 ck_ref[0] = '\0';
 ck_priv_objects[0] = '\0';
 ck_alt_objects[0] = '\0';
 ck_priv_index[0] = '\0';
 return 0;
}

/** How one scope file's before image ended. */
enum { WS_IMAGE_SAVED, WS_IMAGE_UNREADABLE, WS_IMAGE_NOT_SAVED, WS_IMAGE_CHANGED };

/**
 * ws_say_changed_since_start - Say that a file is not the one the checkpoint saw, so it has no copy.
 * @f: any window of the editor; @path: the file.
 *
 * What the user gets: a file that something else already rewrote during the
 * run is named, so the review is not trusted to put back text that was not
 * the file's own before the run.
 */
static void ws_say_changed_since_start(FENSTER *f, const char *path)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];
 WPE_FMT_SHOWN(line, "left out of the checkpoint: %s: changed since the run began", path);
 wpe_ai_pane_error(f, line);
}

/** ws_text_of_bytes - The digest of bytes the editor holds, in the form the checkpoint's record keeps a text. */
typedef char ws_text_hex_fits_runhash[WPE_CK_TEXT_HEX == WPE_RUNHASH_HEX ? 1 : -1];
static void ws_text_of_bytes(WpeCkText *t, const char *bytes, size_t len)
{
 wpe_runhash_sha256_hex(bytes, len, t->hex);
 t->known = 1;
}

/** When a before image is asked for: by the checkpoint as it is taken, or by the door at a write. */
enum { WS_IMAGE_AT_CHECKPOINT, WS_IMAGE_AT_WRITE };

/**
 * ws_take_before_image - Keep one file as it is, for a revert to put back.
 * @f: any window of the editor; @path: the file; @told: set once the pane
 * has said that a copy could not be written; @then: the look the checkpoint
 * took of the file when the run began, or NULL when it took none; @when:
 * WS_IMAGE_AT_CHECKPOINT or WS_IMAGE_AT_WRITE; @taken: receives the look the
 * copy was read under (NULL when the caller does not need it); @taken_text: receives the digest
 * of the copy's bytes (NULL when the caller does not need it).
 * Return: WS_IMAGE_SAVED, WS_IMAGE_UNREADABLE (it is left out and said, and
 * at the checkpoint the record keeps why), WS_IMAGE_NOT_SAVED (the state
 * folder refused it) or WS_IMAGE_CHANGED (@then is not the file now: said,
 * nothing is kept).
 *
 * What the user gets: a file the checkpoint holds a copy of is put back as it
 * was, the very file; a file it could not read is named, and the record
 * knows it is a place nobody read or a name that was not there.  A copy taken
 * later is kept only of the file the checkpoint saw, so a revert never puts
 * back text that something else wrote during the run.  A copy that fails at a
 * write says nothing about the checkpoint's own look: the door declares the
 * write instead, and a name that was not there is not said at all.
 */
static int ws_take_before_image(FENSTER *f, const char *path, int *told, const WpeSeen *then,
                                int when, WpeSeen *taken, WpeCkText *taken_text)
{
 size_t tlen = 0;
 WpeReadOutcome ro;
 WpeWriteOutcome wo;
 char dst[WS_LEAF_MAX];
 char *text = ws_read_before_image(path, &tlen, &ro);
 WpeCkText digest;
 int err;
 if (!text) {
  ws_say_left_out(f, path, &ro);
  if (when == WS_IMAGE_AT_CHECKPOINT) wpe_ckrec_then_asked(ck_rec, path, &ro);
  return WS_IMAGE_UNREADABLE;
 }
 if (then && wpe_seen_judge_untouched(then, &ro.seen) != WPE_SEEN_SAME) {
  free(text);
  ws_say_changed_since_start(f, path);
  return WS_IMAGE_CHANGED;
 }
 if (WPE_FMT_WHOLE(dst, "%d", ck_n) != WPE_FMT_OK)
  errno = ENAMETOOLONG;
 else if (ws_write_state_bytes(ck_leaf, dst, text, tlen, &wo) == 0) {
  ws_text_of_bytes(&digest, text, tlen);
  wpe_ckrec_then_image(ck_rec, path, ck_n, &ro.seen, &digest);
  if (taken) *taken = ro.seen;
  if (taken_text) *taken_text = digest;
  ck_n++;
  if (when == WS_IMAGE_AT_WRITE) ws_ck_index_write();      /* the checkpoint's own copies are listed once, after the loop */
  free(text);
  return WS_IMAGE_SAVED;
 }
 err = errno;
 free(text);
 /* one line for the whole loop: a full disk fails every copy alike, and the
    first path plus the reason is all the user can act on */
 if (!*told) { ws_write_failed(f, "save the before image of", path, err); *told = 1; }
 return WS_IMAGE_NOT_SAVED;
}

/* The folder whose snapshot limit the pane has said, so a folder hears it once. */
static char ws_snapshot_said_for[WPE_PATH_SIZE];

/**
 * ws_say_snapshot_once - Say in the pane, once for a folder, what a run without git cannot copy.
 * @f: any window of the editor.
 *
 * What the user gets: one short line in the assistant's own pane when the first run of a folder
 * starts without git, before a command can change what the checkpoint did not copy; no window opens.
 */
static void ws_say_snapshot_once(FENSTER *f)
{
 char line[WPE_CK_SENTENCE_MAX];

 if (!strcmp(ws_snapshot_said_for, ck_dir)) return;
 if (wpe_path_copy(ws_snapshot_said_for, sizeof ws_snapshot_said_for, ck_dir) != 0) return;
 if (wpe_ckrec_snapshot_line(line, sizeof line) > 0) wpe_ai_pane_note(f, line);
}

/**
 * ws_checkpoint_snapshot - Take a snapshot checkpoint: copies of the scope files, and the record.
 * @f: any window of the editor; @scope/@nscope: the files the run may touch.
 * Return: 0 when the checkpoint is taken, -1 when it is not (said in the pane).
 *
 * A checkpoint with no before image in it can put nothing back, so it is not
 * taken: leaving it active would open a review that offers a revert over
 * files it could only restore nothing from, and the review's word is what the
 * user believes about the workspace.  Files that were never readable are not
 * counted as wanted: there was nothing of theirs to save, and a run that only
 * creates files still gets a working revert, which needs no before image.
 */
static int ws_checkpoint_snapshot(FENSTER *f, char **scope, int nscope)
{
 int failed = 0, told = 0, readable = 0, have_dir, i;
 ws_checkpoint_sub(ck_leaf, sizeof ck_leaf, WS_CK_IMAGES);
 ck_snapdir[0] = '\0';
 /* without the folder no copy can exist, and the folder's own failure has
    just been reported: the loop stays out rather than repeat it per file */
 have_dir = ws_state_folder_make(f, ck_leaf, ck_snapdir, sizeof ck_snapdir) == 0;
 if (have_dir) ws_ck_claim();
 if (!have_dir) failed = nscope;
 for (i = 0; have_dir && i < nscope; i++) {
  int how = ws_take_before_image(f, scope[i], &told, NULL, WS_IMAGE_AT_CHECKPOINT, NULL, NULL);
  if (how != WS_IMAGE_UNREADABLE) readable++;
  if (how == WS_IMAGE_NOT_SAVED) failed++;
 }
 if (have_dir) ws_ck_index_write();
 ws_watch_dirs(scope, nscope);
 ws_record_side(WPE_CK_THEN);
 ws_say_notes(f, WPE_CK_THEN, "checkpoint");
 if (!have_dir || (readable && ck_n == 0)) {
  ws_root_forget();                 /* no checkpoint: no folder to keep open */
  wpe_ai_trace("checkpoint refused n=%d failed=%d dir=%s", ck_n, failed, ck_snapdir);
  return -1;
 }
 wpe_ai_trace("checkpoint snapshot n=%d failed=%d dir=%s", ck_n, failed, ck_snapdir);
 ck_mode = WS_CK_SNAPSHOT;
 ws_say_snapshot_once(f);
 return 0;
}

/**
 * ws_image_store_ready - Make the folder a checkpoint keeps its before images and modes in.
 * @f: any window of the editor.
 * Return: 0 when the folder is there (ck_snapdir names it), -1 when it could not be made (said in the pane).
 *
 * A snapshot checkpoint has its folder from the start; a git checkpoint makes it at the first
 * before image or recorded mode it must keep.  One folder in either mode, so a file git does not
 * track is copied and restored exactly as a snapshot's files are.
 */
static int ws_image_store_ready(FENSTER *f)
{
 if (ck_leaf[0] && ck_snapdir[0]) return 0;      /* ck_leaf is cleared with the checkpoint, so a stale ck_snapdir is never trusted */
 if (!ck_leaf[0]) ws_checkpoint_sub(ck_leaf, sizeof ck_leaf, WS_CK_MODES_ONLY);
 if (ws_state_folder_make(f, ck_leaf, ck_snapdir, sizeof ck_snapdir) != 0) return -1;
 ws_ck_claim();
 return 0;
}

/* ---- the run that is open, as it stands on disk ------------------------------------------
   From the checkpoint until the run is over and its review is kept whole, the checkpoint's folder holds a
   file (we_ai_openrun.h) that says what was there before and what the run is known to have done since.  An
   editor that ends in the middle, however it ends, writes nothing more: the next one reads this. */

/** The pack of the checkpoint's own objects in the folder, and the most of it that is kept. */
#define WS_OPEN_BASE_LEAF "base"
#define WS_OPEN_BASE_MAX  (64u * 1024u * 1024u)
/** The digests of the files that steered git at the checkpoint. */
#define WS_OPEN_STEER_LEAF "steer"
/** There when he quit after the run was over and git had not told of it: a review left for later, no editor cut off. */
#define WS_OPEN_LEFT_LEAF "left"
/** The permission bits of the files git tracked then (we_ai_bits.h). */
#define WS_OPEN_BITS_LEAF "bits"
/** Which objects those files were. */
#define WS_OPEN_OBJECTS_LEAF "objects"
/** The folders there were then, as a list of we_ai_kept.h with no file. */
#define WS_OPEN_FOLDERS_LEAF "folders"
#define WS_OPEN_NOT_WHOLE \
 "[AI] if the editor is killed during this run, its next start cannot name every file the run changed: what it needs could not be written."
/** A line that the write after it relies on is on the disk before that write. */
enum { WS_OPEN_LATER, WS_OPEN_NOW };

static int ws_open_stands;           /* the file is there and says all that is known: lines are added to it */
static int ws_open_whole;            /* what the next start needs beside it was written too: it alone keeps the review */
static int ws_open_run_over;         /* the run writes no more: the file goes once the review is kept whole */
static int ws_open_rests;            /* nothing of the run is at work: a session waits for his next words */
static int ws_open_rest_said;        /* and the file says so, beside a list that tells all */
static long ws_open_engine;          /* the hosted engine that lives, 0 for none, and which process that is */
static char ws_open_engine_start[WPE_JOURNAL_OWNER_MAX];
static int ws_work_n;                /* the commands and tools of the run at work now */
static WpeOpenRun ws_live;           /* the times this editor's own run was at work, as its file's lines say them */
static void ws_work_say(WpeOpenRunWork work);
static void ws_work_clock(WpeOpenRunClock *c, WpeOpenRunWork work);
static void ws_live_begin(void);

/** The hosted engine's turn: from when its changes may be its own, and whether it told of any tool. */
static struct {
 WpeOpenRunClock from;
 int             has_from, running, reported;
} ws_turn;
static void ws_work_clock(WpeOpenRunClock *c, WpeOpenRunWork work);

/** A run of an editor that ended in the middle, taken up by this one. */
static struct {
 WpeOpenRun run;                     /* what its file says */
 long       pid;                     /* the editor that ended, by the name of its folder */
 WpeKeptList seen;                   /* the list of the last look the other editor made, if it made one: how the run
                                        had left each file then */
 int        left;                    /* he quit that editor after the run: nothing was cut off */
 int        waits;                   /* what it changed was not looked at yet: its list is still to be made */
 int        dated;                   /* a change may be dated against its times of work (we_ai_openrun.h) */
 int        shown;                   /* the review that is held is of such a run */
 int        by_name;                /* what git needs is gone: its files are those the run is known to have written */
 const char *unread;                 /* why it could not be read, in words of its own, or NULL */
 int        lost;                    /* what git needs is gone and no file is known: there is nothing to show, ever */
 int        no_room;                 /* the disk had no room for what git needs: he makes some and opens it again */
} ws_cut;

/** ws_cut_forget - No run that was cut off is held. */
static void ws_cut_forget(void)
{
 wpe_openrun_free(&ws_cut.run);
 wpe_kept_free(&ws_cut.seen);
 ws_cut.left = 0;
 ws_cut.waits = ws_cut.dated = ws_cut.shown = ws_cut.by_name = ws_cut.lost = ws_cut.no_room = 0;
 ws_cut.unread = NULL;
 ws_cut.pid = 0;
}

/**
 * ws_cut_last_sign - When the editor @pid last said that its command was at work in @root (WpeGitLastSignFn).
 *
 * What the user gets: a .git he made after a kill is told from one the command made, by the lines of the open run.
 */
static int ws_cut_last_sign(const char *root, long pid, WpeSeenMoment *last)
{
 const WpeOpenRun *o = &ws_cut.run;
 WpeOpenRunClock now;

 if (!pid || pid != ws_cut.pid || !o->root || strcmp(root, o->root) != 0) return 0;
 ws_work_clock(&now, WPE_OPENRUN_WORKS);
 if (!wpe_openrun_dates_count(o, root, &now)) return 0;
 *last = o->has_over ? o->over : o->span[o->spans - 1].to;
 return o->has_over ? WPE_GIT_SIGN_OVER : WPE_GIT_SIGN_LAST;
}

/** ws_cut_unread - Is a run held that was cut off, and that neither git nor the walk has told the changes of yet? */
static int ws_cut_unread(void)
{
 return ws_cut.waits;
}

static char *ws_hash_steer_text(void);
static char *ws_bits_text(void);
static char *ws_objects_text(void);
static char *ws_folders_text(void);

/** ws_open_path - The path of a file of the open run in the checkpoint's folder.  Return: 0, or -1. */
static int ws_open_path(const char *leaf, char *out, size_t n)
{
 return ck_leaf[0] && ck_snapdir[0] ? wpe_path_join(out, n, ck_snapdir, leaf) : -1;
}

/**
 * ws_open_add - Add lines to the file of the open run.
 * @lines: malloc'd, freed here; NULL or "" adds nothing; @when: WS_OPEN_NOW or WS_OPEN_LATER.
 *
 * What the user gets: a line that cannot be written (a full disk) ends the adding, and what the file does not
 * say is a doubt for the next editor, never a text it takes for the run's.
 */
static void ws_open_add(char *lines, int when)
{
 char path[WPE_PATH_SIZE];

 if (ws_open_stands && lines && lines[0] &&
     (ws_open_path(WPE_OPENRUN_LEAF, path, sizeof path) != 0 ||
      wpe_journal_add(path, lines, strlen(lines), when == WS_OPEN_NOW) != 0)) {
  ws_open_stands = 0;
  wpe_ai_trace("open run: a line could not be added");
 }
 free(lines);
}

/** ws_open_say_path - Say again what the record knows of one path. */
static void ws_open_say_path(const char *path, int when)
{
 if (ws_open_stands) ws_open_add(wpe_ckrec_path_lines(ck_rec, path), when);
}

/** ws_open_real_name - A file's name below the workspace's real one, however it was spelled.  Return: 0, or -1. */
static int ws_open_real_name(const char *path, char *out, size_t n)
{
 const char *rel = ws_workspace_rel(path);

 if (!rel) return wpe_line_path_below(path, ck_rdir) ? wpe_path_copy(out, n, path) : -1;
 return wpe_path_join(out, n, ck_rdir, rel);
}

/** ws_open_say_text - Say what the text with this digest at @path is (WPE_OPENRUN_*). */
static void ws_open_say_text(WpeOpenRunSays says, const char *path, const char *sha)
{
 char real[WPE_PATH_SIZE];

 if (ws_open_stands && sha[0] && ws_open_real_name(path, real, sizeof real) == 0)
  ws_open_add(wpe_openrun_line(says, real, sha), WS_OPEN_LATER);
}

/**
 * ws_open_base_write - Put the pack of the checkpoint's own objects into its folder.
 * Return: 0 when it is there, -1 when it is not (the run is told without it).
 */
static int ws_open_base_write(void)
{
 char from[WPE_PATH_SIZE], to[WPE_PATH_SIZE], *pack;
 WpeReadOutcome ro;
 size_t len = 0;
 int rc;

 if (wpe_contain_room_out(&ws_store, WS_CHECKPOINT_BASE, from, sizeof from) != 0 ||
     ws_open_path(WS_OPEN_BASE_LEAF, to, sizeof to) != 0) return -1;
 pack = wpe_path_read_judged(from, WS_OPEN_BASE_MAX, WPE_READ_WHOLE_OR_REFUSE, &len, &ro);
 if (!pack) return -1;
 rc = len > 0 ? wpe_journal_write_whole(to, pack, len) : -1;
 free(pack);
 return rc;
}

/** ws_open_text - The file as it is first written, malloc'd, or NULL. */
static char *ws_open_text(void)
{
 WpeOpenRun o;

 memset(&o, 0, sizeof o);
 if (wpe_seen_look_name(ck_rdir, 0, &o.folder) != 0) return NULL;
 o.root = ck_rdir;
 o.as = ck_dir;
 if (ck_mode == WS_CK_GIT) {
  o.ref = ck_ref;
  o.alternate = ck_alt_objects;
 }
 o.engine = ws_open_engine;                /* a session's second checkpoint is taken while its engine lives */
 o.engine_start = ws_open_engine_start;
 return wpe_openrun_text(&o, ck_rec);
}

/** ws_open_steer_write - Put the digests of what steers git into the folder.  Return: 0, or -1. */
static int ws_open_steer_write(void)
{
 char path[WPE_PATH_SIZE], *text = ws_hash_steer_text();
 int rc = -1;

 if (text && ws_open_path(WS_OPEN_STEER_LEAF, path, sizeof path) == 0)
  rc = wpe_journal_write_whole(path, text, strlen(text));
 free(text);
 return rc;
}

/** ws_open_objects_write - Put down which objects the files git tracks are, so that the next editor too knows his file in the place of one. */
static void ws_open_objects_write(void)
{
 char path[WPE_PATH_SIZE], *text = ws_objects_text();

 if (text && (ws_open_path(WS_OPEN_OBJECTS_LEAF, path, sizeof path) != 0 || wpe_journal_write_whole(path, text, strlen(text)) != 0))
  wpe_ai_trace("open run: the tracked objects could not be written");
 free(text);
}

/** ws_open_folders_write - Put down which folders there are, so that the next editor too tells those the run makes. */
static void ws_open_folders_write(void)
{
 char path[WPE_PATH_SIZE], *text = ws_folders_text();

 if (text && (ws_open_path(WS_OPEN_FOLDERS_LEAF, path, sizeof path) != 0 || wpe_journal_write_whole(path, text, strlen(text)) != 0))
  wpe_ai_trace("open run: the folders could not be written");
 free(text);
}

/** ws_open_bits_write - Put the permission bits of the files git tracks into the folder.  Return: 0, or -1. */
static int ws_open_bits_write(void)
{
 char path[WPE_PATH_SIZE], *text = ws_bits_text();
 int rc = -1;

 if (text && ws_open_path(WS_OPEN_BITS_LEAF, path, sizeof path) == 0)
  rc = wpe_journal_write_whole(path, text, strlen(text));
 free(text);
 return rc;
}

/**
 * ws_open_gone_begin - Make the file in which the keepers of the run's commands say when the editor went (we_ai_gone.h).
 *
 * What the user gets: also what a command writes in the last second before a kill is known to be the run's.  Without
 * the file that second is a doubt.
 */
static void ws_open_gone_begin(void)
{
 char path[WPE_PATH_SIZE], boot[WPE_JOURNAL_BOOT_MAX], *head;
 int fd = -1;

 wpe_journal_boot(boot, sizeof boot);
 head = wpe_gone_head(strrchr(ck_snapdir, '/') + 1, boot);
 if (head && ws_open_path(WPE_GONE_LEAF, path, sizeof path) == 0 && wpe_journal_write_whole(path, head, strlen(head)) == 0)
  fd = wpe_write_record_open(path);
 free(head);
 if (fd < 0) wpe_ai_trace("open run: the keepers have no file");
 wpe_child_keepers_note(fd);
}

/** ws_open_gone_take - Add to @o, read from @folder, what the keepers said there. */
static void ws_open_gone_take(WpeOpenRun *o, const char *folder)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 const char *why, *leaf = strrchr(folder, '/');
 size_t len;

 if (!leaf || wpe_path_join(path, sizeof path, folder, WPE_GONE_LEAF) != 0 || wpe_journal_read(path, &text, &len, &why) != 0) return;
 if (strlen(text) == len) wpe_openrun_gone_take(o, text, leaf + 1);
 free(text);
}

/**
 * ws_open_begin - The checkpoint is taken: write the file of the run it covers.
 * @f: any window of the editor.
 *
 * What the user gets: from here on no end of the editor, a logout, a kill, a crash or the power, loses the
 * review of what the assistant did.  The file is written last, after what it speaks of.
 */
static void ws_open_begin(FENSTER *f)
{
 char path[WPE_PATH_SIZE], *text;
 int base = 0;

 ws_open_stands = ws_open_whole = ws_open_run_over = ws_open_rest_said = 0;
 ws_live_begin();
 if (ws_image_store_ready(f) != 0 || ws_open_path(WPE_OPENRUN_LEAF, path, sizeof path) != 0) return;
 if (ck_mode == WS_CK_GIT) base = ws_open_base_write();
 if (ck_mode == WS_CK_GIT && ws_open_steer_write() != 0) wpe_ai_trace("open run: what steers git is not whole");
 if (ck_mode == WS_CK_GIT && ws_open_bits_write() != 0) wpe_ai_trace("open run: the permission bits could not be written");
 if (ck_mode == WS_CK_GIT) ws_open_objects_write();
 ws_open_folders_write();
 text = ws_open_text();
 ws_open_stands = text && wpe_journal_write_whole(path, text, strlen(text)) == 0;
 free(text);
 if (ws_open_stands) ws_open_gone_begin();
 wpe_ai_capture_watch_runs(wpe_ai_checkpoint_work);
 if (ws_work_n > 0) ws_work_say(WPE_OPENRUN_BEGINS);        /* a session's next checkpoint, with a tool at work */
 ws_open_whole = ws_open_stands && base == 0;
 if (!ws_open_whole) wpe_ai_pane_note(f, WS_OPEN_NOT_WHOLE);
 wpe_ai_trace("open run stands=%d base=%d", ws_open_stands, base == 0);
}

/**
 * ws_open_end - The run is told in full by the kept list, or was answered: its file goes, and then the pack.
 *
 * In this order: a pack alone is swept with the folder, a file alone would tell of a run that is over.
 */
static void ws_open_end(void)
{
 if (!ck_leaf[0]) return;
 if (ws_open_stands) wpe_ai_trace("open run over");
 ws_open_stands = 0;
 wpe_child_keepers_note(-1);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WPE_OPENRUN_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WPE_GONE_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_BASE_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_STEER_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_LEFT_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_BITS_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_OBJECTS_LEAF);
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_FOLDERS_LEAF);
}

/** ws_open_left_say - He quits and nothing of the run is at work: the next start says that a review was left. */
static void ws_open_left_say(void)
{
 char path[WPE_PATH_SIZE];

 if ((ws_open_run_over || ws_open_rests) && ws_open_path(WS_OPEN_LEFT_LEAF, path, sizeof path) == 0 &&
     wpe_journal_write_whole(path, "\n", 1) != 0)
  wpe_ai_trace("open run: that it was left could not be written");
}

/** ws_open_was_left - Did the editor that had this run end by a Quit, with nothing of the run at work? */
static int ws_open_was_left(void)
{
 char path[WPE_PATH_SIZE];
 WpeSeen s;

 return ws_open_path(WS_OPEN_LEFT_LEAF, path, sizeof path) == 0 && wpe_seen_look_name(path, 0, &s) == 0;
}

/** wpe_ai_checkpoint_run_over - See we_ai.h. */
void wpe_ai_checkpoint_run_over(void)
{
 ws_open_run_over = 1;
}

/** wpe_ai_checkpoint_run_rests - See we_ai.h. */
void wpe_ai_checkpoint_run_rests(void)
{
 ws_open_rests = 1;
}

/** ws_open_rest_say - The kept list is whole: when nothing of the run is at work, the next editor takes the list and not this file. */
static void ws_open_rest_say(void)
{
 int rest = ws_open_rests ? WPE_OPENRUN_RESTS : 0;

 if (ws_open_run_over) rest = WPE_OPENRUN_OVER;
 if (!ws_open_stands || ws_open_rest_said >= rest) return;
 ws_open_add(wpe_openrun_line_quiet(rest), WS_OPEN_LATER);
 ws_open_rest_said = rest;
}

/** ws_open_rest_over - The run may write again, and the list does not tell all any more.  Said before it does. */
static void ws_open_rest_over(void)
{
 if (ws_open_run_over) return;       /* that run writes no more: what stands of it is for its closed folders (ws_kept_tells_all) */
 if (ws_open_rest_said) ws_open_add(wpe_openrun_line_quiet(0), WS_OPEN_NOW);
 if (ws_open_rest_said && !ws_open_stands && ck_kept.n == 0) ws_open_end();      /* it would say that nothing was changed; /runs names the folder */
 ws_open_rests = ws_open_rest_said = 0;
 if (ck_leaf[0]) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_OPEN_LEFT_LEAF);      /* the Quit was called off */
}

/** wpe_ai_checkpoint_engine - See we_ai.h. */
void wpe_ai_checkpoint_engine(long pid)
{
 ws_open_engine = pid;
 if (pid && wpe_journal_program_put(pid, ws_open_engine_start, sizeof ws_open_engine_start) != 0)
  ws_open_engine = 0;                /* nobody could tell it from another process later */
 if (ws_open_stands) ws_open_add(wpe_openrun_line_engine(ws_open_engine, ws_open_engine_start), WS_OPEN_LATER);
}

/* ---- when the run was at work ----
   While a command or a tool of the run is at work the file of the open run says so, once a second: what changed in
   such a time is the run's also when the editor was killed before it looked (we_ai_openrun.h). */

#define WS_WORK_SAY_MS 1000                 /* how often it says that one is still at work */
/** What the seams open-other-boot and open-clock-set make of the clock. */
#define WS_WORK_SEAM_BOOT  "another boot"
#define WS_WORK_SEAM_SET_MS 3600000LL

static int ws_work_timer = WPE_TIMER_NONE;
static int ws_work_lines;                   /* lines said about them, for the seam of the clock */

/** ws_work_clock - The clock now, with the name of this boot. */
static void ws_work_clock(WpeOpenRunClock *c, WpeOpenRunWork work)
{
 char boot[WPE_JOURNAL_BOOT_MAX];

 wpe_openrun_clock(c, work);
 wpe_journal_boot(boot, sizeof boot);
 WPE_FMT_SHOWN(c->boot, "%s", boot);
 if (wpe_test_fault_count(WPE_TEST_FAULT_OPEN_OTHER_BOOT) != 0) WPE_FMT_SHOWN(c->boot, "%s", WS_WORK_SEAM_BOOT);
 if (ws_work_lines > 0 && wpe_test_fault_count(WPE_TEST_FAULT_OPEN_CLOCK_SET) != 0) c->off_ms -= WS_WORK_SEAM_SET_MS;
}

/** ws_work_say - Add the line that says @work now. */
static void ws_work_say(WpeOpenRunWork work)
{
 WpeOpenRunClock c;

 ws_work_clock(&c, work);
 (void)wpe_openrun_work_note(&ws_live, work, &c);      /* also with no file to say it in */
 if (!ws_open_stands) return;
 ws_work_lines++;
 ws_open_add(wpe_openrun_line_work(work, &c), WS_OPEN_LATER);
 wpe_ai_trace("open run work %c", (char)work);
}

/**
 * ws_live_begin - The times of this run start anew, with the moment of its checkpoint as the first.
 *
 * What the user gets: also in a run that started no command, a file he changes after the checkpoint is dated outside
 * the run.  The moment is not said in the open run's file: a next editor asks only what a command or tool did.
 */
static void ws_live_begin(void)
{
 wpe_openrun_free(&ws_live);
 ws_work_clock(&ws_turn.from, WPE_OPENRUN_BEGINS);
 ws_turn.has_from = 1;
 (void)wpe_openrun_work_note(&ws_live, WPE_OPENRUN_BEGINS, &ws_turn.from);
 (void)wpe_openrun_work_note(&ws_live, WPE_OPENRUN_ENDS, &ws_turn.from);
}

/** ws_turn_over - The turn ended: one that told of no tool is a time of work from its beginning to here. */
static void ws_turn_over(void)
{
 WpeOpenRunClock c;

 if (!ws_turn.running) return;
 ws_turn.running = ws_turn.has_from = 0;
 if (ws_turn.reported) return;
 ws_work_clock(&c, WPE_OPENRUN_ENDS);
 (void)wpe_openrun_work_note(&ws_live, WPE_OPENRUN_BEGINS, &ws_turn.from);
 (void)wpe_openrun_work_note(&ws_live, WPE_OPENRUN_ENDS, &c);
}

/** wpe_ai_checkpoint_turn - See we_ai.h. */
void wpe_ai_checkpoint_turn(WpeAiTurn says)
{
 if (says != WPE_AI_TURN_REPORTS) wpe_gitwatch_turn(says == WPE_AI_TURN_BEGINS);   /* a report can come after its turn */
 if (says == WPE_AI_TURN_REPORTS) ws_turn.reported = 1;
 if (says == WPE_AI_TURN_OVER) ws_turn_over();
 if (says != WPE_AI_TURN_BEGINS) return;
 if (!ws_turn.has_from) ws_work_clock(&ws_turn.from, WPE_OPENRUN_BEGINS);
 ws_turn.has_from = ws_turn.running = 1;
 ws_turn.reported = 0;
}

/** ws_work_still - The timer: a command or tool is still at work. */
static void ws_work_still(void *data)
{
 (void)data;
 ws_work_say(WPE_OPENRUN_WORKS);
}

/** wpe_ai_checkpoint_work - See we_ai.h. */
void wpe_ai_checkpoint_work(int begins)
{
 if (begins) {
  if (ws_work_n++ > 0) return;
  ws_work_say(WPE_OPENRUN_BEGINS);
  ws_work_timer = wpe_timer_add(WS_WORK_SAY_MS, 1, ws_work_still, NULL);
  return;
 }
 if (ws_work_n == 0 || --ws_work_n > 0) return;
 if (ws_work_timer > WPE_TIMER_NONE) wpe_timer_del(ws_work_timer);
 ws_work_timer = WPE_TIMER_NONE;
 ws_work_say(WPE_OPENRUN_ENDS);
}

/** What the door knows of a file when it is about to be written, or was just written. */
typedef struct {
 WpeCkThen then;   /* what the checkpoint knows of the path */
 WpeSeen   seen;   /* LISTED: the look the checkpoint took */
 WpeCkWhy  why;    /* UNREAD: why nobody looked */
 WpeSeen   now;    /* the file as it is now; not known when it is not there */
} WsDoorFacts;

/**
 * ws_door_facts - Look at a path once and ask the record what the checkpoint knows of it.
 * @real: the file; @x: receives the facts.
 *
 * What the user gets: the copy is decided by what the checkpoint saw, the same facts the review
 * uses to call a file new, so the two never disagree about a file the run moved and then wrote.
 */
static void ws_door_facts(const char *real, WsDoorFacts *x)
{
 memset(x, 0, sizeof *x);
 if (wpe_seen_look_name(real, 0, &x->now) != 0) memset(&x->now, 0, sizeof x->now);
 x->then = wpe_ckrec_then_of(ck_rec, real, wpe_seen_known(&x->now) ? &x->now : NULL, &x->seen, &x->why);
}

/**
 * ws_door_copy - Copy the file about to be written, or declare that it has no copy.
 * @f: any window of the editor; @real: the file; @x: what ws_door_facts found.
 * Return: WPE_AI_COVER_HELD when a copy is kept now, WPE_AI_COVER_NO_COPY when it is not.
 *
 * What the user gets: an existing file the checkpoint did not copy is copied just before the
 * assistant's first write to it, in a git checkpoint too, so the review shows its diff and `r`
 * puts it back.  A file the checkpoint saw is copied only while it is still that file; a file it
 * never looked at is copied as it stands and the review says the copy is from the first write.
 * A file that cannot be copied is said in the pane (too large, not a plain file) and the review
 * lists it as changed, no copy; a name that is not there yet has nothing to copy and says nothing.
 * The copy is read before the write replaces the file, so it holds the old text.
 */
static WpeAiCover ws_door_copy(FENSTER *f, const char *real, const WsDoorFacts *x)
{
 const WpeSeen *checkpoint_look = x->then == WPE_CK_THEN_LISTED ? &x->seen : NULL;
 WpeSeen taken;
 WpeCkText taken_text;
 int told = 0;
 memset(&taken, 0, sizeof taken);
 memset(&taken_text, 0, sizeof taken_text);
 if (!wpe_seen_known(&x->now) || ws_image_store_ready(f) != 0) {
  wpe_ckrec_declare(ck_rec, real, &x->now);
  ws_open_say_path(real, WS_OPEN_NOW);
  return WPE_AI_COVER_NO_COPY;
 }
 if (ws_take_before_image(f, real, &told, checkpoint_look, WS_IMAGE_AT_WRITE, &taken, &taken_text) != WS_IMAGE_SAVED) {
  wpe_ckrec_declare(ck_rec, real, &x->now);
  ws_open_say_path(real, WS_OPEN_NOW);
  return WPE_AI_COVER_NO_COPY;
 }
 if (x->then == WPE_CK_THEN_UNREAD) wpe_ckrec_then_image_late(ck_rec, real, ck_n - 1, &taken, &taken_text, x->why);
 ws_open_say_path(real, WS_OPEN_NOW);          /* the copy is on the disk, and so is its line, before the write */
 return WPE_AI_COVER_HELD;
}

/* The two halves of the door's question that need what is defined further down: the digest of the
   file as it is (with the review's identities) and the question put to git (with the restore's text). */
static void ws_door_text(const char *real, WpeCkText *now, size_t *size);
static void ws_door_ask_git(const char *real, WpeAiDoor *d);

/** ws_door_reason - Keep the words that say why a text could not be compared, for the sentence the caller makes. */
static void ws_door_reason(WpeAiDoor *d, const char *words)
{
 WPE_FMT_SHOWN(d->reason, "%s", words);
}

/** The words of an old text the editor holds no copy of because the file is too large. */
#define WS_DOOR_TOO_LARGE "the file is too large to copy"

/**
 * ws_door_ask_tool - Put the question of a file git holds to git, once, and ask the record again.
 * @real: the file; @size: its size now; @d: the door's answer; @look: the file's look now.
 *
 * What the user gets: a file over the image limit that no image holds is said as "no copy" at once
 * and for every later write of it, and git is not asked: `r` could not put it back either, and
 * the question would only be slow.  Any other file is asked once, in a wait the user can stop.
 */
static void ws_door_ask_tool(const char *real, size_t size, WpeAiDoor *d, const WpeSeen *look)
{
 if (size > WPE_AI_BEFORE_IMAGE_MAX) {
  wpe_ckrec_then_too_large(ck_rec, real);
  d->old = WPE_CK_OLD_NO_COPY;
  ws_door_reason(d, WS_DOOR_TOO_LARGE);
  return;
 }
 wpe_ai_trace("checkpoint door %s asks git", real);
 ws_door_ask_git(real, d);
 if (d->old == WPE_CK_OLD_ASK_TOOL && !d->stopped)
  d->old = wpe_ckrec_old_text(ck_rec, real, look, &d->now, &d->from);
}

/**
 * ws_door_reason_from_record - Take the cause of a "not compared" answer from the record.
 * @real: the file; @d: the door's answer.
 *
 * What the user gets: a second write of a file git could not be asked about says the same cause
 * as the first one, though git is not asked again.
 */
static void ws_door_reason_from_record(const char *real, WpeAiDoor *d)
{
 const char *why;
 if (d->reason[0] || d->old != WPE_CK_OLD_NOT_CHECKED) return;
 why = wpe_ckrec_old_reason(ck_rec, real);
 if (why[0]) ws_door_reason(d, why);
}

/**
 * ws_door_old_text - Say where the text a write is about to replace is held.
 * @real: the file; @x: what ws_door_facts found; @d: receives the answer.
 *
 * What the user gets: the write that follows knows if `r` can put the file's text back, if it is
 * the text the run itself left, or if nothing holds it, by the bytes and never by a clock.  A file
 * git holds is compared with the very bytes `r` would write, and git is asked once per file, in a
 * wait the user can stop with Esc.  A file over the image limit that no image holds is not sent to
 * git: `r` could not put it back either, and the question would only be slow.
 */
static void ws_door_old_text(const char *real, const WsDoorFacts *x, WpeAiDoor *d)
{
 size_t size = 0;
 ws_door_text(real, &d->now, &size);
 d->asked = 1;
 d->old = wpe_ckrec_old_text(ck_rec, real, &x->now, &d->now, &d->from);
 if (d->old == WPE_CK_OLD_ASK_TOOL) ws_door_ask_tool(real, size, d, &x->now);
 ws_door_reason_from_record(real, d);
}

/**
 * ws_door_cover - Copy the file about to be written when the checkpoint holds no copy of it.
 * @f: any window of the editor; @real: the file; @x: what ws_door_facts found.
 * Return: what the checkpoint does for the file (WPE_AI_COVER_*).
 *
 * What the user gets: see wpe_ai_checkpoint_before_write.
 */
static WpeAiCover ws_door_cover(FENSTER *f, const char *real, const WsDoorFacts *x)
{
 switch (x->then) {
 case WPE_CK_THEN_HELD:   return WPE_AI_COVER_HELD;
 case WPE_CK_THEN_ABSENT: return WPE_AI_COVER_ELSEWHERE;
 case WPE_CK_THEN_LISTED:
 case WPE_CK_THEN_UNREAD: break;
 }
 if (wpe_ckrec_declared(ck_rec, real)) return WPE_AI_COVER_NO_COPY;
 return ws_door_copy(f, real, x);
}

/**
 * wpe_ai_checkpoint_before_write - The door: copy a file before the assistant writes it.
 * @f: any window of the editor; @real: the file about to be written, the place its look resolved;
 * @who: the writer (a trace word); @d: receives what the door found (cover, where the old text is
 * held, whether the user stopped the question to git).
 * Return: what the checkpoint does for the file (WPE_AI_COVER_*), the same as @d->cover.
 *
 * What the user gets: an existing file the assistant is about to overwrite has its old text kept
 * whatever kind of checkpoint the run has, so the review lists it with its diff and `r` restores
 * it; a file the run made stays new; a file that cannot be copied is named in the pane once and
 * listed as changed with no copy.  The door also says where the text the write replaces is held
 * (the checkpoint, the run's own last write, or nowhere), so a later step can leave no copy
 * beside a file `r` can restore.  It never writes the file and never asks the mode of the
 * checkpoint: the record decides.  Called by the write owner just before the bytes go down.
 */
WpeAiCover wpe_ai_checkpoint_before_write(FENSTER *f, const char *real, WpeAiWriter who, WpeAiDoor *d)
{
 WsDoorFacts x;
 memset(d, 0, sizeof *d);
 d->cover = WPE_AI_COVER_NONE;
 if (!ck_mode || !ck_rec) return d->cover;
 ws_ck_unsettle();
 ws_door_facts(real, &x);
 d->cover = ws_door_cover(f, real, &x);
 ws_door_old_text(real, &x, d);
 wpe_ai_trace("checkpoint door %s cover=%d old=%d from=%d stopped=%d writer=%d", real, (int)d->cover,
              (int)d->old, (int)d->from, d->stopped, (int)who);
 if (d->reason[0]) wpe_ai_trace("checkpoint door %s reason: %s", real, d->reason);
 return d->cover;
}

/**
 * ws_note_file_as_written - Keep the file as it is now as the text the run's own write left.
 * @path: the file the writer says it wrote; @sha: the digest of the text the writer put there when
 * it is known without reading the disk (a Write tool's own text), else NULL.
 *
 * What the user gets: for a writer the editor does not write for (the hosted engine), the next
 * write over this very text keeps no copy of it.  With the digest of the text the engine sent, a
 * change of yours made between its write and the moment its result is read is not taken for the
 * engine's text, and is kept at the next write; with none, the file as it is now stands for it.  A
 * file that cannot be read now forgets the old note, so a stale text is never taken for the file's.
 */
static void ws_note_file_as_written(const char *path, const char *sha)
{
 WpeCkText t;
 size_t size;
 if (sha && sha[0]) {
  memset(&t, 0, sizeof t);
  WPE_FMT_SHOWN(t.hex, "%s", sha);
  t.known = 1;
 } else {
  ws_door_text(path, &t, &size);
 }
 wpe_ckrec_wrote(ck_rec, path, &t);
 ws_open_say_text(WPE_OPENRUN_WROTE, path, t.hex);
}

/**
 * ws_declare_changed - List a file as changed, no copy, and say so once in the pane.
 * @f: any window of the editor; @path: the file; @who: the writer (a trace word).
 *
 * A file the checkpoint holds a copy of, or that git holds, needs nothing: the review shows its diff.
 */
static void ws_declare_changed(FENSTER *f, const char *path, WpeAiWriter who)
{
 WsDoorFacts x;
 char line[WPE_AI_REFUSAL_LINE_MAX];
 ws_door_facts(path, &x);
 if (x.then == WPE_CK_THEN_HELD || x.then == WPE_CK_THEN_ABSENT) return;
 if (wpe_ckrec_declared(ck_rec, path)) return;
 wpe_ckrec_declare(ck_rec, path, NULL);
 ws_open_say_path(path, WS_OPEN_LATER);
 if (wpe_ckrec_wrote_sentence(line, sizeof line, path) > 0) wpe_ai_pane_error(f, line);
 wpe_ai_trace("checkpoint wrote %s writer=%d", path, (int)who);
}

/**
 * wpe_ai_checkpoint_wrote - A write the editor learned of after it happened.
 * @f: any window of the editor; @path: the file written; @who: the writer (a trace word); @sha:
 * the digest of the text the writer sent, or NULL (see ws_note_file_as_written).
 *
 * What the user gets: a file written by someone the editor could not copy it before (a hosted
 * engine's own edit) is said in the pane once, and the review lists it as changed with no copy,
 * where it used to be silent.  A file the checkpoint holds a copy of, or that git holds, needs
 * nothing.  Copies nothing: the bytes are already new.  The file as it is now is also kept as the
 * text the engine's own write left, so the engine's next edit of it keeps no copy of that text,
 * and a file the user changed between two edits is told apart by its bytes and is kept.
 */
void wpe_ai_checkpoint_wrote(FENSTER *f, const char *path, WpeAiWriter who, const char *sha)
{
 if (!ck_mode || !ck_rec) return;
 ws_ck_unsettle();
 ws_note_file_as_written(path, sha);
 ws_declare_changed(f, path, who);
}

/**
 * wpe_ai_checkpoint_changed - A file changed that the editor knows nothing of but its name.
 * @f: any window of the editor; @path: the file; @who: the writer (a trace word).
 *
 * What the user gets: the review lists the file as changed, with no copy, and the pane says so once,
 * as for any write the editor learned of afterwards.  Unlike wpe_ai_checkpoint_wrote it does not
 * take the bytes on disk for the text the engine's own write left: whose bytes they are is not
 * known (an edit the user refused, reported as done), so the next write over them keeps the text
 * in a .bak instead of losing the user's own.  A file the checkpoint looked at and that is still
 * the file it looked at did not change: nothing is listed or said, and the answer is 0, so the
 * caller can say the engine's report was only a report.  Any other file is listed, answer 1.
 * Return: 0 when the file is as the checkpoint saw it, 1 otherwise.
 */
int wpe_ai_checkpoint_changed(FENSTER *f, const char *path, WpeAiWriter who)
{
 WsDoorFacts x;
 if (!ck_mode || !ck_rec) return 1;
 ws_door_facts(path, &x);
 if (x.then == WPE_CK_THEN_LISTED && wpe_seen_known(&x.now) &&
     wpe_seen_judge_untouched(&x.seen, &x.now) == WPE_SEEN_SAME) return 0;
 ws_ck_unsettle();
 ws_declare_changed(f, path, who);
 return 1;
}

/* The checkpoint is one family the user waits for: its gits share one box, one Esc and one limit
   (we_ai_wait.c).  Its words are with every other family's, further down. */
static const WpeAiWaitWords ws_words_checkpoint;

#define WS_MS_PER_SECOND 1000
#define WS_NS_PER_MS     1000000

/** ws_now_ms - The monotonic clock, in milliseconds: how long a stopped checkpoint had waited. */
static long ws_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * WS_MS_PER_SECOND + ts.tv_nsec / WS_NS_PER_MS;
}

static int ws_checkpoint_root_begin(FENSTER *f);

/**
 * ws_checkpoint_build - Take the checkpoint inside its wait: the git one, else the snapshot.
 * @f: any window of the editor; @scope/@nscope: the files the run may touch.
 * Return: 0 when it is built, -1 when it is not (refusals that exist today are said in the pane).
 *
 * A wait that was stopped or ran out of time is not a reason to fall to the snapshot: the caller says
 * the stop and clears whatever was built, so the run does not go on with a checkpoint nobody asked for.
 */
static int ws_checkpoint_build(FENSTER *f, char **scope, int nscope)
{
 char q[WS_QUOTED_PATH_SIZE];

 if (ws_checkpoint_root_begin(f) != 0) return -1;
 if (ws_checkpoint_try_git(f, q, sizeof q)) {
  ws_hash_record_then();
  if (!wpe_ai_wait_scope_over()) ws_open_begin(f);
  return 0;
 }
 if (wpe_ai_wait_scope_over()) return -1;     /* stopped or out of time: the snapshot is not taken in git's place */
 if (ws_checkpoint_snapshot(f, scope, nscope) != 0) return -1;
 ws_hash_record_then();
 if (!wpe_ai_wait_scope_over()) ws_open_begin(f);
 return 0;
}

/**
 * ws_checkpoint_root_begin - Hold the workspace folder and begin the record: what every checkpoint starts with.
 * @f: any window of the editor.
 * Return: 0, or -1 when the folder cannot be held (the trace says why).
 */
static int ws_checkpoint_root_begin(FENSTER *f)
{
 char *root = ws_root(f);

 if (wpe_path_copy(ck_dir, sizeof ck_dir, root)) {
  /* a workspace the system cannot hold: no checkpoint, rather than one of a
     cut folder */
  free(root);
  ws_own_run_begin(NULL);
  wpe_ai_trace("checkpoint refused: workspace path too long");
  return -1;
 }
 ws_strip_slash(ck_dir);
 ws_own_run_begin(ck_dir);
 wpe_contain_root_set(ck_dir);     /* the sandboxed git works in this folder too */
 wpe_ai_apply_replay_workspace(f); /* the first git of the editor looks at what a killed editor left here */
 free(root);
 if (ws_record_root() != 0) return -1;
 ck_rec = ws_new_record();
 if (ck_rec) wpe_ckrec_hold_root(ck_rec, ck_dir);
 if (!ck_rec) {
  ws_root_forget();
  wpe_ai_trace("checkpoint refused: no memory for the record");
  return -1;
 }
 return 0;
}

/**
 * ws_checkpoint_stopped - Say how a checkpoint that did not finish its wait ended, in the trace.
 * @how: WPE_AI_WAIT_STOPPED, _LATE or _ENDING; @began: ws_now_ms when it began.
 * Return: WPE_AI_CK_LATE for the limit, else WPE_AI_CK_STOPPED (the editor's end too: nothing is said then).
 */
static int ws_checkpoint_stopped(int how, long began)
{
 const char *by = "key";

 if (how == WPE_AI_WAIT_LATE) by = "limit";
 else if (how == WPE_AI_WAIT_ENDING) by = "end";
 wpe_ai_trace("checkpoint stopped by=%s after=%ld", by, ws_now_ms() - began);
 return how == WPE_AI_WAIT_LATE ? WPE_AI_CK_LATE : WPE_AI_CK_STOPPED;
}

/**
 * wpe_ai_checkpoint_create - Take the checkpoint a run is covered by, in a wait the user can stop.
 * @f: any window of the editor; @scope/@nscope: the files the run may touch.
 * Return: WPE_AI_CK_TAKEN, WPE_AI_CK_NOT_TAKEN (every refusal there ever was, said in the pane),
 * WPE_AI_CK_STOPPED (Esc, or the editor's end) or WPE_AI_CK_LATE (git ran past the tool limit).
 *
 * What the user gets: a git that is slow shows "taking the checkpoint" after a second and one Esc stops
 * it; a git that never answers is cut at the tool limit.  After either the checkpoint is not left half
 * made and the caller does not go on without one: the run is not started, the write is not made.  Alt-X
 * meanwhile does not throw the task he typed away: the quit asks when the checkpoint is taken, and after
 * Cancel the task starts.
 */
int wpe_ai_checkpoint_create(FENSTER *f, char **scope, int nscope)
{
 WpeAiWaitScope wait;
 long began = ws_now_ms();
 int built, how;

 if (wpe_ai_changeset_unseen()) (void)wpe_ai_changeset_keep(f, 0);   /* its caller shows it first; what it could not show, the next start does */
 wpe_ai_checkpoint_end();                      /* the run before is over: its folder goes unless changes wait in it */
 ck_clear();
 ck_serial++;
 wpe_ai_wait_scope_enter(&wait, &ws_words_checkpoint, WPE_AI_WAIT_LEAVE_AFTER);
 built =ws_checkpoint_build(f, scope, nscope);
 how = wpe_ai_wait_scope_leave(&wait);
 if (how == WPE_AI_WAIT_WHOLE && built != 0) ws_ck_abandon();   /* nothing was taken, so nothing waits in its folder */
 if (how == WPE_AI_WAIT_WHOLE) return built == 0 ? WPE_AI_CK_TAKEN : WPE_AI_CK_NOT_TAKEN;
 ws_ck_abandon();
 ck_clear();                               /* whatever was built before the stop: a half checkpoint is none */
 return ws_checkpoint_stopped(how, began);
}

/* ===================== the assistant's writes ============================ */

/* How many digits a recorded mode needs (07777 is four, plus the newline), and
   the room for the name of a record's file below the checkpoint's folder. */
#define WS_MODE_TEXT_MAX 16
#define WS_MODE_LEAF_MAX (WS_LEAF_MAX + 32)
#define WS_MODE_LEAF_FMT "m%d.mode"
/* The whole record: the bits and the file's name, each of whose bytes may be escaped. */
#define WS_MODE_RECORD_MAX (WS_MODE_TEXT_MAX + 2 * WPE_PATH_SIZE)
/* The twelve permission bits: the nine, setuid, setgid and sticky. */
#define WS_MODE_BITS 07777

/**
 * ws_mode_of_file - The twelve permission bits a file has, read from the file itself.
 * @real: the file, already resolved; @mode: receives the bits.
 * Return: 0, or -1 when it cannot be read or is not a regular file.
 *
 * The read owner opens the file: the name is looked at first without
 * following a link, so a device is never opened, and the file is then opened
 * without following a link and without waiting.  The bits come from the
 * descriptor, never from a name looked up separately, which is the mode of a
 * link when a link took the place.  The descriptor is judged against the
 * look at the name: a file that took the name in between, even one with the
 * same number, is not the file seen and its bits are not recorded.
 */
static int ws_mode_of_file(const char *real, mode_t *mode)
{
 WpeSeen named;
 WpeReadAsk ask;
 WpeReadOutcome o;
 int fd;
 if (wpe_seen_look_name(real, 0, &named) != 0) return -1;
 ask = WPE_READ_ASK_JUDGED(WS_READ_WHAT, WPE_AI_BEFORE_IMAGE_MAX, WPE_READ_CUT, &named);
 fd = wpe_read_open(real, &ask, &o);
 if (fd < 0) return -1;
 close(fd);
 *mode = o.mode & WS_MODE_BITS;
 return 0;
}

/**
 * ws_mode_record - Remember a file's permission bits before the assistant's first write to it.
 * @f: any window of the editor; @real: the file the write will change, resolved.
 *
 * What the user gains: a revert puts back the bits the file had, a setgid
 * program still a program, never the mode git would give a new file.  The bits
 * are read from the file just before the run's first write to it and kept in
 * a record under the state folder; a file that is not there yet has nothing to
 * record, and a file the run only changes by a command has no record, so a
 * revert leaves its bits alone.  Only a run with a checkpoint records.
 */
static void ws_mode_record(FENSTER *f, const char *real)
{
 char leaf[WS_MODE_LEAF_MAX], *text;
 WpeWriteOutcome wo;
 WpeFmtText t;
 mode_t mode;
 int rc;
 if (!ck_mode || ws_list_has(ck_mode_paths, ck_mode_n, real)) return;
 if (ws_mode_of_file(real, &mode) != 0 || ws_image_store_ready(f) != 0) return;
 snprintf(leaf, sizeof leaf, WS_MODE_LEAF_FMT, ck_mode_n);
 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, "%o", (unsigned)mode);
 wpe_line_add_word(&t, real);                /* for the next editor, when this one ends before the review */
 wpe_fmt_add(&t, "\n");
 text = wpe_fmt_end_heap(&t, NULL);
 if (!text) return;
 rc = ws_write_state_file(ck_leaf, leaf, text, &wo);
 free(text);
 if (rc != 0) {
  ws_write_failed(f, "record the permissions of", real, errno);
  return;
 }
 ws_list_push(&ck_mode_paths, &ck_mode_n, &ck_mode_cap, ws_strdup(real));
}

/** ws_mode_names_read - Learn again which file each record of permission bits in the folder is of, up to the first that is none. */
static void ws_mode_names_read(void)
{
 char leaf[WS_MODE_LEAF_MAX], path[WPE_PATH_SIZE], *text, *end;
 int whole = 1;

 while (whole) {
  WpeLine l;

  if (WPE_FMT_WHOLE(leaf, WS_MODE_LEAF_FMT, ck_mode_n) != WPE_FMT_OK || ws_state_file_path(ck_leaf, leaf, path, sizeof path) != 0) return;
  text = ws_read_file(path, WS_MODE_RECORD_MAX);
  end = text ? strchr(text, '\n') : NULL;
  if (!end) { free(text); return; }
  *end = '\0';
  whole = wpe_line_begin(&l, ck_rdir, NULL, text) == 0;
  if (whole) {
   const char *name;

   (void)wpe_line_word(&l);                  /* the bits: ws_mode_recorded reads them */
   name = wpe_line_path(&l);
   whole = wpe_line_whole(&l);
   if (whole) ws_list_push(&ck_mode_paths, &ck_mode_n, &ck_mode_cap, ws_strdup(name));
  }
  wpe_line_end(&l);
  free(text);
 }
}

/**
 * ws_mode_recorded - The permission bits recorded for a file before the assistant wrote it.
 * @real: the file, resolved.
 * Return: the twelve bits, or WPE_WRITE_NO_RECORDED_MODE when none was recorded
 * or the record cannot be read: the revert then keeps the file's own bits.
 */
static mode_t ws_kept_mode(const char *real);

static mode_t ws_mode_recorded(const char *real)
{
 char leaf[WS_MODE_LEAF_MAX], path[WPE_PATH_SIZE], *text, *end;
 unsigned long bits;
 mode_t then;
 int i;
 if (ws_bits_of_his(real, &then)) return then;
 if (ck_mode == WS_CK_KEPT) return ws_kept_mode(real);
 for (i = 0; i < ck_mode_n; i++) if (!strcmp(ck_mode_paths[i], real)) break;
 if (i == ck_mode_n) return ws_bits_then(real, &then) ? then : WPE_WRITE_NO_RECORDED_MODE;
 snprintf(leaf, sizeof leaf, WS_MODE_LEAF_FMT, i);
 if (ws_state_file_path(ck_leaf, leaf, path, sizeof path) != 0) return WPE_WRITE_NO_RECORDED_MODE;
 text = ws_read_file(path, WS_MODE_TEXT_MAX);
 if (!text) return WPE_WRITE_NO_RECORDED_MODE;
 bits = strtoul(text, &end, 8);
 if (end == text || bits > WS_MODE_BITS) bits = WPE_WRITE_NO_RECORDED_MODE;
 free(text);
 return (mode_t)bits;
}

/**
 * ws_write_keeps_copy - Does this answer of the door leave the old text in no file but a copy?
 * @old: where the door found the old text.
 * Return: 1 when the write must keep the text in a `.bak` of its own.
 */
static int ws_write_keeps_copy(WpeCkOld old)
{
 switch (old) {
 case WPE_CK_OLD_NOTHING:
 case WPE_CK_OLD_HELD:
 case WPE_CK_OLD_OWN:
  return 0;
 case WPE_CK_OLD_EDITED:
 case WPE_CK_OLD_MADE:
 case WPE_CK_OLD_NO_COPY:
 case WPE_CK_OLD_NOT_CHECKED:
 case WPE_CK_OLD_ASK_TOOL:
  return 1;
 }
 return 1;
}

/** ws_write_is_held - Is the old text held by the checkpoint or by the run's own last write? */
static int ws_write_is_held(WpeCkOld old)
{
 return old == WPE_CK_OLD_HELD || old == WPE_CK_OLD_OWN;
}

/** What the door's answer makes of one assistant write: how it is made and what it must check. */
typedef struct {
 int            flags;     /* for wpe_write_save_text */
 WpeWriteExpect expect;    /* what the caller saw, with the held text's digest and the kept-copy mark */
 int            keeps;     /* the write leaves the old text in a copy of its own */
 WpeCkOld       old;       /* the answer the copy is named after (ASK_TOOL is NOT_CHECKED here) */
} WsWritePlan;

/**
 * ws_write_plan - Decide how a write is made from where its old text is held.
 * @real: the file; @x: what the look saw (NULL: nothing is compared); @d: the door's answer;
 * @p: receives the plan.
 *
 * What the user gets: a write over a text the checkpoint or the run's own last write holds leaves
 * no `.bak` and touches none; a write over a text nothing else holds is a Save that must keep it
 * in `<file>.ai-bak`, never in the `t.bak` of F2, and is refused when that copy cannot be made.  A
 * write that names a copy the run kept is refused.  A run with no checkpoint writes as a Save.
 */
static void ws_write_plan(const char *real, const WpeWriteExpect *x, const WpeAiDoor *d, WsWritePlan *p)
{
 memset(p, 0, sizeof *p);
 if (x) p->expect = *x;
 p->flags = WPE_WRITE_NOFOLLOW;
 p->old = d->old == WPE_CK_OLD_ASK_TOOL ? WPE_CK_OLD_NOT_CHECKED : d->old;
 if (ck_mode && ck_rec) p->expect.target_is_kept_copy = wpe_ckrec_kept_is(ck_rec, real);
 if (!d->asked) return;
 if (ws_write_is_held(d->old)) {
  p->flags |= WPE_WRITE_OLD_TEXT_HELD;
  p->expect.old_text.known = d->now.known;
  WPE_FMT_SHOWN(p->expect.old_text.hex, "%s", d->now.hex);
  return;
 }
 p->keeps = ws_write_keeps_copy(d->old);
 if (p->keeps) p->flags |= WPE_WRITE_BACKUP_WHOLE_NAME | WPE_WRITE_BACKUP_REQUIRED;
}

/**
 * ws_say_kept_copy - Say once in the pane where the old text of a file went.
 * @f: any window of the editor; @real: the file; @bak: the copy; @d: the door's answer.
 */
static void ws_say_kept_copy(FENSTER *f, const char *real, const char *bak, const WpeAiDoor *d)
{
 char line[WPE_CK_SENTENCE_MAX];
 if (wpe_ckrec_kept_sentence(line, sizeof line, d->old, d->from, real, bak, d->reason) > 0)
  wpe_ai_pane_error(f, line);
}

/**
 * ws_kept_copy_note - Remember a copy that an assistant write left beside a file.
 * @f: any window of the editor; @real: the file written; @o: the write's outcome; @p: the plan;
 * @d: the door's answer; @say: 1 to tell the pane where the old text went.
 *
 * The review, the created-file detection and the revert skip exactly the copies noted here
 * (ws_is_run_backup), and the review row of the file names its copy.  Only a run with a checkpoint
 * notes.  A copy that stays after a write that failed is noted too, so the review never lists it.
 */
static void ws_kept_copy_note(FENSTER *f, const char *real, const WpeWriteOutcome *o, const WsWritePlan *p,
                              const WpeAiDoor *d, int say)
{
 if (!ck_mode || !ck_rec || !o->bak_path[0]) return;
 wpe_ckrec_kept(ck_rec, o->bak_path, real, p->old, d->from, d->reason);
 ws_open_say_path(real, WS_OPEN_LATER);
 if (say && p->keeps) ws_say_kept_copy(f, real, o->bak_path, d);
}

/**
 * ws_note_written - Keep the digest of the text the run's own write left in the file.
 * @real: the file; @o: the write's outcome (WRITTEN).
 *
 * What the user gets: the run's next write over its own text keeps no copy of it, and a file
 * somebody changed since is told apart by its bytes.
 */
static void ws_note_written(const char *real, const WpeWriteOutcome *o)
{
 WpeCkText t;
 if (!ck_mode || !ck_rec) return;
 memset(&t, 0, sizeof t);
 t.known = o->wrote.known;
 WPE_FMT_SHOWN(t.hex, "%s", o->wrote.hex);
 wpe_ckrec_wrote(ck_rec, real, &t);
 ws_open_say_text(WPE_OPENRUN_WROTE, real, t.hex);
}

/**
 * ws_own_copy_name - The name the write will give its own safety copy.
 * @real: the file; @p: the plan; @own/@n: receive the name.
 * Return: 0 when the write makes such a copy (it holds its old text elsewhere), else -1.
 */
static int ws_own_copy_name(const char *real, const WsWritePlan *p, char *own, size_t n)
{
 if (!(p->flags & WPE_WRITE_OLD_TEXT_HELD)) return -1;
 return wpe_write_assistant_copy_name(real, p->flags, own, n);
}

/**
 * ws_note_own_copy - Tell the review which safety copy a held-text write is about to make.
 * @real: the file; @p: the plan.
 *
 * What the user gets: the editor's own copy beside a file, which exists only while a write is
 * going on, is not a row of the review.  Only a name with nothing at it is noted: a file already
 * there is a leftover of an editor that was killed in the middle of a write, and it stays a row
 * the user sees, never hidden by this note.
 */
static void ws_note_own_copy(const char *real, const WsWritePlan *p)
{
 char own[WPE_PATH_SIZE];
 WpeSeen there;
 if (ws_own_copy_name(real, p, own, sizeof own) != 0) return;
 if (wpe_seen_look_name(own, 0, &there) == 0) return;
 wpe_own_made(own);
}

/**
 * ws_forget_own_copy - The write is over: the safety copy's name is hidden no longer.
 * @real: the file; @p: the plan.
 *
 * What the user gets: a copy that could not be taken away (a put-back that failed) and anything a
 * later step puts at that name are seen by the review as what they are, never hidden by a note that
 * was made for the length of the write.
 */
static void ws_forget_own_copy(const char *real, const WsWritePlan *p)
{
 char own[WPE_PATH_SIZE];
 if (ws_own_copy_name(real, p, own, sizeof own) == 0) wpe_own_unmade(own);
}

/**
 * ws_window_of_file - The open window that holds a file the assistant is about to write.
 * @f: any window of the editor; @real: the file, resolved; @x: what the look found there.
 * Return: the window, or NULL when none is open on it.
 *
 * Found by name first and then by the file's identity, so a window opened
 * through another spelling of the path (a link, a hard link) is the same
 * window.  A file that cannot be proven the window's, nor another, still
 * finds its window (wpe_write_identity_may_be): the window's own guard then
 * asks the user, and the window is not lost.
 */
static FENSTER *ws_window_of_file(FENSTER *f, const char *real, const WpeWriteExpect *x)
{
 FENSTER *w = ws_find_window(f, real);
 int i;
 if (w || !x || !x->exists) return w;
 for (i = f->ed->mxedt; i > 0; i--) {
  FENSTER *c = f->ed->f[i];
  if (ws_is_real_file_window(c) && wpe_write_identity_may_be(&c->file_id, &x->seen)) return c;
 }
 return NULL;
}

/** wpe_ai_window_of_file - The open window on the file a write goes to, or NULL.  @f: any window; @real, @x: as the look saw it. */
FENSTER *wpe_ai_window_of_file(FENSTER *f, const char *real, const WpeWriteExpect *x)
{
 return ws_window_of_file(f, real, x);
}

/**
 * wpe_ai_window_file_state - Was the file an open window read replaced or changed on disk?
 * @f: any window of the editor; @real: the place the look resolved; @x: what
 * the look saw there.
 * Return: WPE_AI_WINDOW_FILE_REPLACED when a window is open on that place and
 * the file there now is another file than the one the window read,
 * WPE_AI_WINDOW_FILE_CHANGED when it is not proven to be that file nor another
 * (touched since, on a system or file system with no birth time),
 * WPE_AI_WINDOW_FILE_UNCHANGED otherwise (no window, no file, the same file).
 *
 * What the user gets: before the assistant's write, the editor can say in the
 * one box it shows under ask that the file under the window's name is another
 * one, or may be, instead of asking about it in a second box afterwards, and
 * the box says only what is known: "replaced" for another file, "changed or
 * replaced" when the judge cannot tell.
 */
WpeAiWindowFile wpe_ai_window_file_state(FENSTER *f, const char *real, const WpeWriteExpect *x)
{
 FENSTER *w = ws_window_of_file(f, real, x);
 if (!w || !x || !x->judged || !x->exists || !wpe_seen_known(&w->file_id))
  return WPE_AI_WINDOW_FILE_UNCHANGED;
 switch (wpe_seen_judge(&w->file_id, &x->seen)) {
 case WPE_SEEN_SAME:   return WPE_AI_WINDOW_FILE_UNCHANGED;
 case WPE_SEEN_OTHER:  return WPE_AI_WINDOW_FILE_REPLACED;
 default:              return WPE_AI_WINDOW_FILE_CHANGED;
 }
}

/**
 * ws_file_bom - Does the file the assistant writes have a byte order mark?
 * @w: the window open on the file, or NULL; @real: the file; @x: what the
 * look saw there.
 *
 * What the user gets: the mark is the window's when one holds the file (the
 * user may have dropped it with File > UTF-8 BOM), else the file's own on the
 * disk, so a write of a file no window holds keeps it as a Save would.
 * Return: E_BOM_HAD or E_BOM_NONE.
 */
static int ws_file_bom(FENSTER *w, const char *real, const WpeWriteExpect *x)
{
 BUFFER *b = NULL;
 WpeReadOutcome o;
 char *head;
 int bom = E_BOM_NONE;

 if (w)
  b = e_window_text(w);
 if (b)
  return b->bom;
 if (w || !x || !x->exists)
  return E_BOM_NONE;
 head = wpe_path_read_judged(real, E_EOL_SIGNATURE_BYTES, WPE_READ_CUT, NULL, &o);
 if (head && e_eol_signature_len(head) > 0)
  bom = E_BOM_HAD;
 free(head);
 return bom;
}

/**
 * wpe_ai_signed_write_text - The assistant's whole text for a file, with the
 * file's byte order mark first.
 * @f: any window of the editor; @real/@x: the place the look resolved and
 * what it saw there; @text: the model's text; @made: receives a malloc'd
 * copy that starts with the mark, or NULL when @text goes as it is.
 *
 * What the user gets: the box under ask shows the bytes the write puts in
 * the file, so a first line the model left alone but wrote without the mark
 * is not shown as changed, and the write keeps the mark, as a Save does.
 * Return: 0, or -1 when memory ran out.
 */
int wpe_ai_signed_write_text(FENSTER *f, const char *real, const WpeWriteExpect *x,
                             const char *text, char **made)
{
 FENSTER *w = ws_window_of_file(f, real, x);

 return e_eol_signed_text(ws_file_bom(w, real, x), text, made);
}

/**
 * wpe_ai_write_judged_file - Put the assistant's text in the file the scope judged: a Save.
 * @f: any window of the editor; @real: the place the look resolved, written
 * exactly as it is and never resolved again; @text: the file's whole new
 * content; @x: what the look saw there; @o: receives the outcome.
 *
 * What the user gains: an approved write is a Save, as the editor's own.  When
 * the checkpoint (or the run's own last write) holds the text the write
 * replaces, no .bak is left beside the file and none is touched; when nothing
 * else holds it, it is kept in `<file>.ai-bak` (t.c becomes t.c.ai-bak, never the
 * t.bak of F2), the pane says where once, and a write that cannot keep it is
 * refused.  The file keeps its inode, its other
 * names and its setuid, setgid and sticky bits, and a bit the system would not
 * keep is named.  It goes where the box said it would, into the file the box
 * was about: a link put in the last place, another file swapped in, or a name
 * the file gained while the question was up refuses the write with nothing
 * changed.  When a window is open on the file its identity is passed, so a
 * file that is not the one the window read is refused as a Save refuses it.
 * Before the run's first write to a file its permission bits are recorded for
 * the revert, the file is copied when the checkpoint holds no copy of it (the
 * door, wpe_ai_checkpoint_before_write: git's checkpoint too), and a copy kept
 * is noted, so the review never lists it and the revert never removes it.  A name
 * that is a copy the run kept is never written.  When the
 * user stops the door's question to git (Esc), nothing is written and the result
 * is WPE_AI_WRITE_STOPPED, so the run ends where the user stopped it.
 *
 * When the window's file was replaced on disk by another plain file of the
 * user's own, the first pass (@asked NULL) writes nothing and sets
 * @o->ask_overwrite with the file in @o->asked, so the caller can ask, as
 * Save does; the pass after a Yes gives that identity back in @asked and
 * writes the text as a copy, and the window follows the file now there.
 * With no window open on the file there is no one to ask and a file under
 * the name is the file.  A file with a byte order mark (ws_file_bom) is
 * written with it, though the model's text lacks it (e_eol_signed_text).
 * Return: 0 when the file holds @text, -1 when not (@o says why, or says
 * to ask).
 */
int wpe_ai_write_judged_file(FENSTER *f, const char *real, const char *text,
                             const WpeWriteExpect *x, const WpeFileIdentity *asked,
                             WpeWriteOutcome *o)
{
 FENSTER *w = ws_window_of_file(f, real, x);
 WpeAiDoor door;
 WsWritePlan plan;
 char *made = NULL;
 int rc;

 if (e_eol_signed_text(ws_file_bom(w, real, x), text, &made) != 0)
 {
  memset(o, 0, sizeof *o);
  o->err = ENOMEM;
  return -1;
 }
 if (made)
  text = made;
 ws_mode_record(f, real);
 wpe_ai_checkpoint_before_write(f, real, WPE_AI_WRITER_TOOL, &door);
 if (door.stopped)
 {
  free(made);
  return WPE_AI_WRITE_STOPPED;
 }
 ws_write_plan(real, x, &door, &plan);
 ws_note_own_copy(real, &plan);
 if (w)
  rc = wpe_write_save_text_ask(real, text, &w->file_id, plan.flags, asked, &plan.expect, o);
 else
  rc = wpe_write_save_text(real, text, NULL, plan.flags, &plan.expect, o);
 ws_forget_own_copy(real, &plan);
 ws_kept_copy_note(f, real, o, &plan, &door, rc == 0);
 if (rc == 0) ws_note_written(real, o);
 if (rc == 0 && w) wpe_write_window_wrote_file(w, &o->written, o->byte_sum);
 free(made);
 return rc;
}

/**
 * ws_unkept_refusal - The words of a write refused because the copy of its old text could not be made.
 * @real: the file; @o: the outcome (the cause is its backup_err, else its err); @out/@n: receive the sentence.
 * Return: the bytes written.
 *
 * What the user gets: the line names the copy that could not be made and what to do for that cause.
 */
static int ws_unkept_refusal(const char *real, const WpeWriteOutcome *o, char *out, size_t n)
{
 char bak[WPE_PATH_SIZE];
 int why = o->backup_err ? o->backup_err : o->err;
 if (wpe_write_assistant_copy_name(real, WPE_WRITE_BACKUP_WHOLE_NAME, bak, sizeof bak) != 0) WPE_FMT_SHOWN(bak, "%s", real);
 return wpe_ckrec_unkept_sentence(out, n, real, bak, strerror(why), why);
}

/**
 * wpe_ai_write_refused_words - The words of a refusal that the checkpoint's record owns.
 * @real: the file the write named; @o: the outcome of the write that failed; @out/@n: receive the
 * sentence.
 * Return: the bytes written, 0 when the refusal is the write owner's own (use its words).
 *
 * What the user gets: a write over your text is refused with a line that says which file holds
 * your text, or that its copy could not be made and what to do, instead of a general failure.
 */
int wpe_ai_write_refused_words(const char *real, const WpeWriteOutcome *o, char *out, size_t n)
{
 if (!ck_mode || !ck_rec) return 0;
 if (o->kept_copy_target)
  return wpe_ckrec_kept_target_sentence(out, n, real, wpe_ckrec_kept_file(ck_rec, real));
 if (!o->copy_required_unmade) return 0;
 return ws_unkept_refusal(real, o, out, n);
}

/**
 * ws_hosted_refused - The words of a hosted write the editor will not allow.
 * @real: the file; @o: the outcome of the copy that failed; @out/@n: receive the sentence.
 *
 * What the user gets: the engine and the pane read the same line, which says nothing was written
 * and what to do, instead of "Denied by the user" for a refusal the user never made.
 */
static void ws_hosted_refused(const char *real, const WpeWriteOutcome *o, char *out, size_t n)
{
 if (wpe_ai_write_refused_words(real, o, out, n) > 0) return;
 if (n == 0) return;
 (void)wpe_fmt_shown(out, n, "Cannot write %s: the text it has now could not be kept (%s).  Nothing was written.",
                     real, strerror(o->err));
}

/**
 * ws_hosted_keep - Keep the old text of a file the hosted engine is about to write, in its copy.
 * @f: any window of the editor; @real: the file; @plan: how the door's answer says it is kept;
 * @d: the door's answer; @words: receives the refusal.
 * Return: 1 when the copy is made, 0 when the engine's write must be refused (@words says why).
 */
static int ws_hosted_keep(FENSTER *f, const char *real, const WsWritePlan *plan, const WpeAiDoor *d,
                          char *words, size_t n)
{
 WpeWriteOutcome o;
 int rc = wpe_write_keep_old_text(real, plan->flags, NULL, &o);
 ws_kept_copy_note(f, real, &o, plan, d, rc == 0);
 if (rc == 0) return 1;
 ws_hosted_refused(real, &o, words, n);
 return 0;
}

/**
 * wpe_ai_hosted_write_allowed - The hosted engine asks to write a file: keep its old text, or refuse.
 * @f: any window of the editor; @real: the file about to be written, the place its look resolved;
 * @words: receives the sentence of a refusal (the caller starts it empty and it is left alone when
 * the write is allowed); @n: its size.
 * Return: 1 when the engine may write (the old text is held by the checkpoint, by the engine's own
 * last write, or now by a copy), 0 when it may not (@words says why and nothing was touched).
 *
 * What the user gets: the same promise as for the editor's own tools.  A text the checkpoint or
 * the engine's own last write holds leaves no `.bak` and touches none; a text nothing else holds
 * (an edit of yours during the run, a file too large to copy) is kept in `<file>.ai-bak` before the
 * engine writes, and the pane says where once.  The engine never writes onto a copy the run kept,
 * and when the copy cannot be made, or the user stops the question to git (Esc), it is told no with
 * the reason, not "Denied by the user".  Called inside the permission step, under its guard: git's
 * wait runs the loop, and the guard keeps the timers of the hosted turn from ending it meanwhile.
 */
int wpe_ai_hosted_write_allowed(FENSTER *f, const char *real, char *words, size_t n)
{
 WpeAiDoor door;
 WsWritePlan plan;
 wpe_ai_checkpoint_before_write(f, real, WPE_AI_WRITER_HOSTED, &door);
 if (door.stopped) {
  if (n > 0)
   (void)wpe_fmt_shown(words, n, "Cannot write %s: the run was stopped while the file was checked "
                       "against the checkpoint.  Nothing was written.", real);
  return 0;
 }
 ws_write_plan(real, NULL, &door, &plan);
 if (plan.expect.target_is_kept_copy) {
  wpe_ckrec_kept_target_sentence(words, n, real, wpe_ckrec_kept_file(ck_rec, real));
  return 0;
 }
 if (!plan.keeps) return 1;
 return ws_hosted_keep(f, real, &plan, &door, words, n);
}

/* ===================== changeset ========================================= */

/** What a file was when the review read it, and what `c` must find again.  A file is
    identified by its bytes (a SHA-256), what it is, and its executable bit. */
typedef enum {
 WS_ID_UNREAD,      /* not read (the review was not a git review, or the row has no file) */
 WS_ID_FILE,        /* a regular file */
 WS_ID_LINK,        /* a link: the digest is of the bytes of its target */
 WS_ID_GONE,        /* nothing is at the name */
 WS_ID_OTHER,       /* a folder, a pipe, a device: nothing the commit can hold */
 WS_ID_CHANGING     /* the file changed while the review was built, WS_ROW_READ_TRIES times */
} WsIdKind;
typedef struct {
 WsIdKind        what;
 int             exec;
 char            sha[WPE_RUNHASH_HEX];
 WpeSeen         seen;    /* the object's look (number, change time, size): a write put back leaves its trace here */
} WsIdent;

/** One row of the review.  @kind is what the record says about the path
    (STAYED for an edit, whose rows come from a diff). */
typedef struct {
 char *path; int line; char *text; WpeCkVerdictKind kind;
 int   folder;            /* a row about the bits of a folder: r opens it before the files in it, or closes it after them */
} ws_change;

/**
 * ws_is_run_backup - Is this file a .bak that one of the assistant's writes made?
 * @path: a file as the review or the revert names it.
 *
 * What the user gains: the .bak copies the assistant's writes leave beside
 * your files (the price of a write being a Save) are not listed as new files
 * of the run, are not offered for removal, and a revert never takes one away.
 * Only the exact files the writes reported are meant, never a name that
 * merely ends in .bak: a backup of yours stays yours.  The path is compared
 * as spelled and as it resolves, the way the write recorded it.
 * Return: 1 when a write of this run made it.
 */
static int ws_is_run_backup(const char *path)
{
 char real[WPE_PATH_RESOLVED_MAX];
 if (!ck_rec || !path) return 0;
 if (wpe_ckrec_kept_is(ck_rec, path)) return 1;
 if (wpe_path_resolve(path, real, sizeof real) != WPE_PATH_RESOLVED) return 0;
 return wpe_ckrec_kept_is(ck_rec, real);
}

/**
 * ws_row_text - The words of a review row, with where the old text of the file was kept, if it was.
 * @path: the file; @text: the row's own words; @out/@n: receive the row.
 * Return: @out.
 *
 * What the user gets: at the moment of pressing `r` the row says that a copy of the text the file
 * had just before an assistant write is beside it, so the one text `r` does not bring back is not
 * forgotten.
 */
static const char *ws_row_text(const char *path, const char *text, char *out, size_t n)
{
 char note[WPE_PATH_SIZE + 40];
 if (!ck_rec || wpe_ckrec_kept_row_note_of(ck_rec, path, note, sizeof note) <= 0) return text;
 if (wpe_fmt_whole(out, n, "%s%s", text, note) != WPE_FMT_OK) return text;
 return out;
}

/**
 * ws_is_user_save - Is this file still what the user's own Save left during the run?
 * @path: a file as the review names it.
 *
 * What the user gains: a save of his own is not the assistant's change, so a run that changed nothing
 * ends with no review because he saved a file meanwhile.  A later write of the run lists it again; a
 * command that only sets its bits does not.
 * Return: 1 when it is.
 */
static int ws_is_user_save(const char *path)
{
 WpeSeen now;
 WpeCkText text;
 size_t size;
 if (!ck_rec || !path || wpe_seen_look_name(path, 0, &now) != 0) return 0;
 if (wpe_ckrec_user_saved_is(ck_rec, path, &now)) return 1;
 if (!wpe_ckrec_user_saved_asks_text(ck_rec, path, &now)) return 0;
 ws_door_text(path, &text, &size);
 return wpe_ckrec_user_saved_still(ck_rec, path, &now, &text);
}

/** The Save under way writes over a file that is not as the checkpoint holds it. */
static int ws_save_is_over_a_change;

/**
 * wpe_ai_user_saving - The user's own Save is about to write @path: see what it writes over.
 *
 * What the user gets: a file the assistant had changed and he then saves is still in the review, as saved by
 * him.  A save of a file that nobody wrote since the run began, or that is as his own last save left it, is
 * only his.
 */
void wpe_ai_user_saving(const char *path)
{
 char real[WPE_PATH_SIZE];
 WpeSeen now, then;
 WpeCkWhy why;
 WpeCkThen held;

 ws_save_is_over_a_change = 0;
 if (!ck_rec || !ck_mode || !path) return;
 if (ws_open_stands && ws_live.at_work && ws_open_real_name(path, real, sizeof real) == 0)
  ws_open_add(wpe_openrun_line_saving(real), WS_OPEN_LATER);
 if (wpe_seen_look_name(path, 0, &now) == 0 && wpe_seen_known(&now)) {
  ws_save_is_over_a_change = !ws_is_user_save(path) && wpe_ckrec_written_in_run(ck_rec, &now);
  return;
 }
 held = wpe_ckrec_then_of(ck_rec, path, NULL, &then, &why);      /* gone: was it there at the checkpoint? */
 ws_save_is_over_a_change = held == WPE_CK_THEN_HELD || held == WPE_CK_THEN_LISTED;
}

/**
 * wpe_ai_user_saved - The user's own Save wrote a window's file: remember it for the review.
 * @f: the window; @o: the outcome of the Save (the file, and the .bak made in this call).
 */
void wpe_ai_user_saved(FENSTER *f, const WpeWriteOutcome *o)
{
 WpeSeen after, then;
 WpeCkText now;
 size_t size;
 (void)f;
 wpe_paint_test_hold("save-written");   /* a test writes the file between the save and the editor's look at it */
 if (o && o->path[0]) {
  wpe_gitwatch_own_write(o->path, &o->written);
  ws_rest_refresh(o->path);
 }
 if (o && o->bak_path[0]) {
  if (wpe_seen_look_name(o->bak_path, 0, &after) == 0) wpe_gitwatch_own_write(o->bak_path, &after);
  ws_rest_refresh(o->bak_path);
 }
 if (!ck_rec || !ck_mode || !o || !o->path[0] || wpe_seen_look_name(o->path, 0, &after) != 0) return;
 wpe_ckrec_user_saved(ck_rec, o->path, &after);
 if (ws_save_is_over_a_change) wpe_ckrec_saved_over(ck_rec, o->path);
 ws_save_is_over_a_change = 0;
 if (o->bak_path[0]) wpe_ckrec_kept(ck_rec, o->bak_path, o->path, WPE_CK_OLD_MADE, WPE_CK_FROM_IMAGE, NULL);
 ws_door_text(o->path, &now, &size);
 if (wpe_seen_look_name(o->path, 0, &then) == 0 && wpe_ckrec_user_saved_is(ck_rec, o->path, &then))
  wpe_ckrec_user_saved_text(ck_rec, o->path, now.hex);      /* nobody wrote between the save and the reading */
 if (!ws_open_stands) return;
 wpe_paint_test_hold("open-saved");     /* a test ends the editor between the save and its line */
 ws_open_say_path(o->path, WS_OPEN_LATER);
 ws_open_say_text(WPE_OPENRUN_SAVED, o->path, now.hex);
}

static int ws_is_written_since(const char *path);
static int ws_row_is_left_to_him(const char *path, WpeCkVerdictKind kind, int *gone);
static int ws_half_is(const char *path);
static int ws_is_owed(const char *path);

/** ws_kind_says_all - Is one row of this kind all there is to say of a file, without its hunks? */
static int ws_kind_says_all(WpeCkVerdictKind kind)
{
 return kind == WPE_CK_CHANGED_SINCE || kind == WPE_CK_DOUBT || kind == WPE_CK_MISSING ||
        kind == WPE_CK_SAVED_BY_YOU;
}

/**
 * ws_add_change - Add one row to the review.
 * @c/@n/@cap: the rows; @path: the file; @line: where the row leads; @text: its words; @kind: what the
 * record says of the file.
 *
 * What the user gets: a file he saved himself is no row, and a file that was written after the run ended has
 * one row that says so in place of the hunks: what is in it now is not the run's alone, and r leaves it.
 */
static void ws_add_change(ws_change **c, int *n, int *cap, const char *path,
                          int line, const char *text, WpeCkVerdictKind kind)
{
 char *np = ws_strdup(path);
 char row[WPE_PATH_SIZE * 2 + 80];
 int i, same_file, gone = 0, bits = kind == WPE_CK_BITS || kind == WPE_CK_BITS_DOUBT;      /* judged already: what he wrote into the file says nothing of them */
 int his = !bits && ws_is_user_save(path) && !ws_is_owed(path);      /* a save that changed nothing leaves it half */
 int over = his && wpe_ckrec_saved_over_is(ck_rec, path);
 if (ws_is_run_backup(path) || (his && !over)) { free(np); return; }
 same_file = *n > 0 && (*c)[*n - 1].path && strcmp((*c)[*n - 1].path, path) == 0;      /* the next hunk of it: judged already */
 if (!bits && same_file && ws_kind_says_all((*c)[*n - 1].kind)) { free(np); return; }
 if (!bits && !same_file) {      /* one row, and no hunk of it is the run's to take back */
  int since = !over && ws_is_written_since(path);

  if (over || since || ws_row_is_left_to_him(path, kind, &gone)) {
   WpeCkVerdict v = wpe_ckrec_verdict_kept(over ? WPE_CK_SAVED_BY_YOU : since ? WPE_CK_CHANGED_SINCE :
                                           gone ? WPE_CK_MISSING : WPE_CK_DOUBT, path, WPE_CK_NO_IMAGE);

   ws_keep_sentence(&v);
   kind = v.kind;
   text = wpe_ckrec_row_text(&v);
   line = 1;
  }
 }
 text = ws_row_text(path, text, row, sizeof row);
 if (np) wpe_path_collapse_slashes(np);
 for (i = 0; i < *n && !bits; i++)      /* drop a duplicate for the same spot */
  if ((*c)[i].line == line && np && (*c)[i].path && !strcmp((*c)[i].path, np))
   { free(np); return; }
 if (*n == *cap) { *cap = *cap ? *cap * 2 : 16; *c = realloc(*c, (size_t)(*cap) * sizeof **c); }
 (*c)[*n].path = np ? np : ws_strdup(path);
 (*c)[*n].line = line;
 (*c)[*n].text = ws_strdup(text);
 (*c)[*n].kind = kind;
 (*c)[*n].folder = 0;
 (*n)++;
}

/* Parse `git diff` output: one change per hunk, at the new-file start line.
   The caller asks git for no context lines (-U0), so that start line is the
   first line the run changed and the '+'/'-' counts are the hunk's own. */
static void ws_changes_from_gitdiff(const char *diff, const char *path,
                                    ws_change **c, int *n, int *cap)
{
 const char *p = diff;
 int start = -1, plus = 0, minus = 0;
 while (p && *p) {
  const char *nl = strchr(p, '\n');
  size_t l = nl ? (size_t)(nl - p) : strlen(p);
  if (l >= 2 && p[0] == '@' && p[1] == '@') {
   const char *pl;
   char text[64];
   if (start >= 0) {
    snprintf(text, sizeof text, "[AI] +%d -%d", plus, minus);
    ws_add_change(c, n, cap, path, start, text, WPE_CK_STAYED);
   }
   pl = strchr(p, '+');
   start = pl ? atoi(pl + 1) : 1;
   if (start < 1) start = 1;
   plus = minus = 0;
  } else if (l >= 1 && start >= 0) {
   if (p[0] == '+' && !(l >= 3 && p[1] == '+' && p[2] == '+')) plus++;
   else if (p[0] == '-' && !(l >= 3 && p[1] == '-' && p[2] == '-')) minus++;
  }
  if (!nl) break;
  p = nl + 1;
 }
 if (start >= 0) {
  char text[64];
  snprintf(text, sizeof text, "[AI] +%d -%d", plus, minus);
  ws_add_change(c, n, cap, path, start, text, WPE_CK_STAYED);
 }
}

/**
 * ws_collect_git_edits - Add a row for each tracked file the run changed.
 * @c/@n/@cap: the changeset being built.
 *
 * Only files below the workspace are asked about (`--relative` and `-- .`), so
 * a change the user made elsewhere in the repository never shows up as the
 * run's, and every row names its file by the path the workspace knows.
 */
/* The row for a changed file whose path is too long to hand to git diff. */
#define WS_CHANGED_UNREAD "[AI] changed"
/* The row of a kept review whose name the run turned into a link: its old text is kept, and nothing is read through. */
#define WS_CHANGED_TO_LINK "[AI] a link now"
/* The row of a changed file whose own filter prints no difference. */
#define WS_NO_DIFFERENCE  "[AI] no difference after your filter"

/**
 * ws_row_of_unread_git_edit - The row of a changed file that git diff was not asked about.
 * @path: the file; its name is too long to hand to git whole.
 *
 * Still the run's change: it is listed, so the user sees it and r says why it
 * cannot put this one back.
 */
static void ws_row_of_unread_git_edit(ws_change **c, int *n, int *cap, const char *path, const char *text)
{
 ws_add_change(c, n, cap, path, 1, text, WPE_CK_STAYED);
}

static WsGitReply ws_git_names_filter(const char *rel);

/* The row of a changed file whose diff settings (a textconv or diff driver) print no difference. */
#define WS_NO_DIFFERENCE_DRIVER "[AI] changed, your diff settings show no difference"
/* The longest object name git prints (SHA-256), and room for the end. */
#define WS_OBJECT_ID_ROOM 80

/**
 * ws_line_value - Copy what follows a prefix on one line of a command's output.
 * @out: the output; @prefix: such as "raw="; @value/@sz: receive the rest of that line.
 * Return: 0 when the line was found and fits, -1 otherwise.
 */
static int ws_line_value(const char *out, const char *prefix, char *value, size_t sz)
{
 const char *at = out ? strstr(out, prefix) : NULL;
 size_t len;

 if (!at || (at != out && at[-1] != '\n')) return -1;
 at += strlen(prefix);
 len = strcspn(at, "\n");
 if (len >= sz) return -1;
 memcpy(value, at, len);
 value[len] = '\0';
 return 0;
}

/* ---- one start for many files --------------------------------------------------------------
   A start of the sandbox costs far more than the git in it, so a question asked of every changed
   file is asked of many in one start.  The line defines the shell function `f`, which answers for
   file number $1 with the name $2, and ends with WS_BATCH_RUN: the names come from a file, so no
   number of them is too long for a line.  A text is in `out/<number>` only when it is whole, after
   one letter that says what it is (WS_BATCH_*). */
#define WS_BATCH_FILES     32
#define WS_BATCH_LEAF_MAX  24
#define WS_BATCH_NAMES_LEAF "names"
#define WS_BATCH_RUN "; . \"$" WS_ROOM_IN_VAR "/" WS_BATCH_NAMES_LEAF "\"; exit 0"

/* The letter before a text. */
#define WS_BATCH_DIFF      'd'     /* a diff, empty when git shows no difference */
#define WS_BATCH_UNTOUCHED '='     /* no text: the file's bytes are the ones the checkpoint holds */
#define WS_BATCH_CONVERTED 'c'     /* a file's text through its line-end conversions */
#define WS_BATCH_STORED    'r'     /* a file's text as git stores it: a filter is named for it */
#define WS_BATCH_FACTS     'f'     /* a project's hooks folder, a NUL, and its config listing */

/** What one start gave for its files: a text for each, malloc'd, or NULL for a file it gave none. */
typedef struct {
 int    what[WS_BATCH_FILES];      /* WS_BATCH_* */
 char  *text[WS_BATCH_FILES];
 size_t len[WS_BATCH_FILES];
} WsBatchTexts;

/** ws_batch_names - The file a batch reads: one call of `f` for each name.  NULL when a name does not fit. */
static char *ws_batch_names(const char *const *rel, int n)
{
 WpeFmtText t;
 char quoted[WS_QUOTED_PATH_SIZE];
 int i;

 wpe_fmt_begin_heap(&t);
 for (i = 0; i < n; i++) {
  if (ws_quote_whole(quoted, sizeof quoted, rel[i]) != 0) {
   free(wpe_fmt_end_heap(&t, NULL));
   return NULL;
  }
  wpe_fmt_add(&t, "f %d %s\n", i, quoted);
 }
 return wpe_fmt_end_heap(&t, NULL);
}

/** ws_batch_free - Free the texts of a batch; one the caller took is NULL already. */
static void ws_batch_free(WsBatchTexts *got)
{
 int i;

 for (i = 0; i < WS_BATCH_FILES; i++) free(got->text[i]);
 memset(got, 0, sizeof *got);
}

/**
 * ws_git_batch - Ask git one question about many files in one start.
 * @q: the question; @cmd: its line, which ends with WS_BATCH_RUN; @kind: WS_GIT_KIND_*; @rel/@n: the files,
 * relative to the workspace (or the projects' folders), at most WS_BATCH_FILES; @got: receives the texts, for
 * ws_batch_free; @cut_too: 1 to have what a start that was cut had written, for a caller that can tell a whole text.
 * Return: YES when git was started and ended well, else REFUSED or UNANSWERED, with no text but for @cut_too.
 *
 * What the user gets: a review of fifty changed files is there about as soon as one of a single file.
 */
static WsGitReply ws_git_batch(WsGitQ q, const char *cmd, int kind, const char *const *rel, int n, WsBatchTexts *got, int cut_too)
{
 char leaf[WS_BATCH_FILES][WS_BATCH_LEAF_MAX], *names = ws_batch_names(rel, n);
 WsRoomInput in = { WS_BATCH_NAMES_LEAF, names, names ? strlen(names) : 0 };
 WsRoomAnswer ans[WS_BATCH_FILES];
 WsGitRoom use;
 WsGitReply reply;
 int i, status = 0;

 memset(got, 0, sizeof *got);
 if (!names) return WS_GIT_UNANSWERED;
 memset(ans, 0, sizeof ans);
 memset(&use, 0, sizeof use);
 for (i = 0; i < n; i++) {
  WPE_FMT_SHOWN(leaf[i], "%d", i);
  ans[i].leaf = leaf[i];
  ans[i].whole_max = WPE_AI_BEFORE_IMAGE_MAX;
 }
 use.in = &in; use.nin = 1;
 use.ans = ans; use.nans = (size_t)n;
 use.cut_too = cut_too;
 free(ws_git_run_with(q, cmd, &status, kind, WPE_CONTAIN_SIGN_NONE, &use));
 free(names);
 for (i = 0; i < n; i++) {
  if (!ans[i].text || ans[i].len == 0) {
   free(ans[i].text);
   continue;
  }
  got->what[i] = ans[i].text[0];
  got->text[i] = ans[i].text;
  got->len[i] = ans[i].len - 1;
  memmove(got->text[i], got->text[i] + 1, ans[i].len);      /* with its closing NUL */
 }
 reply = ws_git_reply_of_done(status);
 if (reply == WS_GIT_YES) return reply;
 if (reply == WS_GIT_REFUSED || !cut_too) ws_batch_free(got);
 return reply == WS_GIT_REFUSED ? reply : WS_GIT_UNANSWERED;
}

/* The line that hashes a file and names the checkpoint's blob for it.  The hash must be made (a git that
   fails ends 3); a blob the checkpoint does not hold (rev-parse's exit 1) is an empty name, an answer. */
#define WS_HASH_LINE \
 "cd %s || exit 3; H=$(" WS_GIT_WORD " hash-object %s-- %s 2>/dev/null) || exit 3; " \
 "B=$(" WS_GIT_WORD " rev-parse -q --verify %s 2>/dev/null); R=$?; [ $R -le 1 ] || exit 3; " \
 "echo hash=\"$H\"; echo blob=\"$B\""

/**
 * ws_git_hash_of_file - Hash a work-tree file, and name the checkpoint's blob for it.
 * @rel: the file, relative to the workspace; @through_filters: 0 for its raw
 * bytes, 1 as `git add` would store it; @hash/@blob/@sz: receive the two
 * object names ("" for a blob the checkpoint does not hold).
 * Return: YES when git answered both, else the reply of a git that did not.
 *
 * Only the hash of the bytes on disk is taken: nothing is written to git.
 * Through the filters, git runs the user's clean program in the sandbox.
 */
static WsGitReply ws_git_hash_of_file(const char *rel, int through_filters, char *hash, char *blob, size_t sz)
{
 char q[WS_QUOTED_PATH_SIZE], qf[WS_QUOTED_PATH_SIZE], qb[WS_QUOTED_PATH_SIZE];
 char spec[WS_REF_SPEC_SIZE], cmd[WS_GIT_COMMAND_SIZE(3)], *out;
 int status = 0;
 WsGitReply reply;

 if (WPE_FMT_WHOLE(spec, "%s:./%s", ck_ref, rel) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_quote_whole(qf, sizeof qf, rel) != 0 ||
     ws_quote_whole(qb, sizeof qb, spec) != 0) return WS_GIT_UNANSWERED;
 if (ws_git_fmt(cmd, sizeof cmd, WS_HASH_LINE, q, through_filters ? "" : "--no-filters ", qf, qb) != WPE_FMT_OK)
  return WS_GIT_UNANSWERED;
 out = ws_git_run(WS_GITQ_HASH, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);
 reply = ws_git_reply_of_done(status);
 if (reply == WS_GIT_YES && (ws_line_value(out, "hash=", hash, sz) != 0 || ws_line_value(out, "blob=", blob, sz) != 0))
  reply = WS_GIT_UNANSWERED;
 free(out);
 return reply;
}

/**
 * ws_note_git_unread - Keep, once for the review, that git was not read, and why.
 * @r: REFUSED or UNANSWERED.
 *
 * What the user gets: a changed file whose diff git could not give is listed as "[AI] changed", and
 * the note beside the rows names the cause (the sandbox that holds git could not be started, or git
 * did not answer), never the user's diff settings or filter.
 */
static void ws_note_git_unread(WsGitReply r)
{
 WpeCkWhy why = WPE_CK_WHY_TOOL;

 if (r == WS_GIT_REFUSED) why = WPE_CK_WHY_SANDBOX;
 else if (ws_git_last_stopped) why = WPE_CK_WHY_STOPPED;
 wpe_ai_trace("changeset git not read dir=%s: %s", ck_dir, ws_git_reply_words(r));
 wpe_ckrec_unreached(ck_rec, WPE_CK_NOW, why, ck_dir, NULL);
}

/** The reply of the filter question when none was asked (the raw bytes already answered). */
#define WS_FILTER_NOT_ASKED WS_GIT_NO

/**
 * ws_changed_file_is_untouched - Do the bytes on disk hold what the checkpoint held?
 * @rel: the file, relative to the workspace; @filter: receives the reply of the question whether a
 * filter is named for it (NO when it was not asked).
 * Return: YES when they do; NO when they differ; REFUSED or UNANSWERED when git could not say.
 *
 * The raw bytes are compared first, whatever attribute names the file.  A
 * file whose raw bytes differ is still the same when the conversion git
 * stores a file through (line ends) gives the checkpoint's blob and no
 * filter program is named for it.
 */
static WsGitReply ws_changed_file_is_untouched(const char *rel, WsGitReply *filter)
{
 char hash[WS_OBJECT_ID_ROOM], blob[WS_OBJECT_ID_ROOM];
 WsGitReply reply;

 *filter = WS_FILTER_NOT_ASKED;
 reply = ws_git_hash_of_file(rel, 0, hash, blob, sizeof hash);
 if (reply != WS_GIT_YES) return reply;
 if (blob[0] && strcmp(hash, blob) == 0) return WS_GIT_YES;
 *filter = ws_git_names_filter(rel);
 if (*filter == WS_GIT_REFUSED || *filter == WS_GIT_UNANSWERED) return *filter;
 if (*filter == WS_GIT_YES) return WS_GIT_NO;
 reply = ws_git_hash_of_file(rel, 1, hash, blob, sizeof hash);
 if (reply != WS_GIT_YES) return reply;
 return blob[0] && strcmp(hash, blob) == 0 ? WS_GIT_YES : WS_GIT_NO;
}

/**
 * ws_row_when_filter_hides_change - Give a changed file a row when git's diff shows no change.
 * @c/@n/@cap: the changeset; @path: the file as the review names it; @rel: relative to the workspace.
 * Return: YES, or the reply of the question git did not answer (the row says "[AI] changed" and the
 * note says why).
 *
 * What the user gets: the list of changed files comes from the files' own
 * stamps, not from a diff taken through the user's filters or diff drivers
 * (a program the run rewrote could print the old text for any file it
 * covers).  A file whose stamps changed and whose diff is empty is dropped
 * only when its raw bytes are the checkpoint's; otherwise it is a row that
 * says which setting hides the difference, and when git could not be asked
 * it is a row that says only that the file changed.
 */
static WsGitReply ws_row_when_filter_hides_change(ws_change **c, int *n, int *cap, const char *path, const char *rel)
{
 WsGitReply filter, reply = ws_changed_file_is_untouched(rel, &filter);

 if (reply == WS_GIT_YES) return WS_GIT_YES;
 if (reply == WS_GIT_REFUSED || reply == WS_GIT_UNANSWERED) {
  ws_row_of_unread_git_edit(c, n, cap, path, WS_CHANGED_UNREAD);
  return reply;
 }
 if (filter == WS_GIT_YES)
  ws_row_of_unread_git_edit(c, n, cap, path, WS_NO_DIFFERENCE);
 else
  ws_row_of_unread_git_edit(c, n, cap, path, WS_NO_DIFFERENCE_DRIVER);
 return WS_GIT_YES;
}

/**
 * ws_git_diff_text - Ask git for the diff of one file.
 * @cmd: the line; @text: receives the malloc'd diff, NULL unless git answered.
 * Return: YES when git answered (an empty diff is an answer), else REFUSED or UNANSWERED.
 */
static WsGitReply ws_git_diff_text(const char *cmd, char **text)
{
 int status = 0;
 char *d = ws_git_run(WS_GITQ_DIFF, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);
 WsGitReply reply = ws_git_reply_of_done(status);

 *text = NULL;
 if (reply == WS_GIT_YES) *text = d;
 else free(d);
 return reply;
}

/**
 * ws_rows_of_changed_file - The review's rows for one file git says the run changed.
 * @c/@n/@cap: the changeset; @path: the file as the review names it; @rel: relative to the workspace;
 * @d: its diff when a batch gave it (freed here), or NULL to ask for it alone; @cmd: the line that asks.
 * Return: YES, or the reply of the question git did not answer (the file has the row "[AI] changed").
 *
 * What the user gets: one row per hunk of the diff.  A diff that never ran is no empty diff: the file
 * is "[AI] changed" and its row never blames the user's diff settings or filter.
 */
static WsGitReply ws_rows_of_changed_file(ws_change **c, int *n, int *cap, const char *path, const char *rel,
                                          char *d, const char *cmd)
{
 int rows_before = *n, no_difference;
 WpeSeen look;
 WsGitReply reply = d ? WS_GIT_YES : ws_git_diff_text(cmd, &d);

 if (reply != WS_GIT_YES) {
  ws_row_of_unread_git_edit(c, n, cap, path, WS_CHANGED_UNREAD);
  return reply;
 }
 no_difference = !d || !*d;
 ws_changes_from_gitdiff(d ? d : "", path, c, n, cap);
 free(d);
 if (*n != rows_before) return WS_GIT_YES;
 /* git compares a link by where it leads and has no filter for it; its raw bytes would be those of the file it leads to */
 if (no_difference && wpe_seen_look_name(path, 0, &look) == 0 && wpe_seen_kind(&look) == S_IFLNK) return WS_GIT_YES;
 return ws_row_when_filter_hides_change(c, n, cap, path, rel);
}

/* The diff of one file.  -U0: no context, so a hunk starts at the first line the run changed.  With git's default
   three context lines the hunk starts three lines above it, and both the row and the jump it registers then point
   at a line the run never touched. */
#define WS_DIFF_OF WS_GIT_WORD " --literal-pathspecs diff -U0 %s --relative %s -- "
#define WS_DIFF_LINE "cd %s && " WS_DIFF_OF "%s 2>/dev/null"
/* The same of many files; a file with no difference whose raw bytes are the checkpoint's is said to be untouched. */
#define WS_DIFFS_LINE \
 "cd %s || exit 3; O=\"$" WS_ROOM_OUT_VAR "\"; f() { " WS_DIFF_OF "\"$2\" >\"$O/$1.part\" 2>/dev/null || return 0; W=d; " \
 "[ -s \"$O/$1.part\" ] || { H=$(" WS_GIT_WORD " hash-object --no-filters -- \"$2\" 2>/dev/null) && " \
 "[ \"$H\" = \"$(" WS_GIT_WORD " rev-parse -q --verify %s:\"./$2\" 2>/dev/null)\" ] && W==; }; " \
 "{ printf %%s \"$W\" && cat \"$O/$1.part\"; } >\"$O/$1\" || exit 3; }" WS_BATCH_RUN

/** What a batch said of one file of the edit list. */
typedef struct {
 char *text;           /* its diff, malloc'd, or NULL: ask for it alone */
 int   untouched;      /* 1 when only its stamps changed: it has no row */
} WsDiffAhead;

/**
 * ws_diffs_ahead - Fetch the diffs of the next files of the edit list in one start.
 * @names/@nn: the list; @from: the first file; @d: an array of @nn, whose entries receive the answers;
 * @unread: set to REFUSED when the sandbox did not start, as it would not for each file alone.
 * Return: the first file after the batch.
 *
 * What the user gets: a review of many files does not start git once for each.  A file the batch gave no
 * diff for keeps NULL and is asked alone, so what is said of it does not depend on its neighbours.
 */
static int ws_diffs_ahead(char *const *names, int nn, int from, WsDiffAhead *d, WsGitReply *unread)
{
 WsGitReply reply;
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)];
 const char *rel[WS_BATCH_FILES];
 int at[WS_BATCH_FILES], i, k = 0;
 WsBatchTexts got;

 for (i = from; i < nn && k < WS_BATCH_FILES; i++) {
  rel[k] = ws_workspace_rel(names[i]);
  if (rel[k] && !wpe_own_path_passes(ck_dir, rel[k]) && !ws_bits_forbid_reading(names[i]) && !ws_is_out_of_reach(names[i])) at[k++] = i;
 }
 if (k < 2 || ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_DIFFS_LINE, q, wpe_contain_git_diff_flags(), ck_ref, ck_ref) != WPE_FMT_OK)
  return i;
 reply = ws_git_batch(WS_GITQ_DIFF, cmd, WS_GIT_KIND_READ, rel, k, &got, 0);
 if (reply == WS_GIT_REFUSED) *unread = reply;
 if (reply != WS_GIT_YES) return i;
 while (k-- > 0) {
  d[at[k]].untouched = got.what[k] == WS_BATCH_UNTOUCHED;
  d[at[k]].text = got.text[k];
  got.text[k] = NULL;
 }
 ws_batch_free(&got);
 return i;
}

/* The raw hash of each file the names file lists, then the checkpoint's object of each, one to a line.  hash-object
   takes a relative path of --stdin-paths from the top of the repository, not from here: it gets whole ones. */
#define WS_WHOLE_NAMES_LEAF "whole"
#define WS_SAME_TEXTS_LINE \
 "cd %s || exit 3; O=\"$" WS_ROOM_OUT_VAR "\"; N=\"$" WS_ROOM_IN_VAR "/" WS_BATCH_NAMES_LEAF "\"; " \
 WS_GIT_WORD " hash-object --no-filters --stdin-paths <\"$" WS_ROOM_IN_VAR "/" WS_WHOLE_NAMES_LEAF "\" >\"$O/h\" 2>/dev/null || exit 3; " \
 "sed 's|^|%s:./|' <\"$N\" | " WS_GIT_WORD " cat-file --batch-check='%%(objectname)' >\"$O/b\" 2>/dev/null || exit 3; " \
 "cat \"$O/h\" \"$O/b\" >" WS_OUT_ANSWER

/** ws_name_is_a_line - Can a list with a name on each line hold this one?  A quote at its front has a meaning to git. */
static int ws_name_is_a_line(const char *rel)
{
 return rel[0] != '"' && !strchr(rel, '\n');
}

/**
 * ws_same_texts_read - Compare the two halves of git's answer: @k raw hashes, then @k objects of the checkpoint.
 * @text: the answer, cut into its lines here; @same: set to 1 for each file whose two lines are the same.
 * An answer with another number of lines says nothing of any file.
 */
static void ws_same_texts_read(char *text, int k, int *same)
{
 char **line = calloc((size_t)k * 2, sizeof *line), *at = text;
 int i, nl = 0;

 if (!line) return;
 for (; *at && nl < k * 2; nl++) {
  line[nl] = at;
  at += strcspn(at, "\n");
  if (*at) *at++ = '\0';
 }
 if (nl == k * 2 && !*at)
  for (i = 0; i < k; i++) same[i] = strcmp(line[i], line[k + i]) == 0;
 free(line);
}

/**
 * ws_same_texts_ask - Ask git which files hold the bytes the checkpoint held, in one start.
 * @list/@whole: the files, relative to the workspace and as whole paths, one to a line; @k: how many;
 * @same: an array of @k, set to 1 for each.
 */
static void ws_same_texts_ask(const char *list, const char *whole, int k, int *same)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, (size_t)WS_GIT_LIST_MAX);
 WsRoomInput in[2] = { { WS_BATCH_NAMES_LEAF, list, strlen(list) }, { WS_WHOLE_NAMES_LEAF, whole, strlen(whole) } };
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(1)];
 WsGitRoom use;
 WsRoomAnswer ans;
 int status = 0;

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_git_fmt(cmd, sizeof cmd, WS_SAME_TEXTS_LINE, q, ck_ref) != WPE_FMT_OK) return;
 ws_git_answer_use(&use, &ans, &ask);
 use.in = in;
 use.nin = 2;
 free(ws_git_run_with(WS_GITQ_HASH, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE, &use));
 if (ws_git_reply_of_done(status) == WS_GIT_YES && ans.text) ws_same_texts_read(ans.text, k, same);      /* else each file is asked as any other */
 free(ans.text);
}

/**
 * ws_drop_same_texts - Take the files out of git's edit list of which only the permission bits were changed.
 * @names/@nn: the list; @every: ask about every file, also one that has its bits (a file that was only touched).
 *
 * What the user gets: after a chmod of a whole project the review is there in seconds.  Asked as any other file, each
 * would cost starts of git to learn that its text is as it was.
 */
static void ws_drop_same_texts(char **names, int *nn, int every)
{
 int *at = malloc(((size_t)*nn + 1) * sizeof *at), *same = calloc((size_t)*nn + 1, sizeof *same);
 int i, k = 0, asked = 0, to = 0;
 char *list, *whole;
 WpeFmtText t, w;
 WpeSeen look;
 mode_t bits;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_begin_heap(&w);
 for (i = 0; at && same && i < *nn; i++) {
  const char *rel = ws_workspace_rel(names[i]);

  if (!rel || !ws_name_is_a_line(rel) || !ws_name_is_a_line(names[i]) ||
      !(every ? ws_bits_now(names[i], &bits, &look) : ws_bits_differ(names[i])) ||      /* git stops at a name that is gone */
      ws_bits_forbid_reading(names[i])) continue;
  wpe_fmt_add(&t, "%s\n", rel);
  wpe_fmt_add(&w, "%s\n", names[i]);
  at[asked++] = i;
 }
 list = wpe_fmt_end_heap(&t, NULL);
 whole = wpe_fmt_end_heap(&w, NULL);
 if (list && whole && asked > 0) ws_same_texts_ask(list, whole, asked, same);
 for (i = 0; asked > 0 && i < *nn; i++) {
  int is = k < asked && at[k] == i;

  if (is && same[k]) free(names[i]);
  else names[to++] = names[i];
  k += is;
 }
 if (asked > 0) *nn = to;
 free(list);
 free(whole);
 free(at);
 free(same);
}

static void ws_kept_put(FENSTER *f);

/** The look at a run's end needs to know which files were changed, not how: nobody reads its rows (ws_look). */
static int ws_names_only;

/**
 * ws_rows_of_changed_names - One row for each file that git's diff names, with one start of git for all of them.
 * @c/@n/@cap: the changeset; @names/@nn: git's edit list, from which the files with a row are taken.
 *
 * What the user gets: the list of what the run changed is on disk a moment after the run ends, however many files it
 * wrote, so a crash then loses nothing.  A file git's diff does not name stays in the list and is looked at alone: a
 * filter may hide its change.
 */
static void ws_rows_of_changed_names(ws_change **c, int *n, int *cap, char **names, int *nn)
{
 char args[300], **real;
 int nr, i, to = 0;

 WPE_FMT_SHOWN(args, "diff --name-only -z %s --relative %s -- .", wpe_contain_git_diff_flags(), ck_ref);
 if (ws_git_list(args, &real, &nr, WS_GITQ_DIFF) != WS_GIT_YES) return;      /* each is asked alone, as in the review */
 for (i = 0; i < *nn; i++) {
  const char *rel = ws_workspace_rel(names[i]);

  if (!rel || wpe_own_path_passes(ck_dir, rel) || ws_bits_forbid_reading(names[i]) ||
      !bsearch(&names[i], real, (size_t)nr, sizeof *real, ws_bits_name_order)) {
   names[to++] = names[i];
   continue;
  }
  ws_row_of_unread_git_edit(c, n, cap, names[i], WS_CHANGED_UNREAD);
  free(names[i]);
 }
 *nn = to;
 wpe_ai_free_list(real, nr);
}

static void ws_collect_git_edits(ws_change **c, int *n, int *cap)
{
 WsDiffAhead *diffs;
 int ahead = 0;
 char **names, q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)];
 int nn, i;
 char args[300];
 WsGitReply list, unread = WS_GIT_YES;
 snprintf(args, sizeof args, "diff-files --relative --name-only -z -- .");
 list = ws_git_list(args, &names, &nn, WS_GITQ_EDIT_LIST);
 if (list != WS_GIT_YES) {
  wpe_ai_trace("changeset git edit list failed dir=%s", ck_dir);
  ws_note_git_unread(list);
  return;
 }
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0) {
  wpe_ai_free_list(names, nn);
  return;
 }
 ws_drop_same_texts(names, &nn, ws_names_only);
 if (ws_names_only) ws_rows_of_changed_names(c, n, cap, names, &nn);
 diffs = calloc((size_t)nn + 1, sizeof *diffs);        /* without it each file is asked alone */
 for (i = 0; i < nn; i++) {
  char qf[WS_QUOTED_PATH_SIZE];
  const char *rel = ws_workspace_rel(names[i]);
  if (!rel || wpe_own_path_passes(ck_dir, rel)) continue;
  if (ws_is_out_of_reach(names[i])) continue;      /* in a folder the run closed: that folder has the row */
  if (ws_bits_forbid_reading(names[i])) {      /* git would give up at it: its row is the one about its bits, else it says so */
   if (!ws_bits_differ(names[i])) ws_row_of_unread_git_edit(c, n, cap, names[i], WS_CHANGED_UNREAD);
   continue;
  }
  if (diffs && i >= ahead && unread != WS_GIT_REFUSED) ahead = ws_diffs_ahead(names, nn, i, diffs, &unread);
  if (unread == WS_GIT_REFUSED) {      /* a sandbox that would not start is not asked again for each file */
   ws_row_of_unread_git_edit(c, n, cap, names[i], WS_CHANGED_UNREAD);
   continue;
  }
  if (diffs && diffs[i].untouched) continue;
  if (ws_quote_whole(qf, sizeof qf, rel) != 0 ||
      ws_git_fmt(cmd, sizeof cmd, WS_DIFF_LINE, q, wpe_contain_git_diff_flags(), ck_ref, qf) != WPE_FMT_OK) {
   ws_row_of_unread_git_edit(c, n, cap, names[i], WS_CHANGED_UNREAD);
   continue;
  }
  list = ws_rows_of_changed_file(c, n, cap, names[i], rel, diffs ? diffs[i].text : NULL, cmd);
  if (diffs) diffs[i].text = NULL;          /* freed with its rows */
  if (list != WS_GIT_YES && unread != WS_GIT_REFUSED) unread = list;
 }
 for (i = 0; diffs && i < nn; i++) free(diffs[i].text);
 free(diffs);
 if (unread != WS_GIT_YES) ws_note_git_unread(unread);
 wpe_ai_free_list(names, nn);
}

/**
 * ws_verdict_is_hidden - Is this verdict about a path the review never lists?
 * @v: the verdict.
 *
 * A path with a hidden part below the workspace (the project's sidecar, `.git`,
 * the editor's own folders) is no part of a reviewable changeset.  A file the
 * checkpoint holds a copy of is listed whatever its name: the run was allowed
 * to write it.
 */
static int ws_verdict_is_hidden(const WpeCkVerdict *v)
{
 const char *rel;
 if (v->image != WPE_CK_NO_IMAGE) return 0;
 rel = ws_workspace_rel(v->path);
 return rel && wpe_own_path_passes(ck_dir, rel);
}

/**
 * ws_rows_of_verdict - The review's row for what the record says about one path.
 * @c/@n/@cap: the changeset being built; @v: the verdict.
 *
 * What the user gets: a created, removed, moved, replaced or unreadable path is
 * a row with its own words, and a path nobody can say anything about is no row
 * but is in the pane (ws_say_verdicts).  A folder is not a row: its files
 * are.  The one place a verdict becomes a row.
 */
static void ws_rows_of_verdict(ws_change **c, int *n, int *cap, const WpeCkVerdict *v)
{
 const char *text = wpe_ckrec_row_text(v);
 if (ws_verdict_is_hidden(v) || ws_is_run_backup(v->path)) return;
 if (!v->under_folder) ws_keep_sentence(v);
 if (!text || v->is_folder) return;
 ws_add_change(c, n, cap, v->path, 1, text, v->kind);
}

/* The row of a changed file whose hunks the diff could not lay out for want of memory. */
#define WS_ROW_NOT_COMPARED "[AI] changed, not compared (out of memory)"

/**
 * ws_row_not_compared - The one row of a file whose diff ran short of memory, when it changed.
 * @path: the file; @old/@now: the copy and the file as it is now.
 *
 * What the user gets: a file the run changed is listed whatever happens to its diff, so the review
 * never leaves out a change, and `r` still brings the copy back; a file the run left as it was has
 * no row, as before.
 */
static void ws_row_not_compared(ws_change **c, int *n, int *cap, const char *path,
                                const char *old, const char *now)
{
 if (!strcmp(old, now)) return;
 ws_add_change(c, n, cap, path, 1, WS_ROW_NOT_COMPARED, WPE_CK_STAYED);
}

/**
 * ws_rows_of_edit - The review's rows for a file the checkpoint holds a copy of.
 * @path: the file; @old/@now: the copy and the file as it is now.
 *
 * One row per hunk, at the line the hunk starts in the new text, or one row that says the change
 * could not be compared when the diff ran short of memory (ws_row_not_compared).
 */
static void ws_rows_of_edit(ws_change **c, int *n, int *cap, const char *path,
                            const char *old, const char *now)
{
 wpe_ai_seg *segs;
 int ns = wpe_ai_diff_segments(old, now, &segs), k, newline = 1;
 if (ns == WPE_AI_DIFF_NO_MEMORY) {
  ws_row_not_compared(c, n, cap, path, old, now);
  return;
 }
 for (k = 0; k < ns; k++) {
  if (segs[k].is_change) {
   char text[64];
   WPE_FMT_SHOWN(text, "[AI] +%d -%d", segs[k].bn, segs[k].an);
   ws_add_change(c, n, cap, path, newline, text, WPE_CK_STAYED);
   newline += segs[k].bn;
  } else newline += segs[k].an;
 }
 wpe_ai_segs_free(segs, ns);
}

/** The room for the file number that names a snapshot copy ("12"). */
#define WS_SNAPSHOT_NUMBER_SIZE 24

/**
 * ws_snapshot_path - Where the checkpoint's copy of the @i-th file is kept.
 * @out, @sz: receive the path; @i: the file's number in the checkpoint.
 *
 * The state folder may be any length the system takes, so the copy's path is
 * made whole or refused, never cut into the path of another copy.  A copy
 * that is refused is read as a copy that is not there.
 * Return: 0, or -1 with @out empty when the path does not fit.
 */
static int ws_snapshot_path(char *out, size_t sz, int i)
{
 char number[WS_SNAPSHOT_NUMBER_SIZE];

 snprintf(number, sizeof number, "%d", i);
 return wpe_path_join(out, sz, ck_snapdir, number);
}

/**
 * ws_rows_of_held_file - The rows for a file the checkpoint holds a copy of.
 * @v: the verdict (STAYED, with the copy's number).
 *
 * What the user gets: an edit is a row per hunk; a file the run removed or
 * made unreadable is a row that says so, never silence; a copy that cannot be
 * read back is said, because r could not put it back.
 */
static void ws_rows_of_held_file(ws_change **c, int *n, int *cap, const WpeCkVerdict *v)
{
 char snap[WPE_PATH_SIZE], *old, *now;
 WpeCkVerdict now_v;
 WpeReadOutcome ro;
 size_t len;
 now = wpe_ckrec_now_text(ck_rec, v->image, &len, &now_v);
 if (!now) { ws_rows_of_verdict(c, n, cap, &now_v); return; }
 if (ws_snapshot_path(snap, sizeof snap, v->image) != 0) {
  wpe_read_outcome_errno(&ro, ENAMETOOLONG);
  old = NULL;
 } else old = ws_read_before_image(snap, &len, &ro);
 if (!old) {
  wpe_ckrec_image_lost(ck_rec, v->path, &ro);
  free(now);
  return;
 }
 ws_rows_of_edit(c, n, cap, v->path, old, now);
 free(old); free(now);
}

/**
 * ws_rows_of_record - Turn what the record says about every path into rows, in either mode.
 * @c/@n/@cap: the changeset being built.
 *
 * What the user gets: a file the checkpoint holds a copy of is a diff, whether the checkpoint is
 * a snapshot or git's (an untracked or ignored file the assistant wrote has its copy too); a file
 * the run made, moved or removed, and a file changed with no copy, is a row with its own words
 * and never a file the user already had; a file is the run's only when the record proves it.
 * One loop for both modes: nothing here asks which kind of checkpoint it is.
 */
static void ws_rows_of_record(ws_change **c, int *n, int *cap)
{
 const WpeCkVerdict *v;
 int nv, i;
 nv = wpe_ckrec_judge_all(ck_rec, &v);
 for (i = 0; i < nv; i++) {
  if (v[i].kind == WPE_CK_STAYED && v[i].image != WPE_CK_NO_IMAGE) ws_rows_of_held_file(c, n, cap, &v[i]);
  else ws_rows_of_verdict(c, n, cap, &v[i]);
 }
}

/**
 * ws_collect_snapshot - The review's rows for a snapshot checkpoint.
 *
 * Looks at the workspace the way the checkpoint did, and turns what the record
 * says about each path into rows.
 */
static void ws_collect_snapshot(ws_change **c, int *n, int *cap)
{
 ws_record_side(WPE_CK_NOW);
 ws_rows_of_record(c, n, cap);
}

static void ws_hash_review_guard(void);
static void ws_hash_keep_unread(WsGitReply reply);
static void ws_say_commit_refused_attrs(FENSTER *f);
static void ws_hash_rows_add(ws_change **c, int *n, int *cap);
static void ws_collect_kept(ws_change **c, int *n, int *cap);

static void ws_answered_drop(ws_change *c, int *n);
static void ws_opened_take_over(ws_change *c, int n);

/* ---- the permission bits ------------------------------------------------------------------
   The bits of a file are part of it.  The checkpoint looks at every file git tracks (we_ai_bits.h keeps what
   it saw) and the record's looks have those of all others; the review looks again, and a file with other bits
   has a row for them beside its other rows, or that row alone. */

static const char *ws_path_under_root(const char *path, const char *root);

/** The row of a folder the run made and closed. */
#define WS_NEW_CLOSED "[AI] new folder, closed"
/** The most time one look at the bits of the tracked files takes; what is left out is said. */
#define WS_BITS_LOOK_MS   3000
/** After how many files the clock is asked. */
#define WS_BITS_CLOCK_AT  256
/** Room for "[AI] mode 0644 to 0755". */
#define WS_BITS_ROW_MAX   48

/** A file with other bits than it had. */
typedef struct { char *path; mode_t was, left; int folder; } WsBitsRow;

static WpeBits    ck_bits;                       /* the tracked files at the checkpoint */
static WsBitsRow *ck_bits_rows;                  /* what the review's look found, and what a kept list says */
static int        ck_bits_rows_n, ck_bits_rows_cap;
static int        ck_bits_cut;                   /* a look did not reach every file */
static int        ck_bits_closed;                /* how many folders the look found closed by the run */
static char     **ck_bits_names;                 /* git's list of the review's look: which files the table is about */
static int        ck_bits_names_n;

/** ws_bits_rows_forget - A new look begins. */
static void ws_bits_rows_forget(void)
{
 int i;

 for (i = 0; i < ck_bits_rows_n; i++) free(ck_bits_rows[i].path);
 ck_bits_rows_n = 0;
 wpe_ai_free_list(ck_bits_names, ck_bits_names_n);
 ck_bits_names = NULL;
 ck_bits_names_n = 0;
}

/** Which object a file is on this system. */
typedef struct {
 unsigned long long dev, ino;
 struct timespec    text;                        /* the date of its text then: a file that takes the number has another */
 long long          size;                        /* or another size */
 unsigned long      name;                        /* the hash of the name it had below the workspace */
} WsObject;
static WsObject  *ck_objects;                    /* those of the tracked files at the checkpoint, sorted */
static int        ck_objects_whole;              /* all of them: one that is not there was not tracked */
static int        ck_objects_n, ck_objects_cap;
static unsigned long long ck_objects_dev;        /* they were read back: only those of this file system are known; else 0 */

/** ws_object_order - Two objects, for qsort and bsearch. */
static int ws_object_order(const void *a, const void *b)
{
 const WsObject *x = a, *y = b;

 if (x->dev != y->dev) return x->dev < y->dev ? -1 : 1;
 return (x->ino > y->ino) - (x->ino < y->ino);
}

/** ws_object_add - One more object.  Return: 0, or -1 out of memory. */
static int ws_object_add(const WsObject *o)
{
 if (ck_objects_n == ck_objects_cap) {
  int cap = ck_objects_cap ? ck_objects_cap * 2 : 1024;
  WsObject *grown = realloc(ck_objects, (size_t)cap * sizeof *grown);

  if (!grown) return -1;
  ck_objects = grown;
  ck_objects_cap = cap;
 }
 ck_objects[ck_objects_n++] = *o;
 return 0;
}

/** ws_object_of - The object at a name, as the table keeps it.  Return: 1, or 0 where the system tells no number. */
static int ws_object_of(const char *path, const WpeSeen *look, WsObject *o)
{
 const char *rel = ws_workspace_rel(path);

 wpe_seen_text_time(look, &o->text);
 o->size = (long long)wpe_seen_size(look);
 o->name = wpe_place_hash(rel ? rel : path);
 return wpe_seen_object_key(look, &o->dev, &o->ino);
}

/** ws_object_note - Remember which object a tracked file is.  Return: 0, or -1 out of memory. */
static int ws_object_note(const char *path, const WpeSeen *look)
{
 WsObject o;

 return ws_object_of(path, look, &o) ? ws_object_add(&o) : 0;
}

/** What the checkpoint knows of an object, under whatever name git tracked it. */
typedef enum {
 WS_OBJECT_NOT_TRACKED,
 WS_OBJECT_TRACKED_HERE,     /* git tracked this number at this name, and the text has the date and the size it had */
 WS_OBJECT_TRACKED,          /* the same at another name: git has the text */
 WS_OBJECT_OTHER_TEXT,       /* git tracked this number, and the text has another date or size: written since, or another file */
 WS_OBJECT_CANNOT_TELL
} WsObjectThen;

/** ws_object_then - Was the object at a name a file git tracked at the checkpoint? */
static WsObjectThen ws_object_then(const char *path, const WpeSeen *look)
{
 const WsObject *then = NULL;
 WsObject o;

 if (!ws_object_of(path, look, &o)) return WS_OBJECT_CANNOT_TELL;
 if (ck_objects_n > 0) then = bsearch(&o, ck_objects, (size_t)ck_objects_n, sizeof *ck_objects, ws_object_order);
 if (then && (then->text.tv_sec != o.text.tv_sec || then->text.tv_nsec != o.text.tv_nsec || then->size != o.size)) return WS_OBJECT_OTHER_TEXT;
 if (then) return then->name == o.name ? WS_OBJECT_TRACKED_HERE : WS_OBJECT_TRACKED;
 if (!ck_objects_whole || (ck_objects_dev && o.dev != ck_objects_dev)) return WS_OBJECT_CANNOT_TELL;
 return WS_OBJECT_NOT_TRACKED;
}

/** ws_objects_forget - Nobody can say which objects the checkpoint saw. */
static void ws_objects_forget(void)
{
 free(ck_objects);
 ck_objects = NULL;
 ck_objects_n = ck_objects_cap = ck_objects_whole = 0;
 ck_objects_dev = 0;
}

/** The first and the last line of the objects as text. */
#define WS_OBJECTS_FIRST "xwpe tracked objects 3\n"
#define WS_OBJECTS_LAST  "end\n"

/**
 * ws_objects_text - The objects for the next editor, malloc'd; NULL when there are none.
 *
 * A restart can give the disk another number, so the numbers are those of the project's own file system alone.
 */
static char *ws_objects_text(void)
{
 WpeFmtText t;
 WpeSeen root;
 WsObject here;
 int i;

 if (!ck_objects_whole || wpe_seen_look_name(ck_rdir, 0, &root) != 0 || !wpe_seen_object_key(&root, &here.dev, &here.ino)) return NULL;
 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, WS_OBJECTS_FIRST);
 for (i = 0; i < ck_objects_n; i++)
  if (ck_objects[i].dev == here.dev)
   wpe_fmt_add(&t, "%llx %lld %ld %lld %lx\n", ck_objects[i].ino, (long long)ck_objects[i].text.tv_sec,
               (long)ck_objects[i].text.tv_nsec, ck_objects[i].size, ck_objects[i].name);
 wpe_fmt_add(&t, WS_OBJECTS_LAST);
 return wpe_fmt_end_heap(&t, NULL);
}

/** ws_objects_take - The objects from their text.  Return: 0, or -1 when it is not whole: then nobody can say. */
static int ws_objects_take(const char *text)
{
 const char *at = text + sizeof WS_OBJECTS_FIRST - 1;
 WpeSeen root;
 WsObject here;
 char *end;

 ws_objects_forget();
 if (strncmp(text, WS_OBJECTS_FIRST, sizeof WS_OBJECTS_FIRST - 1) != 0 || wpe_seen_look_name(ck_rdir, 0, &root) != 0 ||
     !wpe_seen_object_key(&root, &here.dev, &here.ino)) return -1;
 while (isxdigit((unsigned char)*at) && strcmp(at, WS_OBJECTS_LAST) != 0) {
  here.ino = strtoull(at, &end, 16);
  if (*end != ' ') break;
  here.text.tv_sec = (time_t)strtoll(end, &end, 10);
  if (*end != ' ') break;
  here.text.tv_nsec = strtol(end, &end, 10);
  if (*end != ' ') break;
  here.size = strtoll(end, &end, 10);
  if (*end != ' ') break;
  here.name = strtoul(end, &end, 16);
  if (*end != '\n' || ws_object_add(&here) != 0) break;
  at = end + 1;
 }
 if (strcmp(at, WS_OBJECTS_LAST) != 0) {
  ws_objects_forget();
  return -1;
 }
 if (ck_objects_n > 0) qsort(ck_objects, (size_t)ck_objects_n, sizeof *ck_objects, ws_object_order);
 ck_objects_dev = here.dev;
 ck_objects_whole = 1;
 return 0;
}

/** ws_bits_forget - Another checkpoint takes the place. */
static void ws_bits_forget(void)
{
 ws_objects_forget();
 wpe_bits_free(&ck_bits);
 ws_bits_rows_forget();
 free(ck_bits_rows);
 ck_bits_rows = NULL;
 ck_bits_rows_cap = 0;
 ck_bits_cut = 0;
}

/** ws_bits_now - The bits of the plain file at a name.  Return: 1, or 0 for a link, a folder or nothing; errno says why a look failed. */
static int ws_bits_now(const char *path, mode_t *bits, WpeSeen *look)
{
 errno = 0;
 if (wpe_seen_look_name(path, 0, look) != 0 || wpe_seen_kind(look) != S_IFREG) return 0;
 *bits = wpe_seen_mode(look) & WS_MODE_BITS;
 return 1;
}

/* ---- the folders a revert works in ---------------------------------------------------------
   One owner of "this folder is closed to the revert": a read-only one of his, one the run closed, one the
   revert makes again.  Between ws_ways_begin and ws_ways_end each folder on the way to a file is opened, the
   outer ones first, and stays open; the end gives every one the bits it is owed, the inner ones first.  While
   one is open every look here says what it is owed, so no row and no decision sees the revert's own bits. */

/** What the folders are owed, in the checkpoint's folder, for an editor that is killed in a revert. */
#define WS_WAYS_LEAF "ways"

static WpeWays ws_ways;
static int     ws_ways_on;           /* a revert is at work */
static int     ws_one_answer;        /* it is of one file, by his answer about that one (f) */
static WpeWays ws_back_made;         /* the folders a revert took away or made again, with their bits: the way back does the opposite */

static int ws_revert_opens(const char *path, const WpeSeen *look, mode_t bits, WpeModeKept *kept);
static int ws_folder_was_nobodys(const char *path, const WpeSeen *before);

/** ws_folder_bits_raw - The bits a folder really has.  Return: 1, or 0 when no folder is at the name. */
static int ws_folder_bits_raw(const char *path, mode_t *bits, WpeSeen *look)
{
 if (wpe_seen_look_name(path, 0, look) != 0 || wpe_seen_kind(look) != S_IFDIR) return 0;
 *bits = wpe_seen_mode(look) & WS_MODE_BITS;
 return 1;
}

/** ws_bits_folder_now - The bits of a folder; of one the revert holds open, those it is owed.  Return: as above. */
static int ws_bits_folder_now(const char *path, mode_t *bits, WpeSeen *look)
{
 const WpeWay *way;

 if (!ws_folder_bits_raw(path, bits, look)) return 0;
 way = wpe_ways_find(&ws_ways, path);
 if (way && way->gave == *bits) *bits = way->owed;
 return 1;
}

/** ws_way_note - Write down what a folder is owed, then hold it in the list.  Return: 0, or -1 out of memory. */
static int ws_way_note(const char *path, mode_t gave, mode_t owed)
{
 char at[WPE_PATH_SIZE], *line;
 int first = ws_ways.n == 0, rc = -1;

 if (wpe_ways_set(&ws_ways, path, gave, owed) != 0) return -1;
 line = wpe_ways_line(wpe_ways_find(&ws_ways, path));
 if (line && ws_open_path(WS_WAYS_LEAF, at, sizeof at) == 0)
  rc = first ? wpe_journal_write_whole(at, line, strlen(line)) : wpe_journal_add(at, line, strlen(line), 0);
 if (rc != 0) wpe_ai_trace("revert way: not written down %s", path);      /* it goes back all the same, unless the editor is killed */
 free(line);
 return 0;
}

/** ws_way_open - Open one folder for the revert.  Return: 0 when he can work in it, -1 when the system refuses. */
static int ws_way_open(const char *path)
{
 WpeModeKept kept;
 WpeSeen look;
 mode_t found;
 int nobodys;

 if (wpe_ways_find(&ws_ways, path) || faccessat(AT_FDCWD, path, R_OK | W_OK | X_OK, AT_EACCESS) == 0) return 0;
 if (errno != EACCES || !ws_folder_bits_raw(path, &found, &look) || (found & S_IRWXU) == S_IRWXU) return -1;
 nobodys = ws_folder_was_nobodys(path, &look);      /* asked before the revert changes it, and before it is in the list */
 if (ws_way_note(path, found | S_IRWXU, found) != 0) return -1;
 wpe_ways_find(&ws_ways, path)->untouched = nobodys;
 if (ws_revert_opens(path, &look, found | S_IRWXU, &kept) != 0) {
  wpe_ways_drop(&ws_ways, path);
  return -1;
 }
 wpe_ai_trace("revert way opened %s %04o", path, (unsigned)found);
 return 0;
}

/**
 * ws_ways_to - Open the folders on the way to a file, from the workspace down.
 * @path: the file or folder; it is not opened itself.
 *
 * It ends at the first name that is missing (the revert makes the rest), that is a link, or that the system does
 * not let him open: the revert says why then.
 */
static void ws_ways_to(const char *path)
{
 char at[WPE_PATH_SIZE];
 WpeSeen look;
 mode_t bits;
 size_t len = strlen(ck_dir);

 if (!ws_ways_on || !ws_workspace_rel(path)) return;
 for (; path[len]; len += 1 + strcspn(path + len + 1, "/"))      /* it ends at the last part, which is the file */
  if (WPE_FMT_WHOLE(at, "%.*s", (int)len, path) != WPE_FMT_OK || !ws_folder_bits_raw(at, &bits, &look) || ws_way_open(at) != 0) return;
}

/** ws_ways_begin - A revert begins. */
static void ws_ways_begin(void)
{
 wpe_ways_free(&ws_ways);
 ws_ways_on = 1;
}

/** ws_bits_time_over - Has a look at many files taken too long?  Asked of the clock now and then. */
static int ws_bits_time_over(int i, long began)
{
 return i % WS_BITS_CLOCK_AT == WS_BITS_CLOCK_AT - 1 && ws_now_ms() - began > WS_BITS_LOOK_MS;
}

/**
 * ws_bits_note_tracked - At the checkpoint: note the bits of the files git tracks, and which objects they are.
 * @names/@n: git's list, which was asked for anyway.
 */
static void ws_bits_note_tracked(char *const *names, int n)
{
 long began = ws_now_ms();
 WpeSeen look;
 mode_t bits;
 int i;

 ws_bits_forget();
 for (i = 0; i < n && !ck_bits.cut; i++) {
  if (ws_bits_now(names[i], &bits, &look) && (wpe_bits_add(&ck_bits, names[i], bits) != 0 || ws_object_note(names[i], &look) != 0)) ck_bits.cut = 1;
  if (ws_bits_time_over(i, began) || i + 1 == wpe_test_fault_count(WPE_TEST_FAULT_BITS_LOOK_CUT)) ck_bits.cut = 1;
 }
 ck_objects_whole = !ck_bits.cut;
 if (ck_objects_n > 0) qsort(ck_objects, (size_t)ck_objects_n, sizeof *ck_objects, ws_object_order);
 wpe_bits_settle(&ck_bits);
 wpe_ai_trace("bits noted files=%ld others=%d cut=%d ms=%ld", ck_bits.looked, ck_bits.n, ck_bits.cut, ws_now_ms() - began);
}

/** ws_bits_shown_name - A file's name below the workspace as he opened it: the tables have that one.  Return: 0, or -1. */
static int ws_bits_shown_name(const char *path, char *shown, size_t n)
{
 const char *rel = ws_workspace_rel(path);
 size_t root = strlen(ck_rdir);

 if (!rel && strncmp(path, ck_rdir, root) == 0 && path[root] == '/') rel = path + root + 1;
 return rel ? wpe_path_join(shown, n, ck_dir, rel) : -1;
}

/** ws_bits_name_order - Two names of git's list, for bsearch: git gives it in this order. */
static int ws_bits_name_order(const void *a, const void *b)
{
 return strcmp(*(char *const *)a, *(char *const *)b);
}

/**
 * ws_bits_tracked - The bits of a file git tracked at the checkpoint.
 * Return: 1, or 0 when it did not track it, or no review has asked git yet.
 *
 * The table answers for the names of git's list alone, so the name is looked for there first: a file of his that
 * git does not track is never taken for one it does.
 */
static int ws_bits_tracked(const char *path, mode_t *bits)
{
 char shown[WPE_PATH_SIZE], *key = shown;

 if (ck_bits_names_n == 0 || ws_bits_shown_name(path, shown, sizeof shown) != 0) return 0;
 if (!bsearch(&key, ck_bits_names, (size_t)ck_bits_names_n, sizeof *ck_bits_names, ws_bits_name_order)) return 0;
 return wpe_bits_of(&ck_bits, shown, bits);
}

/** ws_bits_then - The bits a file had at the checkpoint, as the record or git's list knows it.  Return: 1, or 0. */
static int ws_bits_then(const char *path, mode_t *bits)
{
 if (ck_rec && wpe_ckrec_then_mode(ck_rec, path, bits)) return 1;
 return ck_mode == WS_CK_GIT && ws_bits_tracked(path, bits);
}

/** ws_bits_differ - Has a file other bits than at the checkpoint?  @path: a name git just gave, so the table knows it. */
static int ws_bits_differ(const char *path)
{
 WpeSeen look;
 mode_t was, now;

 return ws_bits_now(path, &now, &look) && wpe_bits_of(&ck_bits, path, &was) && was != now;
}

/** ws_bits_forbid_reading - Do its permission bits keep a plain file from being read? */
static int ws_bits_forbid_reading(const char *path)
{
 WpeSeen look;
 mode_t now;

 return ws_bits_now(path, &now, &look) && faccessat(AT_FDCWD, path, R_OK, AT_EACCESS) != 0 && errno == EACCES;
}

/** ws_is_out_of_reach - Is a name in a folder that cannot be entered? */
static int ws_is_out_of_reach(const char *path)
{
 WpeSeen look;
 mode_t now;

 return !ws_bits_now(path, &now, &look) && errno == EACCES;
}

/** ws_bits_text - What the checkpoint saw, for the next editor; NULL when it saw nothing. */
static char *ws_bits_text(void)
{
 return ck_bits.settled ? wpe_bits_text(&ck_bits) : NULL;
}

/** ws_bits_read_back - Take what the other editor's checkpoint saw.  Without it the review says that nobody looked. */
static void ws_bits_read_back(void)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 ws_bits_forget();
 if (ws_open_path(WS_OPEN_BITS_LEAF, path, sizeof path) == 0 && wpe_journal_read(path, &text, &len, &why) == 0 &&
     (strlen(text) != len || wpe_bits_read(&ck_bits, text, ck_rdir, ck_dir) != 0)) wpe_ai_trace("open run: the permission bits cannot be read");
 free(text);
 text = NULL;
 if (ws_open_path(WS_OPEN_OBJECTS_LEAF, path, sizeof path) == 0 && wpe_journal_read(path, &text, &len, &why) == 0 &&
     (strlen(text) != len || ws_objects_take(text) != 0)) wpe_ai_trace("open run: the tracked objects cannot be read");
 free(text);
}

/** ws_bits_row_order - By name, for qsort and bsearch. */
static int ws_bits_row_order(const void *a, const void *b)
{
 return strcmp(((const WsBitsRow *)a)->path, ((const WsBitsRow *)b)->path);
}

/** ws_bits_row_of - What the review found of a file's bits, or NULL. */
static const WsBitsRow *ws_bits_row_of(const char *path)
{
 WsBitsRow key;

 if (ck_bits_rows_n == 0) return NULL;
 memset(&key, 0, sizeof key);
 key.path = (char *)path;
 return bsearch(&key, ck_bits_rows, (size_t)ck_bits_rows_n, sizeof *ck_bits_rows, ws_bits_row_order);
}

/** ws_bits_rows_settle - Every file is in the list: put it in order, each file once (the record and git may both know one). */
static void ws_bits_rows_settle(void)
{
 int i, to = 0;

 if (ck_bits_rows_n == 0) return;
 qsort(ck_bits_rows, (size_t)ck_bits_rows_n, sizeof *ck_bits_rows, ws_bits_row_order);
 for (i = 1; i < ck_bits_rows_n; i++) {
  if (strcmp(ck_bits_rows[to].path, ck_bits_rows[i].path) == 0) free(ck_bits_rows[i].path);
  else ck_bits_rows[++to] = ck_bits_rows[i];
 }
 ck_bits_rows_n = to + 1;
}

/** ws_bits_row_keep - Remember a file or a folder with other bits. */
static void ws_bits_row_keep(const char *path, mode_t was, mode_t left, int folder)
{
 char *own;

 if (wpe_own_path_passes(ck_dir, ws_path_under_root(path, ck_dir))) return;
 if (ck_bits_rows_n == ck_bits_rows_cap) {
  int cap = ck_bits_rows_cap ? ck_bits_rows_cap * 2 : 16;
  WsBitsRow *grown = realloc(ck_bits_rows, (size_t)cap * sizeof *grown);

  if (!grown) return;
  ck_bits_rows = grown;
  ck_bits_rows_cap = cap;
 }
 own = ws_strdup(path);
 if (!own) return;
 ck_bits_rows[ck_bits_rows_n].path = own;
 ck_bits_rows[ck_bits_rows_n].folder = folder;
 ck_bits_rows[ck_bits_rows_n].was = was;
 ck_bits_rows[ck_bits_rows_n++].left = left;
}

/**
 * ws_bits_object_now - The bits of the file or the folder a row or an entry about bits is of.
 * Return: 1, or 0 when it is gone or something else is at its name now: a folder in the place of a file never has
 * the file's bits.
 */
static int ws_bits_object_now(const char *path, mode_t *bits, WpeSeen *look)
{
 const WsBitsRow *row = ck_mode == WS_CK_KEPT ? NULL : ws_bits_row_of(path);
 const WpeKeptFile *k = ck_mode == WS_CK_KEPT ? wpe_kept_find(&ck_kept, path) : NULL;

 if (!(row && row->folder) && ws_bits_now(path, bits, look)) return 1;
 if ((row && !row->folder) || (k && k->after[0])) return 0;
 return ws_bits_folder_now(path, bits, look);
}

/** ws_bits_of_record - A file the record saw with other bits. */
static void ws_bits_of_record(const char *path, mode_t was, mode_t now, void *data)
{
 (void)data;
 ws_bits_row_keep(path, was & WS_MODE_BITS, now & WS_MODE_BITS, 0);
}

/** ws_bits_of_folder - A folder the checkpoint saw: has it other bits now? */
static void ws_bits_of_folder(const char *path, mode_t was, void *data)
{
 WpeSeen look;
 mode_t now;

 (void)data;
 was &= WS_MODE_BITS;
 if (ws_bits_folder_now(path, &now, &look) && now != was) ws_bits_row_keep(path, was, now, 1);
}

/** ws_folder_is_closed - Can he not read a folder, or not enter it?  Then nobody can say what is in it. */
static int ws_folder_is_closed(const char *path)
{
 return faccessat(AT_FDCWD, path, R_OK | X_OK, AT_EACCESS) != 0 && errno == EACCES;
}

/** ws_note_closed - Note a folder that cannot be entered: the review says so, and "ALL" is not said. */
static void ws_note_closed(const char *path)
{
 WpeReadOutcome refused;

 wpe_read_outcome_errno(&refused, EACCES);
 wpe_ckrec_unreached(ck_rec, WPE_CK_NOW, WPE_CK_WHY_REFUSED, path, &refused);
}

/** ws_closed_folder_seen - A folder the checkpoint saw: when the run closed it, the record's own walk is refused there. */
static void ws_closed_folder_seen(const char *path, mode_t was, void *data)
{
 WpeSeen look;
 mode_t now;

 (void)data;
 if (!ws_bits_folder_now(path, &now, &look) || now == (was & WS_MODE_BITS) || !ws_folder_is_closed(path)) return;
 wpe_ckrec_walk(ck_rec, WPE_CK_NOW, path);
 ck_bits_closed++;
}

/* The folders the run made and closed: git passes over them without a word, so the walk that looks for the files
   that steer git says which ones it met. */
static char **ws_new_closed;
static int    ws_new_closed_n, ws_new_closed_cap;
static int    ck_hash_then_ok;       /* (below) the walk at the checkpoint was whole */
static char **ws_new_folders;        /* all folders the run made: the kept list names them */
static int    ws_new_folders_n, ws_new_folders_cap;
static WpeKeptList ck_folders_then;  /* the folders there were at the checkpoint, by name; its root is the workspace as it was opened */

/** ws_new_closed_forget - A new walk begins. */
static void ws_new_closed_forget(void)
{
 wpe_ai_free_list(ws_new_folders, ws_new_folders_n);
 ws_new_folders = NULL;
 ws_new_folders_n = ws_new_folders_cap = 0;
 wpe_ai_free_list(ws_new_closed, ws_new_closed_n);
 ws_new_closed = NULL;
 ws_new_closed_n = ws_new_closed_cap = 0;
}

/** ws_visit_new_closed - The walk met a folder: is it one the run made, and can nobody enter it? */
static void ws_visit_new_closed(const char *path, void *data)
{
 (void)data;
 if (ck_mode == WS_CK_KEPT) return;
 ws_visit_any_folder(path, NULL);
 if (ws_folder_is_closed(path) && ws_folder_is_the_runs(path))
  ws_list_push(&ws_new_closed, &ws_new_closed_n, &ws_new_closed_cap, ws_strdup(path));
}

/** ws_folder_then_add - One more folder the checkpoint saw.  @data: the list. */
static void ws_folder_then_add(const char *path, mode_t was, void *data)
{
 (void)was;
 (void)wpe_kept_add_folder(data, path, 0);
}

/** ws_folder_order - Two folders by name, for qsort and bsearch. */
static int ws_folder_order(const void *a, const void *b)
{
 return strcmp(((const WpeKeptFolder *)a)->path, ((const WpeKeptFolder *)b)->path);
}

/** ws_folders_then_take - The folders of the checkpoint, by name.  Of a run that was cut off they are those its editor wrote down. */
static void ws_folders_then_take(void)
{
 if (ws_cut.waits) return;
 wpe_kept_free(&ck_folders_then);
 if (ck_hash_then_ok && wpe_kept_begin(&ck_folders_then, ck_dir) == 0) wpe_ckrec_each_folder(ck_rec, ws_folder_then_add, &ck_folders_then);
 if (ck_folders_then.folders > 0) qsort(ck_folders_then.folder, (size_t)ck_folders_then.folders, sizeof *ck_folders_then.folder, ws_folder_order);
}

static int ck_folders_undated;       /* one was met that nobody can date, and there is no list of the old ones */
static int ck_folders_unreached;     /* the walk that asks for the run's folders did not meet them all */

/** ws_folder_older_than_run - With no whole list: was it made before the run?  Yes when nobody can tell, and that is noted. */
static int ws_folder_older_than_run(const char *path)
{
 WpeSeen look;

 if (!ws_cut.waits && wpe_seen_look_name(path, 0, &look) == 0 && wpe_seen_birth_told(&look))
  return wpe_ckrec_is_older_than_run(ck_rec, &look);
 ck_folders_undated = 1;
 return 1;
}

/**
 * ws_folder_was_then - Was this folder there at the checkpoint?  Yes when nobody can tell: no folder is taken for
 * the run's without a reason.
 *
 * A closed folder or a very large project leaves no whole list; then the time a folder was made answers, where the
 * system tells it.
 */
static int ws_folder_was_then(const char *path)
{
 WpeKeptFolder one = { (char *)path, 0 };

 if (ck_folders_then.folders == 0) return ws_folder_older_than_run(path);
 return bsearch(&one, ck_folders_then.folder, (size_t)ck_folders_then.folders, sizeof one, ws_folder_order) != NULL;
}

/** ws_folders_text - The folders of the checkpoint for the next editor, malloc'd; NULL when they are not all known. */
static char *ws_folders_text(void)
{
 ws_folders_then_take();
 return ck_folders_then.folders > 0 ? wpe_kept_text(&ck_folders_then) : NULL;
}

/** ws_folders_read_back - Take the folders the other editor's checkpoint saw.  The workspace opened by another name has none of these names. */
static void ws_folders_read_back(void)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 wpe_kept_free(&ck_folders_then);
 if (ws_open_path(WS_OPEN_FOLDERS_LEAF, path, sizeof path) != 0 || wpe_journal_read(path, &text, &len, &why) != 0) return;
 if (strlen(text) != len || wpe_kept_read(&ck_folders_then, text) != 0) wpe_ai_trace("open run: the folders cannot be read");
 free(text);
 if (ck_folders_then.root && strcmp(ck_folders_then.root, ck_dir) != 0) wpe_kept_free(&ck_folders_then);
 if (ck_folders_then.folders > 0) qsort(ck_folders_then.folder, (size_t)ck_folders_then.folders, sizeof *ck_folders_then.folder, ws_folder_order);
}

/** ws_new_folders_judge - The walk is over: of the folders it met those stay in the list that the run made. */
static void ws_new_folders_judge(void)
{
 int i, to = 0;

 ck_folders_undated = 0;
 if (ws_new_folders_n == 0) return;
 ws_folders_then_take();
 for (i = 0; i < ws_new_folders_n; i++) {
  if (ws_folder_was_then(ws_new_folders[i])) free(ws_new_folders[i]);
  else ws_new_folders[to++] = ws_new_folders[i];
 }
 ws_new_folders_n = to;
}

/** ws_visit_no_file - A walk that asks for folders alone met a file. */
static void ws_visit_no_file(const char *path, void *data)
{
 (void)path;
 (void)data;
}

/** ws_visit_any_folder - The walk met a folder: whose it is, is judged when the walk is over. */
static void ws_visit_any_folder(const char *path, void *data)
{
 (void)data;
 ws_list_push(&ws_new_folders, &ws_new_folders_n, &ws_new_folders_cap, ws_strdup(path));
}

/** ws_new_folders_find - Which folders did the run make?  For a look with no walk of its own: with no git, nothing steers one. */
static void ws_new_folders_find(void)
{
 ws_new_closed_forget();
 ck_folders_unreached = !ws_walk_tree(ck_dir, ws_visit_no_file, ws_visit_any_folder, NULL);
 ws_new_folders_judge();
}

/** ws_kept_folders - Put the folders the run made into the list; @asks: they may be the user's.  Return: 0, or -1 out of memory. */
static int ws_kept_folders(WpeKeptList *l, int asks)
{
 int i;

 for (i = 0; i < ws_new_folders_n; i++) if (wpe_kept_add_folder(l, ws_new_folders[i], asks) != 0) return -1;
 return 0;
}

/** ws_is_new_closed - Is this folder one of them, and closed still? */
static int ws_is_new_closed(const char *path)
{
 return ws_list_has(ws_new_closed, ws_new_closed_n, path) && ws_folder_is_closed(path);
}

/** ws_row_of_new_closed - The row of one of them. */
static void ws_row_of_new_closed(ws_change **c, int *n, int *cap, const char *path)
{
 int before = *n;

 ws_add_change(c, n, cap, path, 1, WS_NEW_CLOSED, WPE_CK_BITS);
 if (*n > before) (*c)[*n - 1].folder = 1;
}

/** ws_new_closed_rows - A row for each of them: r leaves it, for nobody has seen what is in it; f opens it and shows that. */
static void ws_new_closed_rows(ws_change **c, int *n, int *cap)
{
 int i;

 for (i = 0; i < ws_new_closed_n; i++) {
  wpe_ckrec_walk(ck_rec, WPE_CK_NOW, ws_new_closed[i]);      /* it is refused there: "not seen" */
  ws_row_of_new_closed(c, n, cap, ws_new_closed[i]);
 }
}

/**
 * ws_look_for_closed - Before the files are judged: which folders did the run close?
 *
 * What the user gets: a file in a folder nobody can enter is "not seen" and never "removed": git passes over such a
 * folder without a word.
 */
static void ws_look_for_closed(void)
{
 ck_bits_closed = 0;
 if (ck_mode != WS_CK_KEPT) wpe_ckrec_each_folder(ck_rec, ws_closed_folder_seen, NULL);
}

/* ---- the folders a revert has opened again ------------------------------------------------ */

static char **ws_opened;             /* opened since the last look: what is in them is how the run left it */
static int    ws_opened_n, ws_opened_cap;

static char **ws_unsure;             /* opened since the last look too, but somebody may have been in them: nothing in them is known to be the run's */
static int    ws_unsure_n, ws_unsure_cap;

/** A folder whose bits the run changed, or a file it left unreadable, as the look at the run's end found it. */
typedef struct {
 char   *path;
 WpeSeen left;            /* how the run left it: what was changed later than this is not the run's */
 WpeSeen look;            /* the same, or as the revert itself left it since: with any other look somebody touched it */
} WsLeftFolder;

static WsLeftFolder *ws_left_folders;
static int           ws_left_folders_n;

/** ws_left_folders_forget - Another look, or another checkpoint, takes the place. */
static void ws_left_folders_forget(void)
{
 int i;

 for (i = 0; i < ws_left_folders_n; i++) free(ws_left_folders[i].path);
 free(ws_left_folders);
 ws_left_folders = NULL;
 ws_left_folders_n = 0;
}

/** ws_left_folder - The remembered look of a folder, or NULL when none was taken. */
static WsLeftFolder *ws_left_folder(const char *path)
{
 int i;

 for (i = 0; i < ws_left_folders_n; i++) if (strcmp(ws_left_folders[i].path, path) == 0) return &ws_left_folders[i];
 return NULL;
}

/** ws_left_folder_note - Remember a folder as it is now: nobody but the run and the revert has touched it.  Without memory it stays unknown. */
static void ws_left_folder_note(const char *path)
{
 WsLeftFolder *left = ws_left_folder(path), *grown;
 WpeSeen look;

 if (wpe_seen_look_name(path, 0, &look) != 0) return;
 if (!left) {
  grown = realloc(ws_left_folders, ((size_t)ws_left_folders_n + 1) * sizeof *grown);
  if (!grown) return;
  ws_left_folders = grown;
  left = &grown[ws_left_folders_n];
  left->path = ws_strdup(path);
  if (!left->path) return;
  left->left = look;
  ws_left_folders_n++;
 }
 left->look = look;
}

/**
 * ws_left_folders_take - The run has ended: remember each folder whose bits it changed, as it is now.
 * @c/@n: the rows of the look.
 *
 * What the user gets: r can tell a folder nobody has touched since from one he opened and closed again himself.
 */
static void ws_left_folders_take(const ws_change *c, int n)
{
 int i;

 ws_left_folders_forget();
 for (i = 0; i < n; i++) if (c[i].folder || ws_bits_forbid_reading(c[i].path)) ws_left_folder_note(c[i].path);
}

/**
 * ws_folder_is_as_left - Has nobody touched this folder since the run ended?
 * @path: the folder; @now: a look at it, taken before the revert changes anything of it.
 * Return: 1 when it is the same folder, untouched; 0 when it is not, or no look says how the run left it.
 */
static int ws_folder_is_as_left(const char *path, const WpeSeen *now)
{
 const WsLeftFolder *left = ws_left_folder(path);

 return left && wpe_seen_judge_untouched(&left->look, now) == WPE_SEEN_SAME;
}

/**
 * ws_opened_add - The revert opens a folder: may what is in it be taken for the run's?
 * @path: the folder; @nobodys: ws_folder_was_nobodys, asked before it was opened.
 *
 * With a folder somebody was in nothing is sure: each file in it is judged as in an open folder, where a file that the
 * look at the run's end did not know is his.
 */
static void ws_opened_add(const char *path, int nobodys)
{
 if (nobodys)
  ws_list_push(&ws_opened, &ws_opened_n, &ws_opened_cap, ws_strdup(path));
 else {
  ws_list_push(&ws_unsure, &ws_unsure_n, &ws_unsure_cap, ws_strdup(path));
  wpe_ai_trace("changeset folder was touched since the run %s", path);
 }
}

/** ws_nearest_above - The innermost of these folders a name is in, or NULL. */
static const char *ws_nearest_above(char *const *folder, int n, const char *path)
{
 const char *nearest = NULL;
 size_t longest = 0;
 int i;

 for (i = 0; i < n; i++) {
  size_t len = strlen(folder[i]);

  if (strncmp(path, folder[i], len) != 0 || path[len] != '/' || (nearest && len <= longest)) continue;
  nearest = folder[i];
  longest = len;
 }
 return nearest;
}

/** ws_opened_forget - The look was made. */
static void ws_opened_forget(void)
{
 wpe_ai_free_list(ws_unsure, ws_unsure_n);
 ws_unsure = NULL;
 ws_unsure_n = ws_unsure_cap = 0;
 wpe_ai_free_list(ws_opened, ws_opened_n);
 ws_opened = NULL;
 ws_opened_n = ws_opened_cap = 0;
}

/**
 * ws_is_just_opened - Is this the run's, although the look at the run's end did not see it?
 * @path: a file or a folder that is there.
 *
 * It is when the innermost folder the revert opened on the way to it was nobody's since the run ended, and it was
 * itself changed no later than the run closed that folder.  A program that had the file open, and one that writes
 * through another name of it, need not enter the folder: only the file's own look tells of them.
 */
static int ws_is_just_opened(const char *path)
{
 const char *opened = ws_nearest_above(ws_opened, ws_opened_n, path), *unsure = ws_nearest_above(ws_unsure, ws_unsure_n, path);
 const WsLeftFolder *folder = opened ? ws_left_folder(opened) : NULL;
 const WpeWay *way = wpe_ways_find(&ws_ways, path);
 WpeSeen look;

 if (!folder || (unsure && strlen(unsure) > strlen(opened))) return 0;
 if (way) return way->untouched;                 /* the revert opened it itself, and asked before that */
 if (wpe_seen_look_name(path, 0, &look) != 0) return 0;
 if (ws_left_folder(path)) return ws_folder_is_as_left(path, &look);      /* the revert opened it and gave it its bits again */
 return wpe_seen_changed_by_then(&look, &folder->left);
}

/**
 * ws_folder_was_nobodys - Was nobody in this folder since the run ended?
 * @path: the folder; @before: a look at it, taken before the revert changes anything of it.
 *
 * To open a folder is to change its bits, and to put a name into it or take one out changes it too: all that shows in
 * its look, so nobody did it when it is as the run left it.  What does not show is a write to a file in it, by its name
 * through an x bit, or by a program that had it open: the file's own look tells that (ws_is_just_opened).  A folder the
 * look at the run's end could not reach was closed in by an outer one: when nobody was in that, nobody was in this, and
 * it is remembered as it is now, for the files in it.
 */
static int ws_folder_was_nobodys(const char *path, const WpeSeen *before)
{
 if (ws_left_folder(path)) return ws_folder_is_as_left(path, before);
 if (!ws_is_just_opened(path)) return 0;
 ws_left_folder_note(path);
 return 1;
}

/** ws_bits_look_tracked - At the review: the files git tracked at the checkpoint, by its own index. */
static void ws_bits_look_tracked(void)
{
 long began = ws_now_ms();
 char **names;
 int n, i, out_of_reach = 0;
 mode_t was, now;
 WpeSeen look;

 if (!ck_bits.settled) {
  ck_bits_cut = 1;                    /* the bits the other editor saw cannot be read */
  return;
 }
 if (ws_git_list("ls-files -z -- .", &names, &n, WS_GITQ_TRACKED) != WS_GIT_YES) return;     /* a silent git is said once, for all it would have shown */
 for (i = 0; i < n; i++) {
  if (ws_bits_time_over(i, began)) { ck_bits_cut = 1; break; }
  if (!ws_bits_now(names[i], &now, &look)) {
   out_of_reach |= errno == EACCES;
   continue;
  }
  if (!wpe_bits_of(&ck_bits, names[i], &was)) continue;
  if (was != now) ws_bits_row_keep(names[i], was, now, 0);
 }
 if (out_of_reach && ck_bits_closed == 0) ck_bits_cut = 1;      /* and no folder is known to be the cause */
 ck_bits_names = names;
 ck_bits_names_n = n;
}

/**
 * ws_bits_are_his - Were the bits of a file changed after the run had ended?
 * @path: a file as the review names it; @now: its bits.
 *
 * As ws_is_written_since, for the bits: the list made when the run ended says which it left.
 */
static int ws_bits_are_his(const char *path, mode_t now)
{
 const WpeKeptFile *k;

 if (!ck_kept_current || ck_mode == WS_CK_KEPT || ck_bits_cut) return 0;
 k = wpe_kept_find(&ck_kept, path);
 if (!k) return !ws_is_just_opened(path);
 return (k->left == WPE_KEPT_NO_MODE ? !k->gone : (long)now != k->left);
}

/** ws_bits_of_his - The bits he gave a file himself since the run: a revert of its text leaves them.  Return: 1, or 0. */
static int ws_bits_of_his(const char *path, mode_t *bits)
{
 char shown[WPE_PATH_SIZE];
 const WpeKeptFile *k;
 WpeSeen look;

 if (ws_bits_shown_name(path, shown, sizeof shown) != 0 || !ws_bits_now(shown, bits, &look)) return 0;
 if (ck_mode != WS_CK_KEPT) return ws_bits_are_his(shown, *bits);
 k = wpe_kept_find(&ck_kept, shown);
 return k && k->left != WPE_KEPT_NO_MODE && (long)*bits != k->left;
}

/** ws_bits_row_since - The row of a file whose bits are his own, unless a row of its text stands before it. */
static void ws_bits_row_since(ws_change **c, int *n, int *cap, const char *path)
{
 WpeCkVerdict since = wpe_ckrec_verdict_kept(WPE_CK_CHANGED_SINCE, path, WPE_CK_NO_IMAGE);
 int i;

 for (i = 0; i < *n; i++) if (strcmp((*c)[i].path, path) == 0) return;
 ws_rows_of_verdict(c, n, cap, &since);
}

/** ws_row_of_bits - The one row about the bits of a file: "mode 0644 to 0755". */
static void ws_row_of_bits(ws_change **c, int *n, int *cap, const char *path, int folder, mode_t was, mode_t left,
                           WpeCkVerdictKind kind)
{
 char text[WS_BITS_ROW_MAX];
 int before = *n;

 wpe_ckrec_bits_row(text, sizeof text, folder, (unsigned)was, (unsigned)left);
 ws_add_change(c, n, cap, path, 1, text, kind);
 if (*n > before) (*c)[*n - 1].folder = folder;
}

/** ws_bits_rows_add - A row for each file with other bits, behind its other rows. */
static void ws_bits_rows_add(ws_change **c, int *n, int *cap)
{
 int i;

 ws_bits_rows_forget();
 ck_bits_cut = ck_mode == WS_CK_GIT && ck_bits.cut;
 wpe_ckrec_bits_changed(ck_rec, ws_bits_of_record, NULL);
 wpe_ckrec_each_folder(ck_rec, ws_bits_of_folder, NULL);
 if (ck_mode == WS_CK_GIT) ws_bits_look_tracked();
 ws_bits_rows_settle();
 if (ck_bits_cut) wpe_ckrec_unreached(ck_rec, WPE_CK_NOW, WPE_CK_WHY_BITS, ck_dir, NULL);
 for (i = 0; i < ck_bits_rows_n; i++) {
  if (ws_bits_are_his(ck_bits_rows[i].path, ck_bits_rows[i].left)) {
   ws_bits_row_since(c, n, cap, ck_bits_rows[i].path);
   continue;
  }
  ws_row_of_bits(c, n, cap, ck_bits_rows[i].path, ck_bits_rows[i].folder, ck_bits_rows[i].was, ck_bits_rows[i].left, WPE_CK_BITS);
 }
 wpe_ai_trace("bits rows=%d cut=%d", ck_bits_rows_n, ck_bits_cut);
}

/**
 * ws_collect_changes - Build the review's rows from the record.
 * @c/@n: receive the rows.
 * Return: how many rows.
 *
 * Both modes fill the one record and read its verdicts; git mode adds the
 * tracked files git says changed.  The record's notes (a place not reached) are
 * what the caller says next.
 */
static int ws_collect_changes(ws_change **c, int *n)
{
 int cap = 0;
 *c = NULL; *n = 0;
 ws_sentences_forget();
 ws_hash_review_guard();               /* before the first git of the review: does the run steer git? */
 if (ck_mode == WS_CK_GIT) {
  ws_record_side_git();
  ws_look_for_closed();
  ws_collect_git_edits(c, n, &cap);
  ws_rows_of_record(c, n, &cap);
  ws_hash_rows_add(c, n, &cap);
 } else if (ck_mode == WS_CK_SNAPSHOT) ws_collect_snapshot(c, n, &cap);
 else if (ck_mode == WS_CK_KEPT) ws_collect_kept(c, n, &cap);
 if (ck_mode != WS_CK_KEPT) ws_bits_rows_add(c, n, &cap);
 if (ck_mode != WS_CK_KEPT) ws_new_closed_rows(c, n, &cap);
 ws_opened_take_over(*c, *n);
 ws_answered_drop(*c, n);
 return *n;
}

static void ws_free_changes(ws_change *c, int n)
{
 int i;
 for (i = 0; i < n; i++) { free(c[i].path); free(c[i].text); }
 free(c);
}

/* ---- what a listed file was when the review read it ---------------------------------------
   The review reads each listed file (a streamed digest, what it is, its executable bit) before
   its row's diff is built and again after, and builds again when they differed, so a file that is being written is said and never
   committed.  `c` reads each file once more, copies those bytes into the stage and compares
   them with what the review recorded: what the commit holds is what the review showed. */
static const char *ws_path_under_root(const char *path, const char *root);

#define WS_ROW_READ_TRIES   3
#define WS_ID_READ_WHAT     "listed file"
#define WS_DIGEST_CHUNK     65536

/**
 * ws_ident_digest_fd - Digest what is left of a descriptor, a block at a time.
 * @fd: an open regular file; @id: receives the digest.
 * Return: 0, or -1 when a read failed.
 *
 * What the user gets: a file of any size is identified without being held in memory.
 */
static int ws_ident_digest_fd(int fd, WsIdent *id)
{
 unsigned char buf[WS_DIGEST_CHUNK];
 WpeRunHashStream s;
 ssize_t got;

 wpe_runhash_stream_begin(&s);
 for (;;) {
  got = read(fd, buf, sizeof buf);
  if (got < 0 && errno == EINTR) continue;
  if (got < 0) return -1;
  if (got == 0) break;
  wpe_runhash_stream_add(&s, buf, (size_t)got);
 }
 wpe_runhash_stream_hex(&s, id->sha);
 return 0;
}

/**
 * ws_ident_look_same - Is this still the object, untouched, the identity recorded?
 * @id: what the review recorded; @now: a look made just now.
 *
 * What the user gets: a file written and put back between two reads of it still differs here,
 * because its status-change time is set by the kernel and no writer can restore it.  The one
 * owner of such judgements (we_seen.c) answers.
 */
static int ws_ident_look_same(const WsIdent *id, const WpeSeen *now)
{
 return wpe_seen_judge_untouched(&id->seen, now) == WPE_SEEN_SAME;
}

/**
 * ws_ident_of_link - The identity of a link: a digest of where it points.
 * @full: the link's path; @id: receives the identity.
 */
static void ws_ident_of_link(const char *full, WsIdent *id)
{
 char target[WPE_PATH_SIZE];
 WpeSeen after;
 ssize_t len;

 if (wpe_seen_look_name(full, 0, &id->seen) != 0) {
  id->what = WS_ID_OTHER;
  return;
 }
 len = readlink(full, target, sizeof target);
 if (len < 0 || (size_t)len >= sizeof target) {
  id->what = WS_ID_OTHER;
  return;
 }
 id->what = WS_ID_LINK;
 wpe_runhash_sha256_hex(target, (size_t)len, id->sha);
 if (wpe_seen_look_name(full, 0, &after) != 0 || !ws_ident_look_same(id, &after)) id->what = WS_ID_CHANGING;
}

/**
 * ws_ident_take - Read one listed file and say what it is now.
 * @full: the file's path; @id: receives the identity; @size: receives a file's size.
 *
 * What the user gets: a file, a link and a removal are the three things a commit can hold;
 * anything else (a folder, a pipe) is said, and not committed.
 */
static void ws_ident_take(const char *full, WsIdent *id, size_t *size)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN_NOFOLLOW(WS_ID_READ_WHAT);
 WpeReadOutcome o;
 WpeSeen after;
 int fd;

 memset(id, 0, sizeof *id);
 *size = 0;
 fd = wpe_read_open(full, &ask, &o);
 if (fd >= 0) {
  (void)wpe_seen_look_fd(fd, &id->seen);
  id->what = ws_ident_digest_fd(fd, id) == 0 ? WS_ID_FILE : WS_ID_CHANGING;
  if (wpe_seen_look_fd(fd, &after) != 0 || !ws_ident_look_same(id, &after)) id->what = WS_ID_CHANGING;   /* written while it was read */
  id->exec = (o.mode & S_IXUSR) != 0;
  *size = (size_t)o.size;
  close(fd);
 } else if (o.why == WPE_READ_IS_A_LINK) ws_ident_of_link(full, id);
 else if (wpe_read_outcome_missing(&o)) id->what = WS_ID_GONE;
 else id->what = WS_ID_OTHER;
}

/**
 * ws_door_text - The digest of a file as it is, for the door, whatever its size.
 * @real: the file; @now: receives its digest (not known when the name is not a regular file now,
 * is gone, or changed while it was read); @size: receives the size.
 *
 * What the user gets: the door compares the file with what the checkpoint holds by its bytes, a
 * file of any size read a block at a time and never held whole.
 */
static void ws_door_text(const char *real, WpeCkText *now, size_t *size)
{
 WsIdent id;

 memset(now, 0, sizeof *now);
 ws_ident_take(real, &id, size);
 if (id.what != WS_ID_FILE) return;
 WPE_FMT_SHOWN(now->hex, "%s", id.sha);
 now->known = 1;
}

/** ws_ident_same - Is this the identity the review recorded? */
static int ws_ident_same(const WsIdent *a, const WsIdent *b)
{
 if (a->what != b->what) return 0;
 if (a->what == WS_ID_GONE || a->what == WS_ID_OTHER) return 1;
 if (!ws_ident_look_same(b, &a->seen)) return 0;   /* b is what was recorded, a is the look now */
 return a->exec == b->exec && strcmp(a->sha, b->sha) == 0;
}

/** What the review recorded of one listed file, by the path its rows name it by. */
typedef struct { char *path; WsIdent id; } WsIdRow;

/* The files he said yes to, one by one, in a review he then left for later, as they were when he answered.  His
   answer stands: the review does not list them again, and r after it does not take them back. */
static WsIdRow *ws_answered;
static int      ws_answered_n;

/** ws_answered_forget - The review is over, or another checkpoint begins: no single answer is held. */
static void ws_answered_forget(void)
{
 int i;

 for (i = 0; i < ws_answered_n; i++) free(ws_answered[i].path);
 free(ws_answered);
 ws_answered = NULL;
 ws_answered_n = 0;
}

/** ws_answered_add - He keeps this file: hold the answer while the file stays as it is now. */
static void ws_answered_add(const char *path)
{
 WsIdRow *grown = realloc(ws_answered, (size_t)(ws_answered_n + 1) * sizeof *grown);
 size_t size;

 if (!grown) return;                  /* he is asked about it once more, no more than that */
 ws_answered = grown;
 grown[ws_answered_n].path = strdup(path);
 if (!grown[ws_answered_n].path) return;
 ws_ident_take(path, &grown[ws_answered_n].id, &size);
 if (grown[ws_answered_n].id.what == WS_ID_FILE) ws_open_say_text(WPE_OPENRUN_KEPT, path, grown[ws_answered_n].id.sha);
 ws_answered_n++;
}

/** ws_answered_holds - Did he answer for this file, and is it still what he answered about? */
static int ws_answered_holds(const char *path)
{
 WsIdent now;
 size_t size;
 int i;

 for (i = 0; i < ws_answered_n; i++) {
  if (strcmp(ws_answered[i].path, path) != 0) continue;
  ws_ident_take(path, &now, &size);
  if (ws_ident_same(&now, &ws_answered[i].id)) return 1;
 }
 return 0;
}

/** ws_answered_drop - Take the rows of the files he answered for out of the review. */
static void ws_answered_drop(ws_change *c, int *n)
{
 int i, to = 0;

 if (ws_answered_n == 0) return;
 for (i = 0; i < *n; i++) {
  if (ws_answered_holds(c[i].path)) {
   free(c[i].path);
   free(c[i].text);
  } else c[to++] = c[i];
 }
 *n = to;
}

/* ---- the files r changed and could not finish ------------------------------
   A full disk, or any other failed write, can leave the beginning of an old text under the name.  What stands there
   is then neither the run's nor his, and the old text is the only whole one.  Each such name is held here with what
   the failed revert left at it, and in the record of the file in hand, so that every later start knows it too.  While
   it still stands so and he has not answered for it, the review and its old texts stay and r puts the text back. */
typedef struct { char *rel; WsIdKind what; char sha[WPE_RUNHASH_HEX]; } WsHalf;

static WsHalf *ws_half;
static int     ws_half_n;

/** ws_half_find - The place of this workspace name among the half written files, or -1. */
static int ws_half_find(const char *rel)
{
 int i;

 for (i = 0; rel && i < ws_half_n; i++) if (strcmp(ws_half[i].rel, rel) == 0) return i;
 return -1;
}

/** ws_half_set - Hold what a failed revert left at a name. */
static void ws_half_set(const char *rel, WsIdKind what, const char *sha)
{
 int i = ws_half_find(rel);
 WsHalf *grown;

 if (i < 0) {
  grown = realloc(ws_half, ((size_t)ws_half_n + 1) * sizeof *grown);
  if (!grown) return;
  ws_half = grown;
  if (!(ws_half[ws_half_n].rel = ws_strdup(rel))) return;
  i = ws_half_n++;
 }
 ws_half[i].what = what;
 WPE_FMT_SHOWN(ws_half[i].sha, "%s", sha);
}

/** ws_half_note - A revert left this file unfinished: hold what stands there now. */
static void ws_half_note(const char *path)
{
 const char *rel = ws_workspace_rel(path);
 WsIdent now;
 size_t size;

 if (!rel) return;
 ws_ident_take(path, &now, &size);
 ws_half_set(rel, now.what, now.sha);
}

/** ws_half_drop - This file has its old text whole again. */
static void ws_half_drop(const char *path)
{
 int i = ws_half_find(ws_workspace_rel(path));

 if (i < 0) return;
 free(ws_half[i].rel);
 ws_half[i] = ws_half[--ws_half_n];
}

/** ws_half_forget - Another checkpoint takes the place. */
static void ws_half_forget(void)
{
 int i;

 for (i = 0; i < ws_half_n; i++) free(ws_half[i].rel);
 free(ws_half);
 ws_half = NULL;
 ws_half_n = 0;
}

/** ws_folder_is_a_link_above - Is a folder between the workspace and this file a link now?  Then a name that seems gone cannot be told to be. */
static int ws_folder_is_a_link_above(const char *path)
{
 const char *rel = ws_workspace_rel(path), *slash;
 char at[WPE_PATH_SIZE];
 struct stat st;

 for (slash = rel ? strchr(rel, '/') : NULL; slash; slash = strchr(slash + 1, '/')) {
  if (WPE_FMT_WHOLE(at, "%.*s", (int)(slash - path), path) != WPE_FMT_OK) return 0;
  if (lstat(at, &st) == 0 && S_ISLNK(st.st_mode)) return 1;
 }
 return 0;
}

/**
 * ws_half_got_its_line_end - Is this file what the failed revert left, saved since from a window?
 *
 * What the user gets: a Save ends the line the disk cut off, and does no more to it.  Such a file is as half written
 * as before, so its old text stays.
 */
static int ws_half_got_its_line_end(const char *path, const char *sha)
{
 WpeReadOutcome ro;
 WpeCkText cut;
 size_t len;
 char *text = ws_read_before_image(path, &len, &ro);

 memset(&cut, 0, sizeof cut);
 if (text && len > 0 && text[len - 1] == '\n') ws_text_of_bytes(&cut, text, len - 1);
 free(text);
 return cut.known && strcmp(cut.hex, sha) == 0;
}

/**
 * ws_half_is - Does this file still stand as a failed revert left it, with its old text owed to him?
 *
 * What the user gets: one he wrote since, or answered for, is his own and is not written over.
 */
static int ws_half_is(const char *path)
{
 int i = ws_half_find(ws_workspace_rel(path));
 WsIdent now;
 size_t size;

 if (i < 0 || ck_back_way || ws_answered_holds(path)) return 0;
 ws_ident_take(path, &now, &size);
 if (now.what == WS_ID_GONE && ws_folder_is_a_link_above(path)) return 1;
 return now.what == ws_half[i].what && (strcmp(now.sha, ws_half[i].sha) == 0 || ws_half_got_its_line_end(path, ws_half[i].sha));
}
static WsIdRow *ws_ids;
static int      ws_ids_n;

/** ws_ids_forget - Let go of what the review recorded of the files it listed. */
static void ws_ids_forget(void)
{
 int i;

 for (i = 0; i < ws_ids_n; i++) free(ws_ids[i].path);
 free(ws_ids);
 ws_ids = NULL;
 ws_ids_n = 0;
}

/**
 * ws_id_of - What the review recorded of a file.
 * @path: the path its rows name it by.
 * Return: the record, or NULL when the file was not listed (or none was taken).
 */
static const WsIdent *ws_id_of(const char *path)
{
 int i;

 for (i = 0; i < ws_ids_n; i++)
  if (strcmp(ws_ids[i].path, path) == 0) return &ws_ids[i].id;
 return NULL;
}

/**
 * ws_path_on_disk - The path of a listed file on the disk.
 * @path: the path its rows name it by; @full/@sz: receive it.
 * Return: 0, or -1 when the file is not below the workspace or the path does not fit.
 */
static int ws_path_on_disk(const char *path, char *full, size_t sz)
{
 const char *rel = ws_path_under_root(path, ck_dir);

 if (rel == path) return -1;
 return wpe_path_join(full, sz, ck_dir, rel) == 0 ? 0 : -1;
}

/**
 * ws_ids_note - Read one listed file and record what it is, once.
 * @path: the path its rows name it by.
 * Return: 0, or -1 out of memory.
 *
 * A file that is not below the workspace has no identity a commit can be made from, and `c` says so.
 */
static int ws_ids_note(const char *path)
{
 char full[WPE_PATH_SIZE];
 WsIdRow *grown;
 size_t size;

 if (ws_id_of(path)) return 0;
 grown = realloc(ws_ids, (size_t)(ws_ids_n + 1) * sizeof *grown);
 if (!grown) return -1;
 ws_ids = grown;
 ws_ids[ws_ids_n].path = ws_strdup(path);
 if (!ws_ids[ws_ids_n].path) return -1;
 if (ws_path_on_disk(path, full, sizeof full) != 0) {
  memset(&ws_ids[ws_ids_n].id, 0, sizeof ws_ids[ws_ids_n].id);
  ws_ids[ws_ids_n].id.what = WS_ID_OTHER;
 } else ws_ident_take(full, &ws_ids[ws_ids_n].id, &size);
 ws_ids_n++;
 return 0;
}

/**
 * ws_review_idents - Record what every listed file is, for the commit `c` makes later.
 * @c/@n: the rows just built.
 */
static void ws_review_idents(const ws_change *c, int n)
{
 int i;

 ws_ids_forget();
 for (i = 0; i < n; i++)
  if (ws_ids_note(c[i].path) != 0) break;
}

/**
 * ws_ids_cover - Do the recorded files and the rows name the same paths?
 * @c/@n: the rows just built.
 * Return: 1 when every row's path was recorded and nothing else was, else 0.
 *
 * What the user gets: a file the rows name that was not read before their diffs were built
 * is never taken as reviewed.
 */
static int ws_ids_cover(const ws_change *c, int n)
{
 int i, j;

 for (i = 0; i < n; i++)
  if (!ws_id_of(c[i].path)) return 0;
 for (i = 0; i < ws_ids_n; i++) {
  for (j = 0; j < n; j++)
   if (strcmp(ws_ids[i].path, c[j].path) == 0) break;
  if (j == n) return 0;
 }
 return 1;
}

/**
 * ws_ids_mark_unread - Mark every row's file that was not read before its diff as changing.
 * @c/@n: the rows just built.
 *
 * The last try of the review: such a file has no identity the commit can vouch for, so `c`
 * says it and commits nothing of it.
 */
static void ws_ids_mark_unread(const ws_change *c, int n)
{
 int i;

 for (i = 0; i < n; i++) {
  if (ws_id_of(c[i].path)) continue;
  if (ws_ids_note(c[i].path) != 0) return;
  memset(&ws_ids[ws_ids_n - 1].id, 0, sizeof ws_ids[ws_ids_n - 1].id);
  ws_ids[ws_ids_n - 1].id.what = WS_ID_CHANGING;
 }
}

/**
 * ws_review_idents_differ - Read every recorded file again and say whether any is not what was recorded.
 * @final: the last try, which marks such a file as changing for good.
 * Return: 1 when a file differs from what the review recorded of it, else 0.
 *
 * What the user gets: a file that is written while the review is built is never shown as one
 * thing and committed as another; the review is built again, and a file that still changes
 * after WS_ROW_READ_TRIES builds is said and not committed.
 */
static int ws_review_idents_differ(int final)
{
 char full[WPE_PATH_SIZE];
 WsIdent now;
 size_t size;
 int i, differ = 0;

 for (i = 0; i < ws_ids_n; i++) {
  if (ws_ids[i].id.what == WS_ID_OTHER || ws_path_on_disk(ws_ids[i].path, full, sizeof full) != 0) continue;
  ws_ident_take(full, &now, &size);
  if (ws_ident_same(&now, &ws_ids[i].id)) continue;
  differ = 1;
  if (!final) continue;
  memset(&ws_ids[i].id, 0, sizeof ws_ids[i].id);
  ws_ids[i].id.what = WS_ID_CHANGING;
 }
 return differ;
}

/* The most a file reloaded into a window may hold, in bytes. */
#define WS_RELOAD_MAX 4000000
/* What the user reads when a file is too large to show again after a change made outside the window. */
#define WS_RELOAD_CUT_FMT  "%s changed on disk and could not be shown again.  Its window keeps the text it had."
#define WS_RELOAD_GONE_FMT "%s was removed from disk.  Its window keeps the text, and Save writes it again."

/**
 * ws_read_for_window - A file's whole text, for a window that will hold it as its own.
 * @path: the file; @len: receives the count; @o: receives the read's look at the file.
 *
 * What the user gets: a Save after a hook, a put-back or a reload writes every line the file had.  A text
 * the read had to cut, and one with a zero byte, where a window's text ends, are refused here: a window that
 * held a part of the file would write that part over the whole.
 * Return: the malloc'd text, NULL when the window cannot hold the file.
 */
static char *ws_read_for_window(const char *path, size_t *len, WpeReadOutcome *o)
{
 char real[WPE_PATH_SIZE];
 char *text;

 if (wpe_path_resolve_for_read(path, real, sizeof real) != 0) return NULL;
 text = wpe_path_read_judged(real, WS_RELOAD_MAX, WPE_READ_CUT, len, o);
 if (text != NULL && (o->cut || memchr(text, '\0', *len) != NULL)) {
  free(text);
  text = NULL;
 }
 return text;
}

/**
 * ws_window_take_text - Put `text` in the window's buffer.
 * @w: an open file window; @text: the complete new content; @on_disk: 1 when
 * @text is the bytes the file holds on the disk now, 0 when it is text the
 * window holds only.
 *
 * Takes no undo step of its own: the lines that differ are one change for
 * Ctrl-U, inside the step the caller opened when it opened one, so a write
 * and the hook's reformatting that follows are one Ctrl-U.  The cursor is
 * kept on a line that still exists.  Text only the window holds marks it
 * modified, so the user is asked before losing it; the bytes the file holds
 * on the disk leave the window saved, so an apply, a put-back or a revert
 * that the editor itself wrote does not make the editor write a recovery
 * file of a window that is the file, nor refuse the next `c` as unsaved,
 * and its next save writes the file's byte order mark only when the disk's
 * bytes have one.  The undo step is kept either way.  The caller shows the
 * window.
 * Return: 1 when the window holds the text, 0 when the buffer refused it: the
 * window keeps the text it had and stays as saved or unsaved as it was.
 */
static int ws_window_take_text(FENSTER *w, const char *text, int on_disk)
{
 BUFFER *b = e_window_text(w);
 WpeEolFileBytes kind = E_EOL_FILE_TAKEN;
 int took;

 if (on_disk)
  kind = E_EOL_FILE_SAVED;
 took = e_eol_replace_with_file(b, text, E_BUFFER_STEP_NEW, E_EOL_ROWS, kind);
 if (took == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the new text");
 if (took < E_BUFFER_OK)
  return 0;
 e_buffer_cursor_set(b, b->b.y, b->b.x);
 if (on_disk) w->save = 0;
 else         w->save++;
 return 1;
}

/**
 * ws_window_file_unread - A reload could not show the file: say why, and the window's idea of it is stale.
 * @w: the open window; @path: its file.
 *
 * The window keeps the text it had, which is no longer the file's.  Its idea of the file is marked out of
 * date, so the next Save asks as it does for any change made outside, whether the file was renamed over,
 * written into, or is too large to show; a file that is gone is said to be gone.  He did not ask for it, so
 * it is news of the run (wpe_ai_run_news).
 */
static void ws_window_file_unread(FENSTER *w, const char *path)
{
 struct stat st;
 char line[WPE_PATH_SIZE + sizeof WS_RELOAD_GONE_FMT];
 const char *name = e_window_file_name(w);

 wpe_write_identity_stale(&w->file_id);
 if (lstat(path, &st) != 0 && errno == ENOENT)
  WPE_FMT_SHOWN(line, WS_RELOAD_GONE_FMT, name);
 else
  WPE_FMT_SHOWN(line, WS_RELOAD_CUT_FMT, name);
 if (wpe_ai_run_news(line))
  wpe_ai_pane_note(w, line);             /* the box comes when the task stands still: the pane has it now */
}

/**
 * ws_window_reload_undoable - Reload a window from its file as ONE undo step.
 * @w: the open window; @path: the file to read.
 *
 * Only the lines that differ change, so a single Ctrl-U brings back the text
 * the user had after a tool rewrote the file or a changeset revert restored
 * it, and the lines the file kept have their breakpoints and block.  The new
 * text is shown at once, or when the box in the way closes.
 * @on_disk: 1 when the file was written by the editor itself and the window now shows exactly its
 * bytes (see ws_window_take_text).
 * Return: 1 when the file was read and shown, 0 when it could not be read
 * (the buffer is then left untouched and no undo step is taken).
 */
static int ws_window_reload_undoable(FENSTER *w, const char *path, int on_disk)
{
 WpeReadOutcome o;
 size_t len = 0;
 char *text = ws_read_for_window(path, &len, &o);

 if (!text) {
  ws_window_file_unread(w, path);
  return 0;
 }
 if (!ws_window_take_text(w, text, on_disk)) {
  free(text);
  wpe_write_identity_stale(&w->file_id);   /* the window does not hold the file: the next Save asks */
  return 0;
 }
 /* The window now holds what this read gave: a formatter that renamed a new file over the name put another
    inode there.  What the window knows of the file is the read's own, never a second look at the name,
    because another program may have replaced the file since. */
 wpe_write_window_took_bytes(w, &o.seen, text, len);
 e_window_show_replaced_text(w);
 free(text);
 return 1;
}

/**
 * ws_reload_window - Show an open window the bytes the editor itself just wrote to its file.
 * @f: any window of the editor; @path: the file.
 *
 * Used by the apply of a hook's change, its put-back and the revert: the window then holds the disk's
 * bytes, one undo step takes the text back, and the window counts as saved.
 */
static void ws_reload_window(FENSTER *f, const char *path)
{
 FENSTER *w = ws_find_window(f, path);
 if (!w) return;
 ws_window_reload_undoable(w, path, 1);
}

/**
 * ws_absolute_unfolded - Make a path absolute without folding its dots.
 * @path: as the model wrote it; @buf/@sz: room for the result.
 *
 * ws_absolute_path folds ".." before any link is looked at, which is wrong
 * for the workspace check: "vendor/../x" is not "x" when "vendor" is a link
 * to another directory.  The check hands the text to the resolver as it is.
 *
 * Return: `buf`, or NULL when there is no working directory or it does not fit.
 */
static int ws_work_dir(char *buf, size_t sz);       /* the folder a relative path means; defined with the conversations */

static const char *ws_absolute_unfolded(const char *path, char *buf, size_t sz)
{
 char cwd[WPE_PATH_RESOLVED_MAX];
 if (!path) return NULL;
 if (path[0] == '/') {
  if (wpe_fmt_whole(buf, sz, "%s", path) != WPE_FMT_OK) return NULL;
  return buf;
 }
 if (ws_work_dir(cwd, sizeof cwd) != 0) return NULL;
 if (wpe_fmt_whole(buf, sz, "%s/%s", cwd, path) != WPE_FMT_OK) return NULL;
 return buf;
}

/* ---- the read grants: directories beyond the workspace the assistant may read ---
 * Three sources, one list for the judge: the include directories from the
 * user's own options (an IncludePath he set before a folder's xwperc was
 * applied; a folder's own IncludePath only feeds the build and is never a read
 * grant, so opening a stranger's folder cannot widen what the assistant reads),
 * the roots the user keeps in xwperc (AIReadRoots: he writes them there, or
 * answers "always" in a read box), and the folders the user answered "Yes for this folder"
 * for in this session.  Only the last kind is kept here; it ends with the
 * session. */
#define WS_GRANT_MAX WPE_AI_GRANTS_MAX

/* How many folders' conversations the editor keeps in memory at once.  A conversation a run or the chat holds is never let go. */
#define WS_CONV_MAX 6

/* One folder's (or project's) conversation, and everything that lasts as long as it does. */
struct WpeConv {
 char   place[WPE_PATH_SIZE]; /* the project file or folder this conversation is kept for, "" for a free slot */
 char   leaf[WS_LEAF_MAX];   /* the name of its file in the state folder */
 char   engine[WS_ENGINE_MAX]; /* the hosted engine whose talk this is, "" for the built-in conversation */
 char  *program;             /* a hosted talk: the real path of the program it was with, or NULL */
 char **tid;                 /* each turn's name: made at its birth, so two editors' records join by name */
 WpeRec rec;                 /* the record's own rules: the newest clear, what was read, the session words and the refused
                                ones, each with the name of its moment (we_ai_record.c); its turns are the arrays below */
 char   last_seen[WPE_REC_NAME_MAX]; /* the name of the newest turn this editor saw in the file, "" for none */
 unsigned name_count;        /* makes a name unique among the names this editor makes */
 int    save_pending;        /* a save found the record held by another editor (or could not write): it is tried again on the loop's timer, with the next save and at the end */
 int    fail_told;           /* the editor said once that what waited could not be written when the record let go */
 int    declined;            /* a hosted talk: the engine could not go on with its kept session, so it is not offered again by
                                itself in this editor (not kept in the file: another editor offers it as usual) */
 int    file_seen;           /* this editor read or wrote the file: a file gone later was taken away by another editor */
 int    held;                /* holders that began in it: a chat pane, a run, a plan; one that is held is never let go */
 unsigned long used;         /* when it was last opened: the oldest one at rest is the one let go */
 int    in_use;              /* the slot holds a conversation */
 int    came_back;           /* it was let go for room before and read again from its file: said once */
 char  *cli;                 /* claudecli session id (an id: see we_ai_session.h) */
 wpe_ai_turn_role *role;     /* who spoke each turn: only the two the editor writes */
 char **content;
 int    n;
 int    unkept_told;         /* the pane said there is no folder to keep the
                                conversation in; said once per conversation    */
 int    project_announced;   /* the pane has said which project instructions
                                this session folds in; cleared with the session */
 int    tool_turn_opened;    /* a chat turn of this session answered with a tool
                                line: the chat now acts on the repository       */
 int    dropped;             /* messages dropped from the front of the store
                                since the session was cleared or loaded         */
 char  *read;                /* what the chat had read ("file notes.txt"), kept with it, or NULL */
 char  *grants[WS_GRANT_MAX]; /* the folders the user opened for reading in this conversation ("Yes for this folder") */
 int    ngrants;
 long   spill_count;         /* the long results kept for the model to read back, numbered from 1 for this conversation */
 int    spill_id;            /* names the folder they are kept in, one for each conversation that had any */
 WpeAiTaint *taint;          /* what it read, the a and the y's of the user: the state that is its own */
};

static WpeConv ws_convs[WS_CONV_MAX];
static unsigned long ws_conv_clock;
/* The conversation the tools that run now speak for: its grants and its long results.  The holder that runs a step
   of its own sets it (wpe_conv_use) before the step; there is no other owner of "the current one". */
static WpeConv *ws_use_conv;

/**
 * wpe_conv_use - The tools that run from here speak for this conversation.
 * @c: the conversation (NULL for none: nothing is granted, nothing is kept).
 * Return: the one that was in use, to put back.
 */
WpeConv *wpe_conv_use(WpeConv *c)
{
 WpeConv *was = ws_use_conv;
 ws_use_conv = c;
 wpe_path_work_dir_set(ws_work_dir);       /* relative paths mean this conversation's folder from here on */
 return was;
}

/** wpe_conv_in_use - See we_ai.h. */
WpeConv *wpe_conv_in_use(void)
{
 return ws_use_conv;
}

/**
 * wpe_conv_work_folder - The folder the conversation in use works in, when it is a folder's (not a project's).
 * Return: the folder, or NULL when none is in use or a project is open (the editor's own folder is the workspace then).
 */
const char *wpe_conv_work_folder(void)
{
 return wpe_conv_folder_of(ws_use_conv);
}

/**
 * wpe_conv_folder_of - The folder a conversation works in, when it is a folder's (not a project's).
 * @c: the conversation (NULL allowed).
 * Return: the folder, or NULL.
 */
const char *wpe_conv_folder_of(const WpeConv *c)
{
 if (!c || !c->in_use || !c->place[0] || e_project_is_open()) return NULL;
 return c->place;
}

/**
 * ws_work_dir - The folder a relative path is joined with: the conversation's folder, else the editor's own.
 * @buf/@sz: receive it.
 * Return: 0, or -1 when it is not known.
 */
static int ws_work_dir(char *buf, size_t sz)
{
 const char *own = wpe_conv_work_folder();
 if (own) return wpe_path_copy(buf, sz, own);
 return getcwd(buf, sz) ? 0 : -1;
}

/**
 * wpe_conv_folder_refusal - Why the folder of the conversation in use cannot be worked in, or NULL when it can.
 * @buf/@sz: receive the words.
 *
 * What the user gets: a folder that is gone, or that the editor may not enter, refuses the step and says which folder;
 * the step never runs in the editor's own folder instead.
 */
const char *wpe_conv_folder_refusal(char *buf, size_t sz)
{
 const char *own = wpe_conv_work_folder();
 if (!own || access(own, X_OK) == 0) return NULL;
 (void)wpe_fmt_shown(buf, sz, "TOOL ERROR: the folder of this conversation (%s) cannot be entered (%s); nothing was run",
                     own, strerror(errno));
 return buf;
}

/**
 * ws_grants_clear - Forget every folder granted in this conversation.
 * @c: the conversation.
 *
 * A new conversation starts with only the workspace, the project's include
 * directories and the roots the user wrote down.
 */
static void ws_grants_clear(WpeConv *c)
{
 int i;
 for (i = 0; i < c->ngrants; i++) {
  free(c->grants[i]);
  c->grants[i] = NULL;
 }
 c->ngrants = 0;
}

/**
 * wpe_ai_scope_can_grant - May this folder be opened for reading for the session?
 * @dir: the folder a read box would offer, absolute.
 *
 * The root of the disk holds every file, so opening it would switch the scope
 * off for reads rather than widen it; the classifier gives such a grant no
 * weight from any source, and the read box does not offer it.  A folder that
 * cannot be followed is not offered either, nor one that the sandbox hides as
 * a place of credentials or that holds one: there each read is asked about.
 * Return: 1 when the folder can be granted.
 */
int wpe_ai_scope_can_grant(const char *dir)
{
 char real[WPE_PATH_RESOLVED_MAX], home[WPE_PATH_RESOLVED_MAX], named[WPE_PATH_SIZE];

 if (!dir || !dir[0]) return 0;
 if (wpe_path_resolve(dir, real, sizeof real) != WPE_PATH_RESOLVED) return 0;
 if (wpe_user_home(named, sizeof named) == 0 && wpe_path_resolve(named, home, sizeof home) == WPE_PATH_RESOLVED &&
     wpe_path_lies_in(real, home))
  return 0;                                                /* his home, or a folder above it */
 if (wpe_contain_holds_credentials(real)) return 0;        /* his home, ~/.config, ~/.ssh: this read only, or no */
 return strcmp(real, "/") != 0;
}

/**
 * wpe_ai_scope_grant - Let the assistant read a folder for the rest of the session.
 * @dir: the folder, absolute, as the user was shown it.
 *
 * The folder is followed first and the place it leads to is what is kept, so a
 * grant given through a link covers that place and nothing the link was made
 * for later.  Granting a folder twice keeps one.
 * Return: 0 when granted, -1 when the folder cannot be followed or the list is full.
 */
int wpe_ai_scope_grant(const char *dir)
{
 char real[WPE_PATH_RESOLVED_MAX];
 int i;
 WpeConv *c = ws_use_conv;
 if (!c) return -1;
 if (!wpe_ai_scope_can_grant(dir)) return -1;
 if (wpe_path_resolve(dir, real, sizeof real) != WPE_PATH_RESOLVED) return -1;
 for (i = 0; i < c->ngrants; i++)
  if (!strcmp(c->grants[i], real)) return 0;
 if (c->ngrants >= WS_GRANT_MAX) return -1;
 c->grants[c->ngrants] = ws_strdup(real);
 if (!c->grants[c->ngrants]) return -1;
 c->ngrants++;
 return 0;
}

int wpe_ai_scope_grant_count(void) { return ws_use_conv ? ws_use_conv->ngrants : 0; }

const char *wpe_ai_scope_grant_at(int i)
{
 if (!ws_use_conv || i < 0 || i >= ws_use_conv->ngrants) return NULL;
 return ws_use_conv->grants[i];
}

/**
 * wpe_ai_scope_grant_withdraw - Take one granted folder back.
 * @i: its position in the list the status shows.
 *
 * Reads there ask again from the next tool call on.
 */
void wpe_ai_scope_grant_withdraw(int i)
{
 WpeConv *c = ws_use_conv;
 if (!c || i < 0 || i >= c->ngrants) return;
 free(c->grants[i]);
 memmove(c->grants + i, c->grants + i + 1, (size_t)(c->ngrants - i - 1) * sizeof *c->grants);
 c->ngrants--;
 c->grants[c->ngrants] = NULL;
}

/**
 * wpe_ai_scope_can_keep - May this folder be opened for reading in every session?
 * @dir: the folder a read box would offer, absolute.
 *
 * What the user gets: "always" is offered for a folder, never for his whole home (it holds his keys and his
 * mail) or for a name with a colon, which the key's list cannot hold.
 * Return: 1 when it can be kept.
 */
int wpe_ai_scope_can_keep(const char *dir)
{
 char real[WPE_PATH_RESOLVED_MAX];

 if (!wpe_ai_scope_can_grant(dir)) return 0;
 return wpe_path_resolve(dir, real, sizeof real) == WPE_PATH_RESOLVED && !strpbrk(real, ":\n\r");
}

/**
 * ws_kept_nth - Where the @i-th folder of AIReadRoots starts.
 * @len: receives its length.  Return: its first byte, NULL when there is none.
 */
static const char *ws_kept_nth(int i, size_t *len)
{
 const char *p = e_ai_read_roots;

 while (p && *p) {
  size_t n = strcspn(p, ":");

  if (n > 0 && i-- == 0) {
   *len = n;
   return p;
  }
  p += n + (p[n] == ':');
 }
 return NULL;
}

int wpe_ai_scope_kept_count(void)
{
 size_t len;
 int n = 0;

 while (ws_kept_nth(n, &len))
  n++;
 return n;
}

char *wpe_ai_scope_kept_at(int i)
{
 size_t len;
 const char *p = ws_kept_nth(i, &len);

 return p ? wpe_fmt_dup_bytes(p, len) : NULL;
}

/**
 * wpe_ai_scope_keep - Add a folder to the ones the assistant may read in every session.
 * @dir: the folder, absolute, as the user was shown it.
 *
 * The place the folder leads to is what is kept, as for a session's grant.  The caller saves the options.
 * Return: 0 when it is in the list, -1 when it cannot be.
 */
int wpe_ai_scope_keep(const char *dir)
{
 char real[WPE_PATH_RESOLVED_MAX], *grown;
 size_t len;
 const char *p;
 int i;

 if (!wpe_ai_scope_can_keep(dir) || wpe_path_resolve(dir, real, sizeof real) != WPE_PATH_RESOLVED) return -1;
 for (i = 0; (p = ws_kept_nth(i, &len)) != NULL; i++)
  if (strlen(real) == len && !strncmp(p, real, len)) return 0;
 if (e_ai_read_roots && *e_ai_read_roots)
  grown = wpe_fmt_dup("%s:%s", e_ai_read_roots, real);
 else
  grown = wpe_fmt_dup("%s", real);
 if (!grown) return -1;
 free(e_ai_read_roots);
 e_ai_read_roots = grown;
 return 0;
}

/**
 * wpe_ai_scope_kept_remove - Take one folder out of the ones kept for every session.
 * @i: its position.  Return: 0 when it is gone, -1 when there is none or memory is out.
 */
int wpe_ai_scope_kept_remove(int i)
{
 size_t len, head;
 const char *p = ws_kept_nth(i, &len), *rest;
 char *left;

 if (!p) return -1;
 head = (size_t)(p - e_ai_read_roots);
 rest = p + len + (p[len] == ':');
 while (!*rest && head > 0 && e_ai_read_roots[head - 1] == ':')
  head--;                                          /* the last one takes the colon before it along */
 left = wpe_fmt_dup("%.*s%s", (int)head, e_ai_read_roots, rest);
 if (!left) return -1;
 free(e_ai_read_roots);
 e_ai_read_roots = left;
 return 0;
}

/**
 * ws_push_path_list - Add the directories of a colon-separated list to a grant list.
 * @l/@n/@cap: the list being built; @text: the list as the user wrote it, or NULL.
 *
 * An entry that is not absolute is read from the working directory, as the
 * editor reads the same include path when it looks for a header.
 */
static void ws_push_path_list(char ***l, int *n, int *cap, const char *text)
{
 char *copy, *p, *next;
 char abs[WPE_PATH_RESOLVED_MAX];
 if (!text || !*text) return;
 copy = ws_strdup(text);
 if (!copy) return;
 for (p = copy; p; p = next) {
  next = strchr(p, ':');
  if (next) *next++ = '\0';
  if (!*p) continue;
  if (ws_absolute_unfolded(p, abs, sizeof abs))
   ws_list_push(l, n, cap, ws_strdup(abs));
 }
 free(copy);
}

/**
 * ws_collect_read_grants - Every folder outside the workspace the assistant may read.
 * @l/@n: receive a malloc'd list of malloc'd absolute paths (free with wpe_ai_free_list).
 *
 * The include path is the user's own: a project folder's xwperc that names an
 * IncludePath serves the build's header tracking only, so a project that
 * arrives with a folder such as ~/.ssh in it does not make that folder
 * readable by the assistant without a question.
 */
static void ws_collect_read_grants(char ***l, int *n)
{
 int cap = 0, i;
 *l = NULL; *n = 0;
 ws_push_path_list(l, n, &cap, e_opt_own_value(E_OPT_INCLUDE_PATH_KEY));
 ws_push_path_list(l, n, &cap, e_ai_read_roots);
 for (i = 0; ws_use_conv && i < ws_use_conv->ngrants; i++)
  ws_list_push(l, n, &cap, ws_strdup(ws_use_conv->grants[i]));
}

/**
 * wpe_ai_scope_read_dirs - The folders the hosted engine is told it may read.
 * @out: receives a malloc'd array of malloc'd paths.
 *
 * The same folders the judge lets through, minus any that is not a directory
 * on this machine (the engine refuses a name it cannot open), so the engine
 * does not ask about what the user has already allowed.
 * Return: the number of folders.
 */
int wpe_ai_scope_read_dirs(char ***out)
{
 char **all, **keep = NULL;
 int nall, nkeep = 0, cap = 0, i;
 struct stat st;
 ws_collect_read_grants(&all, &nall);
 for (i = 0; i < nall; i++) {
  if (!wpe_ai_scope_can_grant(all[i])) continue;      /* "/" would let the engine read everything unasked */
  if (stat(all[i], &st) != 0 || !S_ISDIR(st.st_mode)) continue;
  if (ws_list_has(keep, nkeep, all[i])) continue;
  ws_list_push(&keep, &nkeep, &cap, ws_strdup(all[i]));
 }
 wpe_ai_free_list(all, nall);
 *out = keep;
 return nkeep;
}

static int ws_marks_run(int op, const char *gitdir, const char *paths, size_t len, char **out, size_t *outlen);

/* ---- the families the user waits for: their words ---------------------------------------------------
   Each family of the review is one level of the assistant's one wait (we_ai_wait.c): one box with the
   seconds, one Esc, one time limit.  The words are what the box says, the key row, the prefix of its trace
   lines and the name its test hold answers to. */
#define WS_WAIT_KEYS " Esc stops it "
static const WpeAiWaitWords ws_words_checkpoint = {
 "the checkpoint", " Checkpoint ", "taking the checkpoint", WS_WAIT_KEYS, "checkpoint", "checkpoint-wait"
};
/* The door's own question to git (is the file as the checkpoint holds it?) names the file in the box, so its
   words are written into this buffer before the level opens.  One level at a time uses it. */
#define WS_DOOR_WORDS_MAX 300
static char ws_door_words_text[WS_DOOR_WORDS_MAX];
static const WpeAiWaitWords ws_words_door = {
 "the file", " Checking ", ws_door_words_text, WS_WAIT_KEYS, "door check", "door-check-wait"
};
static const WpeAiWaitWords ws_words_round = {
 "the changes", " Reading the changes ", "reading the changes", WS_WAIT_KEYS, "changeset round", "round-wait"
};
/* While the editor ends: the box says what is lost before he presses the key that loses it. */
#define WS_LEAVING_KEYS " Esc leaves without it "
static const WpeAiWaitWords ws_words_leaving = {
 "the changes", " Leaving ", "keeping your review", WS_LEAVING_KEYS, "changeset leaving", "leaving-wait"
};
static const WpeAiWaitWords ws_words_revert = {
 "the revert", " Reverting ", "reverting", WS_WAIT_KEYS, "changeset revert", "revert-wait"
};
static const WpeAiWaitWords ws_words_stage = {
 "the commit's files", " Committing ", "preparing the commit", WS_WAIT_KEYS, "changeset stage", "stage-wait"
};
static const WpeAiWaitWords ws_words_apply = {
 "your hooks' changes", " Committing ", "applying your hooks' changes", WS_WAIT_KEYS, "changeset apply", "apply-wait"
};
static const WpeAiWaitWords ws_words_git_version = {
 "git's version", " Checking ", "checking which git commits", WS_WAIT_KEYS, "changeset git version", "git-version-wait"
};
static const WpeAiWaitWords ws_words_finish = {
 "the commit", " Committing ", "finishing the commit", WS_WAIT_KEYS, "changeset finish", "finish-wait"
};
/* The commit as one thing he started with c: the check of git's settings, the identity, the stage, the hooks and
   the apply are its steps, and one Esc stops them all.  This level speaks to no box (the step's own box does). */
static const WpeAiWaitWords ws_words_commit = {
 "the commit", " Committing ", "committing", WS_WAIT_KEYS, "changeset commit family", "commit-family-wait"
};
static const WpeAiWaitWords ws_words_write_facts = {
 "git's settings", " Checking ", "checking what git reads and runs", WS_WAIT_KEYS, "write facts", "write-facts-wait"
};
static const WpeAiWaitWords ws_words_replay_apply = {
 "an earlier commit", " Finishing ", "finishing a commit an earlier session left", WS_WAIT_KEYS, "apply replay", "apply-replay-wait"
};

/* ---- the look after a command, as the assistant waits for it ----------------------------------------
   The containment layer says when a look begins and ends; each is one family of commands for the user:
   one Esc, one limit.  Looks nest (the clearing git is itself watched), so the levels are a small array. */
#define WS_LOOK_NEST_MAX 8

static const WpeAiWaitWords ws_look_words[] = {
 { "the check before the command", " Checking ", "checking the index before the command",
   WS_WAIT_KEYS, "look before", "look-before" },                       /* WPE_CONTAIN_LOOK_BEFORE */
 { "the check of what the command left", " Checking ", "checking what the command left",
   WS_WAIT_KEYS, "look after", "look-after" },                         /* WPE_CONTAIN_LOOK_AFTER */
 { "the check of what an earlier session left", " Checking ", "checking what an earlier session left",
   WS_WAIT_KEYS, "look replay", "look-replay" },                       /* WPE_CONTAIN_LOOK_REPLAY */
 { "the check of what the command left", " Checking ", "checking what the command left",
   WS_WAIT_KEYS, "look leaving", "look-leaving" }                      /* WPE_CONTAIN_LOOK_LEAVING */
};

static WpeAiWaitScope ws_looks[WS_LOOK_NEST_MAX];   /* the levels of the looks open, the innermost last */
static int ws_look_depth;                           /* how many are open */
static int ws_look_overflow;                        /* looks deeper than the array: counted, with no level */

/** ws_look_map - The layer's word for how a look ended, from the owner's. */
static int ws_look_map(int outcome)
{
 if (outcome == WPE_AI_WAIT_WHOLE) return WPE_CONTAIN_LOOK_WHOLE;
 if (outcome == WPE_AI_WAIT_LATE) return WPE_CONTAIN_LOOK_LATE;
 return WPE_CONTAIN_LOOK_STOPPED;
}

/**
 * ws_look_flags - The flags of the level a look of kind @when is entered with.
 * @when: WPE_CONTAIN_LOOK_*.
 *
 * What the user gets: the check before a command, the check after it and the check of an earlier session's
 * leavings speak: after the quiet second a box says what is being checked and Esc stops the check.  The check
 * made while the editor leaves is silent, because nothing is painted then and no key is read.
 */
static int ws_look_flags(int when)
{
 if (when == WPE_CONTAIN_LOOK_LEAVING) return WPE_AI_WAIT_LOOK | WPE_AI_WAIT_SILENT;
 return WPE_AI_WAIT_LOOK;
}

/**
 * ws_look_begin - A look begins: its commands are one family the user waits for.
 * @when: WPE_CONTAIN_LOOK_*.
 *
 * A look deeper than the array is counted and gets no level: its questions are refused, the watch says it
 * could not read, and the command goes on as it always did.
 */
static void ws_look_begin(int when)
{
 if (ws_look_depth >= WS_LOOK_NEST_MAX) {
  ws_look_overflow++;
  return;
 }
 wpe_ai_wait_scope_enter(&ws_looks[ws_look_depth++], &ws_look_words[when], ws_look_flags(when));
}

/** ws_look_end - The innermost look is over.  Return: WPE_CONTAIN_LOOK_WHOLE, _STOPPED or _LATE. */
static int ws_look_end(void)
{
 if (ws_look_overflow > 0) {
  ws_look_overflow--;
  return WPE_CONTAIN_LOOK_WHOLE;
 }
 if (ws_look_depth == 0) return WPE_CONTAIN_LOOK_WHOLE;
 return ws_look_map(wpe_ai_wait_scope_leave(&ws_looks[--ws_look_depth]));
}

/** ws_look_state - How the innermost look stands, WPE_CONTAIN_LOOK_NONE when none is open (a look past the array counts as whole). */
static int ws_look_state(void)
{
 if (ws_look_overflow > 0) return WPE_CONTAIN_LOOK_WHOLE;
 if (ws_look_depth == 0) return WPE_CONTAIN_LOOK_NONE;
 return ws_look_map(wpe_ai_wait_look_outcome());
}

/** ws_look_own - Is the start being made now a question of the innermost look?  Never for a look past the array. */
static int ws_look_own(void)
{
 if (ws_look_overflow > 0) return 0;
 return wpe_ai_wait_in_look();
}

/* The box's body is 40 columns: the words and the seconds " (12 s)" must fit, so the words keep to 33. */
#define WS_LEASE_WORDS "waiting for the stopped command"

static const WpeAiWaitWords ws_words_lease = {
 "the stopped command", " Waiting ", WS_LEASE_WORDS, WS_WAIT_KEYS,
 "lease wait", "lease-wait"
};

/**
 * ws_lease_wait - Wait for a command the editor let go to leave the workspace, as every other wait of the assistant.
 * @bind: gives the flag the layer sets when the wait is over.
 * Return: WPE_CONTAIN_WAIT_OVER, or WPE_CONTAIN_WAIT_STOPPED when Esc or the editor's end cut it short.
 *
 * What the user gets: a start that has to wait for the command they just stopped says so in the waiting
 * box once a second has passed, Esc stops it, a window is drawn and resized meanwhile, and the other keys
 * typed stay queued for their reader.
 */
static int ws_lease_wait(void (*bind)(int *done))
{
 WpeAiWaitScope scope;
 WpeAiWaitRun run;
 int how;

 wpe_ai_wait_run_init(&run);
 bind(&run.done);
 wpe_ai_wait_scope_enter(&scope, &ws_words_lease, 0);
 how = wpe_ai_wait_run(&run);
 wpe_ai_wait_scope_leave(&scope);
 if (how == WPE_AI_WAIT_STOPPED || how == WPE_AI_WAIT_ENDING)
  return WPE_CONTAIN_WAIT_STOPPED;
 return WPE_CONTAIN_WAIT_OVER;
}

static const WpeContainLookWaiter ws_look_waiter = {
 .wait_for   = ws_lease_wait,
 .look_begin = ws_look_begin,
 .look_end   = ws_look_end,
 .look_state = ws_look_state,
 .look_own   = ws_look_own
};

/* The kind of journal record the apply of the hooks' changes writes (we_journal.h). */
#define WS_APPLY_KIND "apply"

/**
 * wpe_ai_contain_places_register - Give the containment owner the places it
 * cannot find by itself.
 *
 * What the user gets: a command in a sandbox sees the folders granted for
 * reading and never the editor's own state folder (the saved conversations),
 * even when a workspace or a grant holds it.  The owner of the sandbox links
 * without this file, so the places are handed to it here.
 */
void wpe_ai_contain_places_register(void)
{
 WpeOwnDir own;
 WpeWriteOutcome o;
 /* Every kind of record is registered before the state folder is set: no replay can run before it is,
    so a record of the apply is never met by an editor that does not know the kind. */
 (void)wpe_journal_kind(WS_APPLY_KIND, wpe_ai_apply_replay);
 wpe_contain_grants_set(wpe_ai_scope_read_dirs);
 wpe_gitwatch_index_runner_set(ws_marks_run);    /* the watch asks the editor's git about an index it cannot read */
 wpe_gitwatch_last_sign_set(ws_cut_last_sign);   /* ... and the open run's file when an editor that ended was last at work */
 wpe_contain_look_waiter_set(&ws_look_waiter);   /* ... and the layer says when a look begins and ends */
 /* made when missing: what a command leaves in git's places is held aside in it */
 if (wpe_own_dir(WPE_OWN_STATE, NULL, WPE_OWN_MAKE, &own, &o) == 0)
  wpe_contain_state_set(own.path);
 else
  wpe_contain_state_set(NULL);
}

/**
 * wpe_ai_scope_folder_of - The folder a "Yes for this folder" answer would grant.
 * @path: what the model read, as it named it; @dir/@sz: receive the folder,
 * empty when the path cannot be followed.
 *
 * The place the path really leads to is the one that counts.  A directory
 * that is read (a listing, a search) is granted whole; a file is granted
 * through the folder that holds it, so the next file beside it is not asked
 * about again.
 */
void wpe_ai_scope_folder_of(const char *path, char *dir, size_t sz)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 struct stat st;
 char *slash;
 if (sz) dir[0] = '\0';
 if (!path || !ws_absolute_unfolded(path, abs, sizeof abs)) return;
 if (wpe_path_resolve(abs, dir, sz) != WPE_PATH_RESOLVED) { dir[0] = '\0'; return; }
 if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) return;
 slash = strrchr(dir, '/');
 if (!slash) return;
 if (slash == dir) dir[1] = '\0';
 else *slash = '\0';
}

/**
 * wpe_ai_scope_count_skipped_links - How many links below a folder lead out of it?
 * @path: the folder a search starts in, as the model named it, relative to
 * the working directory or absolute; @depth: WPE_SCAN_ONE_LEVEL or
 * WPE_SCAN_ALL_LEVELS; @truncated: set to 1 when the look stopped at its entry
 * bound; may be NULL.
 *
 * A search never follows such a link; the count is what the result tells the
 * model so a short answer is not taken for the whole tree.
 * Return: the number of links, 0 when @path is not a folder.
 */
int wpe_ai_scope_count_skipped_links(const char *path, int depth, int *truncated)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 if (truncated) *truncated = 0;
 if (!path || !ws_absolute_unfolded(path, abs, sizeof abs)) return 0;
 return wpe_path_count_outward_links(abs, depth, truncated);
}

/**
 * wpe_ai_workspace_dir - The workspace's folder, absolute.
 * @f: any window of the editor.
 *
 * The same root the judge compares against.  The hosted engine is started
 * there, so its own idea of the project's folder (what it reads without
 * asking, what a path it names relative means) is the editor's, and not the
 * folder the editor happened to be started in.
 * Return: the malloc'd folder, or NULL when it cannot be formed.
 */
char *wpe_ai_workspace_dir(FENSTER *f)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 char *root = ws_root(f), *out = NULL;
 if (root && ws_absolute_unfolded(root, abs, sizeof abs)) out = ws_strdup(abs);
 free(root);
 return out;
}

/**
 * ws_in_user_config - Does a resolved path lie in the user's own config folder?
 * @rpath: the place a write would really land.
 *
 * The user's own xwperc is the one file trusted with the hook, the engine
 * command, the endpoints and the dial, and the same folder holds the API key
 * files.  When the workspace is the home folder (a note edited in ~), that
 * folder is inside it, so without this check an assistant under auto could
 * plant a hook there that then runs in every project.  Both the folder the
 * editor reads its configuration from (we_places.c) and the legacy ~/.xwpe
 * are covered, as the editor reads either.
 * Return: 1 when @rpath lies in one of them.
 */
static int ws_in_user_config(const char *rpath)
{
 char dir[WPE_PATH_RESOLVED_MAX];
 if (wpe_config_dir(dir, sizeof dir) == 0 && wpe_path_lies_in(dir, rpath)) return 1;
 return wpe_legacy_dir(dir, sizeof dir) == 0 && wpe_path_lies_in(dir, rpath);
}

/**
 * ws_protect_user_config - Mark a write inside the workspace that lands in the user's own config.
 * @where: the scope's answer; @access: the access judged; @rpath: where the
 * write really lands, or an empty string when it could not be told.
 * Return: WPE_SCOPE_PROTECTED for such a write, else @where unchanged.
 */
static int ws_protect_user_config(int where, int access, const char *rpath)
{
 if (access != WPE_SCOPE_WRITE || where != WPE_SCOPE_INSIDE || !rpath[0]) return where;
 if (ws_in_user_config(rpath)) return WPE_SCOPE_PROTECTED;
 return where;
}

/**
 * ws_protect_start_folder - Mark a write inside the workspace that lands on a
 * protected file of the folder the editor was started in.
 * @where: the scope's answer; @access: the access judged; @rpath: where the
 * write really lands, or an empty string when it could not be told.
 *
 * The editor reads ./xwperc, and the assistant ./.xwpe-ai.md and
 * ./AGENTS.md, from its working folder, which can be a folder below the
 * workspace (started in proj/src, editing proj/t.c).  Those files are
 * protected there as at the workspace's top, so an assistant under auto
 * cannot plant a compiler or new instructions for the next start.  The
 * folder is the one recorded at start (e_opt_launch_dir), not the working
 * folder of the moment, which a build changes while it runs.
 * Return: WPE_SCOPE_PROTECTED for such a write, else @where unchanged.
 */
static int ws_protect_start_folder(int where, int access, const char *rpath)
{
 const char *start = e_opt_launch_dir();
 char rcwd[WPE_PATH_RESOLVED_MAX];
 if (access != WPE_SCOPE_WRITE || where != WPE_SCOPE_INSIDE || !rpath[0]) return where;
 if (!start || !*start) return where;
 if (wpe_path_resolve(start, rcwd, sizeof rcwd) != WPE_PATH_RESOLVED) return where;
 if (wpe_path_is_protected(rcwd, rpath)) return WPE_SCOPE_PROTECTED;
 return where;
}

/**
 * ws_protect_own_places - Mark a write inside the workspace that lands in a folder of the editor's own.
 * @where: the scope's answer; @access: the access judged; @rpath: where the
 * write really lands, or an empty string when it could not be told.
 *
 * The state folder holds the store of the user's yes answers to the programs
 * a project names, and the sessions; the review does not list a change in
 * these folders.  When the workspace holds them (a HOME inside it), a write
 * there that nobody asked about would be neither asked nor shown, so under
 * auto the assistant could approve a program for itself.  It asks instead.
 * The places are named with the checkpoint, so this holds in a run that took one.
 * Return: WPE_SCOPE_OWN_PLACE for such a write, else @where unchanged.
 */
static int ws_protect_own_places(int where, int access, const char *rpath)
{
 if (access != WPE_SCOPE_WRITE || where != WPE_SCOPE_INSIDE || !rpath[0]) return where;
 if (wpe_own_place_holds(rpath)) return WPE_SCOPE_OWN_PLACE;
 return where;
}

/**
 * ws_protect_home - Mark a write inside the workspace that lands on what the user's shell, login or desktop runs.
 * @where: the scope's answer; @access: the access judged; @root: the workspace; @rpath: where the write really
 * lands, or an empty string when it could not be told.
 *
 * It matters when the workspace is his home or ~/.config: an edit of ~/.bashrc is put to him at every dial, as an
 * edit of a git hook is.  Which places those are is we_homehold.c's answer, the one a command's sandbox is built by.
 * Return: WPE_SCOPE_PROTECTED for such a write, else @where unchanged.
 */
static int ws_protect_home(int where, int access, const char *root, const char *rpath)
{
 if (access != WPE_SCOPE_WRITE || where != WPE_SCOPE_INSIDE || !rpath[0]) return where;
 if (wpe_home_hold_names(root, rpath)) return WPE_SCOPE_PROTECTED;
 return where;
}

static int ws_ask_git_about_write(const char *rroot, const char *rpath);
static void ws_homes_ask_again(const char *root);
static int ws_protect_git_places(int where, int access, const char *root, const char *rpath);
static void ws_facts_say_given_up(FENSTER *f);
static void ws_projects_say_partial(FENSTER *f);
static void ws_projects_forget(void);

/* Which repositories the identity a git is handed must hold for. */
#define WS_IDENTITY_THIS_ONE   0
#define WS_IDENTITY_NESTED_TOO 1
static void ws_identity_hand(const char *root, int nested);

/**
 * wpe_ai_scope_unplaced_too_long - Is this path unplaceable only because its name is too long?
 * @path: the file, as the model named it.
 *
 * What the user gets: the judge answers "outside" for a path it cannot make
 * absolute, and keeps refusing to let it pass.  For the words a write box
 * shows, this tells a name that is only too long (nothing will be written,
 * the write owner refuses the same names) from a real place beyond the
 * workspace.  It does not say where such a name lands: a reader that resolves
 * it relative to the working folder may reach beyond the workspace, so only a
 * box whose act the write owner makes may use it.  It decides nothing: no
 * caller may use it to allow anything.
 * Return: 1 when the name, made absolute, does not fit in a path (or the
 * working directory itself does not), else 0.
 */
int wpe_ai_scope_unplaced_too_long(const char *path)
{
 char cwd[WPE_PATH_RESOLVED_MAX], abs[WPE_PATH_RESOLVED_MAX];
 if (!path) return 0;
 if (ws_absolute_unfolded(path, abs, sizeof abs)) return 0;
 if (path[0] == '/') return 1;
 if (ws_work_dir(cwd, sizeof cwd) == 0) return 1;
 return errno == ERANGE;
}

/**
 * wpe_ai_scope_judge - Where does a path land for a read or a write: inside, granted or outside?
 * @f: any window of the editor; @path: the file, as the model named it;
 * @access: WPE_SCOPE_READ or WPE_SCOPE_WRITE; @real/@sz: receive the place the
 * file really lands when that is not the place the text names (a link on the
 * way), else an empty string; may be NULL.
 *
 * The one owner of the assistant's reach, for the editor's own tools and for
 * the hosted engine's alike.  The workspace is the project's directory when a
 * project is open, else the directory of the file the request came from: the
 * same root the scope list and the checkpoint use.  Links are followed on
 * both sides (we_ai_path.c), so a vendored directory or a link the model made
 * with a command, pointing out of the tree, no longer passes unseen.  A read
 * is also let through below the include directories of the user's own options
 * (not a folder's IncludePath), the roots the
 * user wrote into xwperc and the folders granted in this session; a write is
 * never widened by any of them.
 *
 * Return: WPE_SCOPE_INSIDE, WPE_SCOPE_GRANTED or WPE_SCOPE_OUTSIDE, and
 * WPE_SCOPE_PROTECTED for a write inside the workspace to a file that
 * changes how git, the editor or the engine runs code, the user's own config
 * folder (ws_protect_user_config) and the protected files of the folder the
 * editor was started in (ws_protect_start_folder) and what the shell or the
 * desktop runs of a home (ws_protect_home) included, and
 * WPE_SCOPE_OWN_PLACE for a write into the editor's own state and run folders
 * (ws_protect_own_places, in a run that took a checkpoint).  A path
 * that cannot be made absolute (too long, no working directory) is outside:
 * the tool would still be attempted, so the safe answer is to ask.  The words
 * a box uses for it come from wpe_ai_scope_unplaced_too_long.  With no
 * root (none, or one the system cannot hold) nothing is inside: the answer is
 * outside, before any protection.  With the root "/", nothing is outside and
 * the protections hold as below any other root.
 */
int wpe_ai_scope_judge(FENSTER *f, const char *path, int access, char *real, size_t sz)
{
 char rootabs[WPE_PATH_RESOLVED_MAX], pathabs[WPE_PATH_RESOLVED_MAX];
 char lexbuf[WPE_PATH_RESOLVED_MAX], resolved[WPE_PATH_RESOLVED_MAX];
 char *root = ws_root(f), **grants = NULL;
 const char *lexical, *rp, *pp;
 int where, ngrants = 0;
 if (real && sz) real[0] = '\0';
 wpe_path_git_ask_set(ws_ask_git_about_write);   /* the one answerer for a repository's hooks (path.c reads no config) */
 if (!path) { free(root); return WPE_SCOPE_INSIDE; }
 rp = root ? ws_absolute_unfolded(root, rootabs, sizeof rootabs) : NULL;
 pp = ws_absolute_unfolded(path, pathabs, sizeof pathabs);
 free(root);
 if (!rp) return WPE_SCOPE_OUTSIDE;              /* no usable root: nothing is inside, so the caller asks */
 if (!pp) return WPE_SCOPE_OUTSIDE;
 if (access == WPE_SCOPE_READ) ws_collect_read_grants(&grants, &ngrants);
 if (access == WPE_SCOPE_WRITE) ws_homes_ask_again(rp);
 where = wpe_scope_classify(rp, (const char *const *)grants, ngrants, pp, access,
                            resolved, sizeof resolved);
 wpe_ai_free_list(grants, ngrants);
 where = ws_protect_user_config(where, access, resolved);
 where = ws_protect_own_places(where, access, resolved);
 where = ws_protect_start_folder(where, access, resolved);
 where = ws_protect_home(where, access, rp, resolved);
 where = ws_protect_git_places(where, access, rp, resolved);
 ws_projects_say_partial(f);
 ws_facts_say_given_up(f);                       /* a question to git this judgement gave up: the pane says what the mark means */
 lexical = wpe_path_absolute_folded(path, lexbuf, sizeof lexbuf);
 if (real && sz && resolved[0] && lexical && strcmp(resolved, lexical) != 0)
  snprintf(real, sz, "%s", resolved);
 return where;
}

/**
 * wpe_ai_path_real - Where does this path really land, by following its links and nothing else?
 * @f: any window of the editor; @path: the file, as the model named it;
 * @real/@sz: receive the place the file really lands when that is not the place the text names (a link on the
 * way), else an empty string.
 *
 * What the user gets: the approval box of a write can say "lands at <place>" without asking git anything.
 * wpe_ai_scope_judge also asks git what the file is to git (a hook, a config file), and that question is a
 * wait the user may have stopped with Esc a moment before; asking it again for the same write would open
 * the box again.  This is only the resolution part of the judge.
 */
void wpe_ai_path_real(FENSTER *f, const char *path, char *real, size_t sz)
{
 char pathabs[WPE_PATH_RESOLVED_MAX], lexbuf[WPE_PATH_RESOLVED_MAX], resolved[WPE_PATH_RESOLVED_MAX];
 char *root = ws_root(f);
 const char *pp, *lexical;

 if (real && sz) (void)wpe_fmt_shown(real, sz, "%s", "");
 if (!root || !path) { free(root); return; }
 free(root);
 pp = ws_absolute_unfolded(path, pathabs, sizeof pathabs);
 if (!pp || wpe_path_resolve(pp, resolved, sizeof resolved) != WPE_PATH_RESOLVED) return;
 lexical = wpe_path_absolute_folded(path, lexbuf, sizeof lexbuf);
 if (real && sz && lexical && strcmp(resolved, lexical) != 0)
  (void)wpe_fmt_shown(real, sz, "%s", resolved);
}

/**
 * wpe_ai_path_landing - Where would a write to this path really go, and is that outside?
 * @f: any window of the editor; @path: the file, as the model named it;
 * @real/@sz: as for wpe_ai_scope_judge.
 *
 * A Multi-file proposal for "../outside.c" is flagged with this so the user
 * sees, before approving, that the model is writing beyond the tree.  It is
 * not refused: the model may be right.
 *
 * Return: 1 when the file lands outside, 0 when inside or when it cannot be told.
 */
int wpe_ai_path_landing(FENSTER *f, const char *path, char *real, size_t sz)
{
 return wpe_ai_scope_judge(f, path, WPE_SCOPE_WRITE, real, sz) == WPE_SCOPE_OUTSIDE;
}

/**
 * wpe_ai_path_outside_workspace - Would this path land outside the workspace?
 * @f: any window of the editor; @path: the file, as the model named it.
 *
 * The yes/no of wpe_ai_path_landing, for the callers that do not name where.
 *
 * Return: 1 when the file lands outside, 0 when inside or when it cannot be told.
 */
int wpe_ai_path_outside_workspace(FENSTER *f, const char *path)
{
 return wpe_ai_path_landing(f, path, NULL, 0);
}

/**
 * wpe_ai_reload_open_window - Show a file a tool just wrote, as one undo step.
 * @f: any window of the editor; @path: the file, as the tool named it.
 *
 * Called after the agent's write_file or apply_patch so an edit to the file
 * the user is looking at shows immediately, instead of leaving a stale buffer
 * on screen while disk has the new content.  Return: 1 when a window showed
 * the file, 0 when it is not open (nothing happens).
 */
int wpe_ai_reload_open_window(FENSTER *f, const char *path)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 FENSTER *w = ws_find_window(f, full);
 if (!w) return 0;
 return ws_window_reload_undoable(w, full, 0);
}

/**
 * wpe_ai_open_window - The window showing a file.
 * @f: any window of the editor; @path: the file, as the tool named it.
 *
 * The same lookup as wpe_ai_reload_open_window.  The post-edit hook of an
 * agent's write asks it twice: when it starts, to keep the window closed to
 * the user's keys until the hook is over, and when it ends, because the
 * window may have been closed meanwhile.  Return: the window, or NULL when
 * the file is not open.
 */
FENSTER *wpe_ai_open_window(FENSTER *f, const char *path)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 return ws_find_window(f, full);
}

/**
 * wpe_ai_open_window_snapshot - The text the file has on disk, for a window
 * that shows it.
 * @f: any window of the editor; @path: the file, as the tool named it.
 *
 * Taken right after an agent's write and before its post-edit hook runs, so
 * a hook that fails or is stopped leaves the buffer showing what the agent
 * wrote, never what a half-run formatter left on the disk.
 * Return: the malloc'd text, or NULL when the file is not open or a window
 * cannot hold it whole.
 */
char *wpe_ai_open_window_snapshot(FENSTER *f, const char *path)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 WpeReadOutcome o;
 size_t len = 0;

 if (!ws_find_window(f, full)) return NULL;
 return ws_read_for_window(full, &len, &o);
}

/**
 * wpe_ai_open_window_put_text - Show a window the text a snapshot kept, as
 * one undo step.
 * @f: any window of the editor; @path: the file; @text: the snapshot.
 *
 * Return: 1 when a window showed it, 0 when the file is no longer open or the
 * window kept the text it had.
 */
int wpe_ai_open_window_put_text(FENSTER *f, const char *path, const char *text)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 FENSTER *w = ws_find_window(f, full);

 if (!w || !ws_window_take_text(w, text, 0)) return 0;
 e_window_show_replaced_text(w);
 return 1;
}

/**
 * wpe_ai_open_window_unread - A window keeps its text although its file changed.
 * @f: any window of the editor; @path: the file.
 *
 * For a hook that failed after a write no window can hold whole: what the
 * hook left on the disk is not shown as the agent's text, the user is told,
 * and the next Save asks before it writes over the file.
 */
void wpe_ai_open_window_unread(FENSTER *f, const char *path)
{
 char abs[WPE_PATH_SIZE];
 const char *full = wpe_path_absolute_folded(path, abs, sizeof abs);
 FENSTER *w = ws_find_window(f, full);

 if (w) ws_window_file_unread(w, full);
}

/**
 * wpe_ai_window_step_token - Note the step an accept has just closed.
 * @w: the open window; @t: receives the buffer owner's token.
 *
 * Kept by the hook of an accepted change right after the accept, to know at
 * the hook's end whether nothing but the accept changed the text.
 */
void wpe_ai_window_step_token(FENSTER *w, WpeStepToken *t)
{
 e_buffer_step_token(e_window_text(w), t);
}

/**
 * wpe_ai_window_fold_file_into_last_step - Give a window the text a hook made
 * of an accepted change, so one Ctrl-U still takes back both.
 * @w: the open window; @path: the hook's copy; @t: the token of the accept's
 * step.
 *
 * The accept put its text into the window as one undo step at once.  When the
 * hook is done, the hook's text goes in as a change that joins that step, so
 * one Ctrl-U goes back from the hook's text to the text before the accept,
 * whatever keys were refused meanwhile.  An accept that changed nothing left
 * no step of its own, and the hook's text goes in as a step of its own: it
 * never joins the user's earlier one.  Nothing is done when the window cannot
 * hold the copy whole (ws_read_for_window), or when the window's text was changed by anything but the accept
 * meanwhile: the window keeps the accepted text.  The caller shows the window.
 * Return: WPE_AI_FOLD_JOINED, WPE_AI_FOLD_OWN_STEP or WPE_AI_FOLD_REFUSED.
 */
int wpe_ai_window_fold_file_into_last_step(FENSTER *w, const char *path, const WpeStepToken *t)
{
 BUFFER *b = e_window_text(w);
 WpeReadOutcome o;
 size_t len = 0;
 char *text = ws_read_for_window(path, &len, &o);
 int later, joined, took;

 if (!text) return WPE_AI_FOLD_REFUSED;
 later = e_buffer_step_later_begin(b, t);
 if (later == E_BUFFER_STEP_REFUSED) {
  free(text);
  return WPE_AI_FOLD_REFUSED;
 }
 took = ws_window_take_text(w, text, 0);
 e_buffer_step_end(b);
 free(text);
 if (!took)
  joined = WPE_AI_FOLD_REFUSED;
 else if (later == E_BUFFER_STEP_OWN)
  joined = WPE_AI_FOLD_OWN_STEP;
 else
  joined = WPE_AI_FOLD_JOINED;
 return joined;
}

/**
 * wpe_ai_window_hook_copy - Write a window's text to a temporary copy for the hook.
 * @w: the window holding the accepted change; @tmp/@sz: receives the copy's path.
 *
 * An accepted Edit stays in the buffer until the user saves, and a hook must
 * not break that promise by touching the file, so it works on a copy.  The
 * copy is a dot-file beside the real file that keeps its name and extension
 * (".ai-hook-<pid>-t.c"), so a formatter still sees the language and finds the
 * configuration file of that directory.  A copy that could not be written is
 * said in the pane: without it the command silently does not run, and the user
 * is left wondering why the text was not reformatted.
 * Return: 1 when the copy was written.
 */
int wpe_ai_window_hook_copy(FENSTER *w, char *tmp, size_t sz)
{
 char name[600], *full;
 WpeWriteOutcome o;
 if (!ws_is_real_file_window(w)) return 0;
 snprintf(name, sizeof name, WPE_OWN_FMT_HOOK, (long)getpid(), w->datnam);
 full = e_mkfilename(w->dirct, name);
 if (!full) return 0;
 if (strlen(full) >= sz) { free(full); return 0; }
 wpe_own_made(full);         /* the review hides this copy, and only this one */
 if (wpe_write_copy(w, full, &o) != 0) {
  int err = o.err;
  ws_write_failed(w, "write the post-edit copy of", full, err);
  wpe_ai_trace("post-edit copy failed %s: %s", full, strerror(err));
  free(full);
  return 0;
 }
 strcpy(tmp, full);
 free(full);
 return 1;
}

/* What a revert says for a file the checkpoint holds no copy of: there is no
 * errno and no command to quote, since nothing was attempted that could fail.
 * The record spells every path one way, so a scope path carrying "//" finds its
 * copy; a copy that cannot be found or read lands here, and saying so is the
 * truth the user acts on, since nothing was restored. */
#define WS_NO_BEFORE_IMAGE "the checkpoint holds no before image of it"

/**
 * ws_revert_failed - Say one file the revert could not put back, and fail.
 * @f: any window of the editor; @what: "restore" or "remove"; @path: the file;
 * @reason: why it kept the change, in the words of whoever refused.
 *
 * Undoing a change is the promise the whole review stands on, so the user hears
 * at once which file kept the change and why, and the trace says the revert
 * failed instead of claiming one that did not happen.  The window is left
 * alone, since reloading it would show text the disk does not hold.
 * Return: -1, so the caller's count of files that kept the change stays honest.
 */
static int ws_revert_failed(FENSTER *f, const char *what, const char *path, const char *reason)
{
 ws_say_failed(f, what, path, reason);
 wpe_ai_trace("changeset revert failed %s: %s", path, reason);
 return -1;
}

/**
 * ws_revert_left_since - Say that r left one file because it was written to after the run.
 * @f: any window of the editor; @path: the file.
 *
 * What the user gets: the words the editor has for a file that is not the one it knew: what it could not do,
 * why, and that nothing was changed.
 * Return: -1, as ws_revert_failed.
 */
static int ws_revert_left_since(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("Cannot put back %s: it was changed since the run ended.  Nothing was changed.", path);

 if (line) wpe_ai_pane_error(f, line);
 free(line);
 wpe_ai_trace("changeset revert left %s: changed since the run ended", path);
 return -1;
}

/* Why a revert refused a path, in the words the pane shows. */
#define WS_OUTSIDE_WORKSPACE "it is outside the workspace"
#define WS_NOT_RUN_CREATED   "the run did not create it"
#define WS_NAME_TOO_LONG     "its name is too long to hand to the shell whole"
#define WS_LINK_TARGET_BAD   "git's copy of the link holds no usable target"
static int ws_take_away_snapshot(FENSTER *f, const char *path);
static void ws_apply_expect_at(int dirfd, const char *leaf, WpeWriteExpect *x);
/* The longest sentence the write owner says about a revert. */
#define WS_REVERT_SENTENCE_MAX WPE_WRITE_SENTENCE_MAX

/* The conversions of a file's attributes (line ends, and a smudge program of the user's), the second
   way git hands a stored file back; the first is the stored bytes as they are. */
#define WS_GIT_CAT_CONVERTED "--filters"

/* The line of the question whether a filter is named for a file.  `git check-attr` prints "<path>: filter:
   <value>"; the value, taken after the last ": ", is "unspecified" or "unset" when no filter applies (exit 1)
   and a driver's name otherwise (exit 0).  The path is quoted by git, so no newline of a name splits it. */
#define WS_FILTER_LINE \
 "cd %s || exit 3; V=$(" WS_GIT_WORD " --literal-pathspecs check-attr filter -- %s 2>/dev/null) || exit 3; " \
 "case \"${V##*: }\" in unspecified|unset) exit 1;; esac; exit 0"

/**
 * ws_git_names_filter - Do the attributes of this file name a filter program?
 * @rel: the file, relative to the workspace.
 * Return: YES when a filter driver is set for it, NO when none is, else the reply of a git that did
 * not answer.
 *
 * What the user gets: a restore never runs a program a command could have
 * rewritten.  A filter's smudge side can source scripts of the workspace, so
 * the run can make `r` write what it likes.  The line reads the value after
 * the last ": " of git's answer, so a file whose own name holds ": unset" is
 * not taken for one with no filter.
 */
static WsGitReply ws_git_names_filter(const char *rel)
{
 char q[WS_QUOTED_PATH_SIZE], qr[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)];

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_quote_whole(qr, sizeof qr, rel) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_FILTER_LINE, q, qr) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 return ws_git_ask(WS_GITQ_FILTER, cmd, WS_GIT_KIND_READ);
}

/* The restore line, in one start with the store read-only (so nothing can change between its steps):
   1. the stored bytes of the file, named by the id the checkpoint's commit gives (`cat-file blob`);
   2. those bytes hashed as they are (`hash-object --no-filters`) and compared with that id: a mismatch is
      status WS_STORE_DAMAGED and nothing more runs;
   3. only for a converted restore, the conversions of the file's attributes (line ends, a smudge
      program of the user's), through the same name.  The hash is of the bytes git stores, never of the
      converted bytes, so a file with a line-end conversion passes. */
#define WS_STORE_BEFORE   "before"
#define WS_STORE_AFTER    "after"
#define WS_STORE_DAMAGED_FMT "the editor's copy of %s from before the run is damaged. Nothing was written."
#define WS_STORE_FLIP_FRAGMENT \
 "printf '\\377' | dd of=\"$" WS_ROOM_OUT_VAR "/" WS_STORE_BEFORE "\" bs=1 count=1 conv=notrunc 2>/dev/null && "
/* A name the checkpoint's commit does not hold ends the line with a number of its own, so the door can tell "the
   file was not there" from "git did not answer": 98 when no ancestor of the name is a submodule, 96 when one is
   (its files are not in this commit, and the editor cannot say what they held), 1 when the commit itself is
   missing.  The two arguments are the ref and the quoted name. */
#define WS_SHOW_NO_PATH_FRAGMENT \
 "{ " WS_GIT_WORD " rev-parse --verify %s^{commit} >/dev/null 2>&1 || exit 1; P=%s; " \
 "while case \"$P\" in *[/]*) true;; *) false;; esac; do P=${P%%[/]*}; " \
 "T=$(" WS_GIT_WORD " --literal-pathspecs ls-tree %s -- \"./$P\" 2>/dev/null); " \
 "case \"$T\" in 160000*) exit 96;; esac; done; exit 98; }"
#define WS_SHOW_LINE_RAW \
 "cd %s && { ID=$(" WS_GIT_WORD " rev-parse --verify %s 2>/dev/null); " \
 "[ -n \"$ID\" ] || " WS_SHOW_NO_PATH_FRAGMENT "; } && " \
 WS_GIT_WORD " cat-file blob \"$ID\" 2>&1 >\"$" WS_ROOM_OUT_VAR "/" WS_STORE_BEFORE "\" && %s" \
 "H=$(" WS_GIT_WORD " hash-object --no-filters -t blob -- \"$" WS_ROOM_OUT_VAR "/" WS_STORE_BEFORE "\") && " \
 "{ [ \"$H\" = \"$ID\" ] || exit 97; }"
#define WS_SHOW_LINE_CONVERTED \
 WS_SHOW_LINE_RAW " && " WS_GIT_WORD " cat-file " WS_GIT_CAT_CONVERTED " %s 2>&1 >\"$" WS_ROOM_OUT_VAR "/" WS_STORE_AFTER "\""

/**
 * ws_git_show_line - Build the restore line of one file.
 * @cmd/@n: receive it; @rel: the file; @raw: 1 for the stored bytes as they are, 0 through the conversions.
 * Return: 0, or -1 when a name does not fit or there is no git.
 */
static int ws_git_show_line(char *cmd, size_t n, const char *rel, int raw)
{
 char q[WS_QUOTED_PATH_SIZE], spec[WS_REF_SPEC_SIZE], qs[WS_QUOTED_PATH_SIZE], qr[WS_QUOTED_PATH_SIZE];
 const char *flip = wpe_test_fault_count(WPE_TEST_FAULT_STORE_FLIP) != 0 ? WS_STORE_FLIP_FRAGMENT : "";

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || WPE_FMT_WHOLE(spec, "%s:./%s", ck_ref, rel) != WPE_FMT_OK ||
     ws_quote_whole(qs, sizeof qs, spec) != 0 || ws_quote_whole(qr, sizeof qr, rel) != 0)
  return -1;
 if (raw)
  return ws_git_fmt(cmd, n, WS_SHOW_LINE_RAW, q, qs, ck_ref, qr, ck_ref, flip) == WPE_FMT_OK ? 0 : -1;
 return ws_git_fmt(cmd, n, WS_SHOW_LINE_CONVERTED, q, qs, ck_ref, qr, ck_ref, flip, qs) == WPE_FMT_OK ? 0 : -1;
}

/** How a fetch of the checkpoint's copy of a file ended, when it did not give the bytes. */
enum {
 WS_SHOW_OK = 0,              /* the bytes are in the buffer */
 WS_SHOW_FAILED = -1,         /* git refused, did not answer, or the stored bytes are damaged */
 WS_SHOW_NO_PATH = -2,        /* the checkpoint's commit has no such file */
 WS_SHOW_IN_SUBMODULE = -3,   /* the name lies inside a submodule: its files are not in the commit */
 WS_SHOW_TOO_BIG = -4         /* git holds the file and it is over WPE_AI_BEFORE_IMAGE_MAX: r cannot put it back either */
};

/**
 * ws_git_show_checked - Fetch a file's content as the checkpoint's git ref holds it, after checking the stored bytes.
 * @rel: the file, relative to the workspace; @raw: 1 for the stored bytes as
 * they are, 0 through the file's conversions; @buf/@len: receive the malloc'd
 * bytes and their count; @reason/@rsz: receive git's own sentence on failure.
 * Return: WS_SHOW_OK with the content, else WS_SHOW_FAILED (git refused or did not answer, or the
 * stored bytes are not the bytes of their name), WS_SHOW_NO_PATH, WS_SHOW_IN_SUBMODULE or
 * WS_SHOW_TOO_BIG; @reason holds git's own words in every case.
 *
 * What the user gains: the before image comes from git, byte for byte, and
 * goes back into the very file through the write owner, so the file keeps its
 * inode, its other names and its bits; and a copy that was changed under its
 * name is never written to the project (it is refused with a sentence).  The
 * content goes through a file in the start's own room and not through the
 * command's captured text, which is cut short and holds no NUL byte.
 */
static int ws_git_show_checked(const char *rel, int raw, char **buf, size_t *len, char *reason, size_t rsz)
{
 char cmd[WS_GIT_COMMAND_SIZE(5)], *out;
 WsGitRoom use;
 WsRoomAnswer ans;
 WsGitReply reply;
 int status = 0;

 *buf = NULL; *len = 0;
 if (ws_git_show_line(cmd, sizeof cmd, rel, raw) != 0) {
  snprintf(reason, rsz, "%s", WS_NAME_TOO_LONG);
  return -1;
 }
 ws_git_answer_use(&use, &ans, NULL);
 ans.leaf = raw ? WS_STORE_BEFORE : WS_STORE_AFTER;
 ans.whole_max = WPE_AI_BEFORE_IMAGE_MAX;
 out = ws_git_run_with(WS_GITQ_SHOW, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE, &use);
 reply = ws_git_reply_of_done(status);
 if (reply == WS_GIT_YES) { *buf = ans.text; *len = ans.len; }
 else if (reply == WS_GIT_REFUSED) (void)wpe_fmt_shown(reason, rsz, "%s", ws_git_reply_words(reply));
 else if (status == WS_STORE_DAMAGED) snprintf(reason, rsz, WS_STORE_DAMAGED_FMT, rel);
 else ws_output_reason(out, status, reason, rsz);
 free(out);
 if (reply == WS_GIT_YES && !*buf) snprintf(reason, rsz, "%s", "git's copy could not be read");
 if (*buf) return WS_SHOW_OK;
 if (reply == WS_GIT_YES) return WS_SHOW_TOO_BIG;
 if (status == WS_STORE_NO_PATH) return WS_SHOW_NO_PATH;
 if (status == WS_STORE_IN_SUBMODULE) return WS_SHOW_IN_SUBMODULE;
 return WS_SHOW_FAILED;
}

/* Why a revert refused a path whose folders now lead outside the tree.  Git
   mode refuses too: `git checkout` of a path beyond a link touches nothing
   outside but also exits 0 having restored nothing, which the review must not
   count as a file put back. */
#define WS_FOLDER_LINK "a link has taken the place of a folder on the way.  Nothing was written."
#define WS_ROOT_LINK   "the workspace folder was replaced by a link; nothing was restored or removed."

/**
 * ws_revert_root_refused - Refuse a revert when the workspace folder was replaced.
 * @f: any window of the editor; @what: "restore" or "remove"; @path: the file.
 * Return: 0 when the folder is still the one of the checkpoint, -1 after
 * saying the refusal (counted as a failure by the caller).
 *
 * Asked before a revert writes or removes anything, so a link put in place of
 * the workspace folder never leads a restore or a removal to another place.
 */
static int ws_revert_root_refused(FENSTER *f, const char *what, const char *path)
{
 if (ws_root_unchanged()) return 0;
 return ws_revert_failed(f, what, path, WS_ROOT_LINK);
}

/**
 * ws_real_stays_in_tree - Does the reviewed path still lead where the review listed it?
 * @path: the file as the review names it; @real: where its folder really leads,
 * from the look.
 * Return: 1 when @real is the resolved workspace plus the path's own part, or
 * when the path is not below the workspace at all (a file beyond it, which no
 * folder link inside the tree can have moved); 0 when a link sits on the way.
 *
 * What the user gains: a link a command planted in place of a folder inside the
 * workspace cannot lead a revert to a file outside it.  The workspace itself is
 * resolved once, at the checkpoint (ck_rdir), so one reached through a link keeps
 * working, and one replaced by a link later is caught by ws_root_unchanged.
 */
static int ws_real_stays_in_tree(const char *path, const char *real)
{
 char want[WPE_PATH_RESOLVED_MAX];
 const char *rel = ws_workspace_rel(path);
 if (!rel) return 1;
 if (WPE_FMT_WHOLE(want, "%s%s%s", ck_rdir, strcmp(ck_rdir, "/") ? "/" : "", rel) != WPE_FMT_OK)
  return 0;
 return strcmp(real, want) == 0;
}

/**
 * ws_folders_stay_in_tree - Do the folders of a reviewed path still lead where the review listed them?
 * @path: the file as the review names it.
 * Return: 1 when they do (or the path is not below the workspace), 0 when a
 * link sits on the way or the folders cannot be followed.
 *
 * Asked before any link branch of a revert, so a file reached through a
 * planted folder link is never restored, checked out or counted as put back.
 */
static int ws_folders_stay_in_tree(const char *path)
{
 char real[WPE_PATH_RESOLVED_MAX];
 WpeWriteExpect x;
 if (!ws_workspace_rel(path)) return 1;
 if (wpe_path_look_name(path, real, sizeof real, &x) != 0) return 0;
 return ws_real_stays_in_tree(path, real);
}

static void ws_say_notice(FENSTER *f, char *line);   /* (below) */

/** ws_folder_bits_known - The bits a folder that is made again is owed: those of the checkpoint, or those a revert took it away with. */
static int ws_folder_bits_known(const char *path, mode_t *bits)
{
 const WpeWay *made = wpe_ways_find(&ws_back_made, path);

 if (wpe_ckrec_then_mode(ck_rec, path, bits)) return 1;
 if (made) *bits = made->owed;
 return made != NULL;
}

/**
 * ws_revert_remake_folders - Make again the folders of a file that goes back, below the workspace.
 * @f: any window of the editor, which the pane speaks through; @rootfd: the workspace, open; @dir: the
 * folders below it ("a/b").
 * Return: 0 when the way is there, -1 with errno.  A folder whose bits the checkpoint did not know stays
 * 0700, and the pane says so.
 *
 * What the user gets: files of a folder the run removed or renamed come back in it, and each folder
 * made again wears the bits the checkpoint saw on it.
 */
static int ws_revert_remake_folders(FENSTER *f, int rootfd, const char *dir)
{
 char (*made)[WPE_PATH_SIZE], full[WPE_PATH_SIZE], line[WPE_CK_SENTENCE_MAX];
 int n_made = 0, i, fd, room = 1, rc;
 const char *slash;
 mode_t bits;
 WpeModeKept kept;

 for (slash = dir; (slash = strchr(slash, '/')) != NULL; slash++) room++;     /* one part more than the slashes */
 made = malloc((size_t)room * sizeof *made);
 if (!made) {
  errno = ENOMEM;
  return -1;
 }
 /* Each folder is made for the owner alone, and wears the bits it had only afterwards, deepest first so a
    parent that gives no way in is closed last; where the checkpoint does not know them it stays 0700. */
 rc = wpe_write_folders_make_private(rootfd, dir, made, &n_made, room);
 for (i = n_made - 1; rc == 0 && i >= 0; i--) {
  if (WPE_FMT_WHOLE(full, "%s/%s", ck_dir, made[i]) != WPE_FMT_OK) continue;
  if (ws_ways_on && ws_folder_bits_known(full, &bits) && ws_way_note(full, S_IRWXU, bits) == 0) {      /* more files may go into it */
   (void)wpe_ways_set(&ws_back_made, full, bits, bits);      /* and it goes when the way back takes the last one out */
   continue;
  }
  if (!wpe_ckrec_then_mode(ck_rec, full, &bits) ||
      (fd = wpe_write_folder_open(rootfd, made[i])) < 0) {
   if (wpe_ckrec_private_folder_line(line, sizeof line, full) > 0) ws_say_notice(f, line);
   continue;
  }
  (void)wpe_write_set_mode_fd(fd, bits, &kept);
  close(fd);
 }
 free(made);
 return rc;
}

/**
 * ws_revert_folder_open - Open the folder a reviewed file is in, below the workspace, following no link.
 * @f: any window of the editor; @what: "restore" or "remove", for the sentence; @path: the file as the
 * review names it; @dirfd/@leaf: receive the open folder and the file's name in it.
 * Return: 1 when the folder is open (the caller closes @dirfd), 0 when the file is not below the
 * workspace (the caller goes by name: no folder link inside the tree can lead there), -1 (said) when a part
 * of the way is a link or not a folder now.
 *
 * What the user gets: a revert writes or removes in the folder this opened and the review judged, so a
 * folder swapped for a link after the review is never followed, whatever the swap's timing.  The workspace
 * itself is the folder resolved at the checkpoint, so one reached through a link keeps working.
 */
static int ws_revert_folder_open(FENSTER *f, const char *what, const char *path, int *dirfd, char *leaf, size_t n,
                                 int make_missing)
{
 const char *rel = ws_workspace_rel(path), *slash;
 char dir[WPE_PATH_SIZE], real[WPE_PATH_RESOLVED_MAX];
 WpeWriteExpect looked;
 size_t dlen;
 int rootfd;

 if (!rel) return 0;
 /* The name as the review lists it must still lead where it did: a link above the workspace that
    now points elsewhere is a change the user sees, and nothing is touched beyond it.  A name that
    is not there is not a link (the folder walk below says what is missing). */
 if (wpe_path_look_name(path, real, sizeof real, &looked) == 0 && !ws_real_stays_in_tree(path, real))
  return ws_revert_failed(f, what, path, WS_FOLDER_LINK);
 slash = strrchr(rel, '/');
 dlen = slash ? (size_t)(slash - rel) : 0;
 if (WPE_FMT_WHOLE(dir, "%.*s", (int)dlen, rel) != WPE_FMT_OK || wpe_path_copy(leaf, n, slash ? slash + 1 : rel) != 0)
  return ws_revert_failed(f, what, path, WS_FOLDER_LINK);
 rootfd = open(ck_rdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (rootfd < 0) return ws_revert_failed(f, what, path, strerror(errno));
 *dirfd = wpe_write_folder_open(rootfd, dir);
 if (*dirfd < 0 && errno == ENOENT && make_missing) {
  /* The run removed or moved a folder: a revert puts the user's files back, so the folders come
     back first, one part at a time without following a link, with the bits they had. */
  if (ws_revert_remake_folders(f, rootfd, dir) == 0) *dirfd = wpe_write_folder_open(rootfd, dir);
  else errno = ENOENT;
 }
 close(rootfd);
 if (*dirfd < 0 && errno == ENOENT) return ws_revert_failed(f, what, path, strerror(errno));
 if (*dirfd < 0) return ws_revert_failed(f, what, path, WS_FOLDER_LINK);
 wpe_ai_test_swap_at(WS_TEST_SWAP_AFTER_REVERT_CHECK);
 return 1;
}

/* How a folder is opened that is only a way to a file in it: a folder the user may write in and not list is
   one too.  Where the system has no such way, it must be one he may read. */
#ifdef O_PATH
# define WS_FOLDER_WAY O_PATH
#else
# define WS_FOLDER_WAY O_RDONLY
#endif

/**
 * ws_revert_outside_open - Open the folder of a reviewed file that is beyond the workspace.
 * @f: any window of the editor; @what: "restore" or "remove"; @path: the file as the review names it;
 * @dirfd/@leaf: receive the open folder (the caller closes it) and the file's name in it.
 * Return: 0, or -1 (said) when the folder cannot be opened.
 *
 * What the user gets: the file is judged and taken away in one and the same folder, so a link that takes
 * the folder's name in between leads the removal nowhere.  A link on the way before that is followed: the
 * judge then compares the file it finds there with the one the review showed.
 */
static int ws_revert_outside_open(FENSTER *f, const char *what, const char *path, int *dirfd, char *leaf, size_t n)
{
 const char *slash = strrchr(path, '/');
 char dir[WPE_PATH_SIZE];

 if (!slash || WPE_FMT_WHOLE(dir, "%.*s", (int)(slash - path + 1), path) != WPE_FMT_OK ||
     wpe_path_copy(leaf, n, slash + 1) != 0)
  return ws_revert_failed(f, what, path, strerror(ENAMETOOLONG));
 *dirfd = open(dir, WS_FOLDER_WAY | O_DIRECTORY | O_CLOEXEC);
 if (*dirfd < 0) return ws_revert_failed(f, what, path, strerror(errno));
 wpe_ai_test_swap_at(WS_TEST_SWAP_AFTER_REVERT_CHECK);
 return 0;
}

/* Said when the file to bring back has a folder in its place that holds what is not the run's. */
#define WS_FOLDER_IN_THE_WAY "a folder took its place and holds files that are not the run's.  It was left as it is."

/**
 * ws_folder_in_the_way - Is a folder where a file the checkpoint saw is to come back?  Take it away
 * when it is empty.
 * @dirfd: the folder the name is in, open; @leaf: the name; @path: the file as the review names it.
 * Return: 0 when no folder is in the way or an empty one was removed, -1 when it holds something.
 *
 * What the user gets: a file the run replaced by a folder comes back with revert all once the files
 * the run made in the folder were taken away, and a folder that still holds anything else (a file of
 * the user's) is left as it is and the file is said not to come back.
 */
static int ws_folder_in_the_way(int dirfd, const char *leaf, const char *path)
{
 struct stat st;
 char made[1][WPE_PATH_SIZE];
 const char *rel = ws_workspace_rel(path);
 int rootfd, gone;

 if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode)) return 0;
 if (!rel || wpe_path_copy(made[0], sizeof made[0], rel) != 0) return -1;
 rootfd = open(ck_rdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (rootfd < 0) return -1;
 gone = wpe_write_folders_remove(rootfd, made, 1);
 close(rootfd);
 return gone == 1 ? 0 : -1;
}

/** ws_revert_opens - Give a read-only file or folder, as it was just seen, the bits a revert needs.  Return: 0, or the errno: another owner's stays shut. */
static int ws_revert_opens(const char *path, const WpeSeen *look, mode_t bits, WpeModeKept *kept)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_REVERT_NOT_HIS) != 0) return EPERM;
 return wpe_write_put_bits_back(path, look, bits, kept);
}

/**
 * ws_restore_unshut - Let the revert write into a file of his that is read-only.
 * @real: the file; @x: what was just seen at its name; @shut: receives the bits it had.
 * Return: 1 when it was read-only and can be written now; 0 when there was nothing to do, or the system refuses
 * (another owner's file): the write then fails and says why.
 *
 * What the user gets: read-only protects a file from an edit by mistake, not from its own old text.  It has its
 * bits back with the text.
 */
static int ws_restore_unshut(const char *real, const WpeWriteExpect *x, mode_t *shut)
{
 WpeModeKept kept;

 if (!x->exists || !x->regular || faccessat(AT_FDCWD, real, W_OK, AT_EACCESS) == 0 || errno != EACCES) return 0;
 *shut = wpe_seen_mode(&x->seen) & WS_MODE_BITS;
 if (*shut & S_IWUSR || ws_revert_opens(real, &x->seen, *shut | S_IWUSR, &kept) != 0) {
  *shut = 0;
  return 0;
 }
 wpe_ai_trace("changeset restore into a read-only file %s %04o", real, (unsigned)*shut);
 return 1;
}

/** ws_restore_shut_again - The write failed: the file is read-only as before. */
static void ws_restore_shut_again(const char *real, mode_t shut)
{
 WpeModeKept kept;
 WpeSeen look;

 if (wpe_seen_look_name(real, 0, &look) == 0) (void)wpe_write_put_bits_back(real, &look, shut, &kept);
}

/** ws_revert_write_test_fails - Does a test want this old text refused, as by a disk that fails? */
static int ws_revert_write_test_fails(void)
{
 static int asked;

 return wpe_test_fault_count(WPE_TEST_FAULT_REVERT_WRITE_FAIL) == ++asked;
}

/**
 * ws_restore_before_image - Put a file's before image back, through the write owner.
 * @f: any window of the editor; @path: the file, as the review names it;
 * @text/@len: the before image, which may hold NUL bytes.
 *
 * The one place a revert writes a user's file.  What the user gets: the file
 * is what it was before the run, in the very same file (the inode, the other
 * names and a window's identity are kept), wearing the permission bits recorded
 * before the assistant's first write, or its own when none was recorded.  The
 * name is looked at afresh, without following a link at its end (only the
 * folder is followed), and the write is held to that look, so a link planted
 * at the name, or a file swapped in, since the review began is refused and
 * said: the revert never writes into whatever a link leads to.  No
 * .bak is made, and a bit the system would not give back is named in the pane.
 * Return: 0 when the file holds the before image, -1 when it kept the change.
 */
static int ws_restore_before_image(FENSTER *f, const char *path, const char *text, size_t len)
{
 char real[WPE_PATH_RESOLVED_MAX], say[WS_REVERT_SENTENCE_MAX], leaf[WPE_PATH_SIZE];
 WpeWriteExpect x;
 WpeWriteOutcome o;
 FENSTER *w;
 int dirfd = -1, opened, rc;
 mode_t mode, shut = 0;
 int unshut = 0;
 if (ws_revert_write_test_fails()) return ws_revert_failed(f, "restore", path, strerror(EIO));
 opened = ws_revert_folder_open(f, "restore", path, &dirfd, leaf, sizeof leaf, 1);
 if (opened < 0) return -1;
 if (opened) {
  /* The folders were opened one part at a time without a link, so the file's real name is the workspace's
     plus its own part, and the write goes through the folder that was judged. */
  if (WPE_FMT_WHOLE(real, "%s%s%s", ck_rdir, strcmp(ck_rdir, "/") ? "/" : "", ws_workspace_rel(path)) != WPE_FMT_OK) {
   close(dirfd);
   return ws_revert_failed(f, "restore", path, WS_FOLDER_LINK);
  }
  if (ws_folder_in_the_way(dirfd, leaf, path) < 0) {
   close(dirfd);
   return ws_revert_failed(f, "restore", path, WS_FOLDER_IN_THE_WAY);
  }
  mode = ws_mode_recorded(real);
  ws_apply_expect_at(dirfd, leaf, &x);
  unshut = ws_restore_unshut(real, &x, &shut);
  if (unshut) {
   if (mode == WPE_WRITE_NO_RECORDED_MODE) mode = shut;
   ws_apply_expect_at(dirfd, leaf, &x);
  }
  w = ws_window_of_file(f, real, &x);
  rc = wpe_write_restore_text_at(dirfd, leaf, text, len, mode,
                                 w ? &w->file_id : NULL, &x, &o);
  close(dirfd);
  if (rc != 0 && unshut) ws_restore_shut_again(real, shut);
 } else {
  if (wpe_path_look_name(path, real, sizeof real, &x) != 0)
   return ws_revert_failed(f, "restore", path, strerror(errno));
  if (!ws_real_stays_in_tree(path, real))
   return ws_revert_failed(f, "restore", path, WS_FOLDER_LINK);
  w = ws_window_of_file(f, real, &x);
  rc = wpe_write_restore_text(real, text, len, ws_mode_recorded(real),
                              w ? &w->file_id : NULL, &x, &o);
 }
 if (rc != 0) {
  wpe_write_sentence(say, sizeof say, &o, WPE_WRITE_THEN_PUT_BACK);
  return ws_revert_failed(f, "restore", path, say);
 }
 wpe_gitwatch_own_write(path, &o.written);
 if (w) wpe_write_window_wrote_file(w, &o.written, o.byte_sum);
 if (wpe_write_sentence(say, sizeof say, &o, WPE_WRITE_THEN_NOTHING_MORE) > 0)
  wpe_ai_pane_error(f, say);
 return 0;
}

/* The line of the question whether the checkpoint holds a name as a link: `ls-tree` prints the entry's mode
   first (120000 for a link) and nothing for a name that is not there, which is "no" (exit 1). */
#define WS_LINK_LINE \
 "cd %s || exit 3; L=$(" WS_GIT_WORD " --literal-pathspecs ls-tree %s -- %s 2>/dev/null) || exit 3; " \
 "case \"$L\" in 120000*) exit 0;; esac; exit 1"

/**
 * ws_git_entry_is_link - Is this file a symbolic link in the checkpoint's git ref?
 * @rel: the file, relative to the workspace.
 * Return: YES when git's entry for it has mode 120000, NO when it has another mode or none, else the
 * reply of a git that did not answer.
 */
static WsGitReply ws_git_entry_is_link(const char *rel)
{
 char q[WS_QUOTED_PATH_SIZE], spec[WS_REF_SPEC_SIZE], qs[WS_QUOTED_PATH_SIZE];
 char cmd[WS_GIT_COMMAND_SIZE(2)];
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     WPE_FMT_WHOLE(spec, "./%s", rel) != WPE_FMT_OK ||
     ws_quote_whole(qs, sizeof qs, spec) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_LINK_LINE, q, ck_ref, qs) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 return ws_git_ask(WS_GITQ_LINK, cmd, WS_GIT_KIND_READ);
}

static int ws_put_link(FENSTER *f, const char *path, const char *text);

/**
 * ws_restore_link - Put a link back as the checkpoint held it, with the editor's own hands.
 * @f: any window of the editor; @path: the name; @rel: relative to the workspace.
 *
 * What the user gets: `r` on a link restores the link itself, never what it
 * leads to, and no git writes the work tree to do it.  The target comes from
 * git's copy (a link's blob is its target), and the name is replaced by a
 * rename (wpe_write_link_at), which never writes through a link.
 * Return: 0 when the link is back, -1 when it kept the change (the sentence is said).
 */
static int ws_restore_link(FENSTER *f, const char *path, const char *rel)
{
 char reason[600], *target, text[WPE_PATH_SIZE];
 size_t len;

 if (ws_git_show_checked(rel, 1, &target, &len, reason, sizeof reason) != 0)
  return ws_revert_failed(f, "restore", path, reason);
 if (memchr(target, '\0', len) || len == 0 || len >= WPE_PATH_SIZE) {
  free(target);
  return ws_revert_failed(f, "restore", path, WS_LINK_TARGET_BAD);
 }
 memcpy(text, target, len);
 text[len] = '\0';
 free(target);
 return ws_put_link(f, path, text);
}

/* The link that is being made, in the checkpoint's folder: who makes it (a journal head), then the name it is for. */
#define WS_LINK_ASIDE_LEAF "aside"
#define WS_LINK_ASIDE_HEAD WPE_JOURNAL_MAGIC " aside 1\n"

/** ws_link_aside_say - Write down that this editor makes a link for @path: a kill can leave it half made. */
static void ws_link_aside_say(const char *path)
{
 char at[WPE_PATH_SIZE], owner[WPE_JOURNAL_OWNER_MAX], text[sizeof WS_LINK_ASIDE_HEAD + WPE_JOURNAL_OWNER_MAX + WPE_PATH_SIZE + 1];

 wpe_journal_owner_put(owner, sizeof owner);
 if (ws_open_path(WS_LINK_ASIDE_LEAF, at, sizeof at) != 0 ||
     WPE_FMT_WHOLE(text, "%s%s\n%s", WS_LINK_ASIDE_HEAD, owner, path) != WPE_FMT_OK ||
     wpe_journal_write_unflushed(at, text, strlen(text)) != 0)
  wpe_ai_trace("link in the making: not written down %s", path);
}

static void ws_link_aside_done(void)
{
 if (ck_leaf[0]) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_LINK_ASIDE_LEAF);
}

/** ws_link_aside_take - Take away the link process @pid made beside @path and never gave its name; nothing but a link. */
static void ws_link_aside_take(const char *path, long pid)
{
 char folder[WPE_PATH_SIZE], name[WPE_PATH_SIZE], *slash, *real;
 struct stat st;

 if (wpe_path_copy(folder, sizeof folder, path) != 0 || !(slash = strrchr(folder, '/')) || slash == folder) return;
 *slash = '\0';
 real = realpath(folder, NULL);
 if (real && strcmp(real, folder) == 0 &&          /* a folder that is a link now leads somewhere else */
     WPE_FMT_WHOLE(name, "%s/" WPE_WRITE_LINK_ASIDE, folder, pid) == WPE_FMT_OK &&
     lstat(name, &st) == 0 && S_ISLNK(st.st_mode) && unlink(name) == 0)
  wpe_ai_trace("link left half made: taken away %s", name);
 free(real);
}

/**
 * ws_link_aside_settle - At the next start: an editor that is gone left a link half made beside one of the user's.
 *
 * What the user gets: no stray xwpe-link file stays in the project after a kill.
 */
static void ws_link_aside_settle(void)
{
 char at[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *text, *path;
 unsigned long version;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 size_t len;

 if (ws_open_path(WS_LINK_ASIDE_LEAF, at, sizeof at) != 0 || wpe_journal_read(at, &text, &len, &why) != 0) return;
 path = strchr(text, '\n');
 path = path ? strchr(path + 1, '\n') : NULL;
 if (path && wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) &&
     !wpe_journal_owner_alive(pid, &start, boot)) {
  ws_link_aside_take(path + 1, (long)pid);
  ws_link_aside_done();
 }
 free(text);
}

/**
 * ws_put_link - Make a link at a name again, in one step.
 * @f: any window of the editor; @path: the name; @text: where it leads.
 * Return: 0 when the link is there, -1 when what stood there stays (the sentence is said).
 */
static int ws_put_link(FENSTER *f, const char *path, const char *text)
{
 char leaf[WPE_PATH_SIZE];
 int dirfd, opened, rc;

 opened = ws_revert_folder_open(f, "restore", path, &dirfd, leaf, sizeof leaf, 1);
 if (opened < 0) return -1;
 if (!opened && ws_revert_outside_open(f, "restore", path, &dirfd, leaf, sizeof leaf) != 0) return -1;
 ws_link_aside_say(path);
 rc = wpe_write_link_at(dirfd, leaf, text);
 close(dirfd);
 ws_link_aside_done();
 if (rc != 0) return ws_revert_failed(f, "restore", path, strerror(errno));
 return 0;
}

/**
 * ws_name_is_link - Is there a symbolic link at this name now?
 * @path: the file.
 */
static int ws_name_is_link(const char *path)
{
 struct stat st;
 return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

/**
 * ws_take_away_git - Take away one untracked file the record proves the run made.
 * @f: any window of the editor; @path: the file; @rel: relative to the workspace.
 *
 * Only a CREATED verdict, judged from a fresh look at the name, gets here:
 * "not in the before list" is no longer enough.
 * Return: 0 when the file is gone, -1 when it kept the change.
 */
static int ws_take_away_git(FENSTER *f, const char *path, const char *rel)
{
 (void)rel;
 return ws_take_away_snapshot(f, path);      /* the editor's own remove: no git form writes the work tree */
}

/**
 * ws_say_restored_raw - Tell the user a restored file went back as git stores it.
 * @f: any window of the editor; @path: the file.
 *
 * The file's attributes name a filter program, and no program runs in a
 * restore: the stored bytes were written, so a file kept in another form in
 * the work tree (a git-lfs pointer's content, a smudged text) is to be
 * checked out by the user's own git.  The sentence names the file twice, so it
 * is built in memory of its own: a line of a fixed size dropped the whole
 * message for a long path, and a file the user was not told about looks like
 * one that went back as the work tree had it.
 */
static void ws_say_restored_raw(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("restored %s as git stores it: a filter of yours is named for it and was not run. "
                          "Run `git checkout -- %s` yourself to apply it.", path, path);

 if (!line)
  return;
 wpe_ai_pane_error(f, line);
 free(line);
}

/** ws_git_reply_is_none - Did a question get no answer (the sandbox refused it, or git did not answer)? */
static int ws_git_reply_is_none(WsGitReply r)
{
 return r == WS_GIT_REFUSED || r == WS_GIT_UNANSWERED;
}

/**
 * ws_restore_unasked - Refuse a restore because a question about the file got no answer from git.
 * @f: any window of the editor; @path: the file; @reply: REFUSED or UNANSWERED.
 * Return: -1, the file kept the change.
 *
 * What the user gets: when git cannot say whether the file is a link or has a filter, nothing is
 * written, and the sentence says whether the sandbox refused or git did not answer.  Pressing `r`
 * again, once git answers, puts the exact file back; a guess here would write the wrong line ends
 * or a link's target as the file's text.
 */
static int ws_restore_unasked(FENSTER *f, const char *path, WsGitReply reply)
{
 char reason[WS_REVERT_SENTENCE_MAX];

 if (WPE_FMT_WHOLE(reason, "%s. Nothing was written.", ws_git_reply_words(reply)) != WPE_FMT_OK)
  return ws_revert_failed(f, "restore", path, ws_git_reply_words(reply));
 if (reply == WS_GIT_UNANSWERED) ws_say_start_notes(f);
 return ws_revert_failed(f, "restore", path, reason);
}

/** What `r` writes back for a tracked file of a git checkpoint. */
typedef enum {
 WS_RTEXT_BYTES,    /* @text and @len are the bytes r writes (@stored_as_is: git's stored bytes, a filter is named) */
 WS_RTEXT_LINK,     /* git holds a link: r puts it back by its target, there is no text */
 WS_RTEXT_REFUSED,  /* a folder on the way leads outside the tree: nothing is written */
 WS_RTEXT_UNASKED,  /* git did not answer a question about the file: @reply says which */
 WS_RTEXT_FAILED    /* git's copy could not be given: @reason */
} WsRText;
typedef struct {
 WsRText     what;
 int         stored_as_is;   /* a filter is named: git's stored bytes, no conversion */
 char       *text;      /* BYTES: malloc'd, the caller frees it */
 size_t      len;
 WsGitReply  reply;
 int         shown;     /* FAILED after a fetch of git's copy: how it ended (WS_SHOW_*), else WS_SHOW_OK */
 char        reason[600];
} WsRestoredText;

/* The texts `r` writes back for many tracked files, in one start with the store read-only.  For each name of the
   list the line does what is done for one file (ws_git_restored_text, WS_SHOW_LINE_*): a link has no text, the
   stored bytes are checked against their name, a file whose attributes name a filter comes as git stores it, and
   any other through its conversions. */
#define WS_OLD_TEXTS_LINE \
 "cd %s || exit 3; R=%s; O=\"$" WS_ROOM_OUT_VAR "\"; " \
 "f() { T=$(" WS_GIT_WORD " --literal-pathspecs ls-tree \"$R\" -- \"$2\" 2>/dev/null) || return 0; " \
 "case \"$T\" in 100*) ;; *) return 0;; esac; " \
 "I=$(" WS_GIT_WORD " rev-parse --verify \"$R:./$2\" 2>/dev/null) || return 0; " \
 WS_GIT_WORD " cat-file blob \"$I\" >\"$O/$1.stored\" 2>/dev/null || return 0; " \
 "H=$(" WS_GIT_WORD " hash-object --no-filters -t blob -- \"$O/$1.stored\") || return 0; " \
 "[ \"$H\" = \"$I\" ] || return 0; W=r; " \
 "V=$(" WS_GIT_WORD " --literal-pathspecs check-attr filter -- \"$2\" 2>/dev/null) || return 0; " \
 "case \"${V##*: }\" in unspecified|unset) W=c; " \
 WS_GIT_WORD " cat-file " WS_GIT_CAT_CONVERTED " \"$R:./$2\" >\"$O/$1.stored\" 2>/dev/null || return 0;; esac; " \
 "{ printf %%s \"$W\" && cat \"$O/$1.stored\"; } >\"$O/$1\" || exit 3; }" WS_BATCH_RUN

/**
 * ws_git_old_texts - Fetch the texts `r` writes back for some tracked files, in one start.
 * @rel/@n: the files, relative to the workspace, at most WS_BATCH_FILES; @got: receives them.
 * Return: 0 when git answered, else -1; a file with no text (a link, a damaged copy, one too large) is asked alone.
 */
static int ws_git_old_texts(const char *const *rel, int n, WsBatchTexts *got)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)];

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_OLD_TEXTS_LINE, q, ck_ref) != WPE_FMT_OK)
  return -1;
 return ws_git_batch(WS_GITQ_KEPT_TEXTS, cmd, WS_GIT_KIND_READ, rel, n, got, 0) == WS_GIT_YES ? 0 : -1;
}

/** The old texts fetched for the next files of a revert of all of them. */
static struct {
 WsBatchTexts got;
 const char  *path[WS_BATCH_FILES];      /* the rows' own names: the revert holds the rows */
 int          n;
} ws_restore_ahead;

/** ws_restore_ahead_drop - Free what was fetched and not used. */
static void ws_restore_ahead_drop(void)
{
 ws_batch_free(&ws_restore_ahead.got);
 ws_restore_ahead.n = 0;
}

/**
 * ws_restore_ahead_fetch - Fetch the old texts of the next files a revert of all of them puts back.
 * @c/@n: the rows; @from: the first of them.
 * Return: the first row after the ones fetched.
 *
 * What the user gets: putting two hundred files back does not start git six hundred times.
 */
static int ws_restore_ahead_fetch(const ws_change *c, int n, int from)
{
 const char *rel[WS_BATCH_FILES];
 int i, j, k = 0;

 ws_restore_ahead_drop();
 for (i = from; i < n && k < WS_BATCH_FILES; i++) {
  if (c[i].kind == WPE_CK_CREATED || c[i].kind == WPE_CK_BITS || !(rel[k] = ws_workspace_rel(c[i].path))) continue;
  for (j = 0; j < k; j++) if (strcmp(rel[j], rel[k]) == 0) break;
  if (j < k) continue;                    /* one row for each hunk of a file */
  ws_restore_ahead.path[k++] = c[i].path;
 }
 if (k > 1 && ws_git_old_texts(rel, k, &ws_restore_ahead.got) == 0) ws_restore_ahead.n = k;
 return i;
}

/** ws_restore_ahead_take - Hand over the text fetched for @path.  Return: 1 when there was one. */
static int ws_restore_ahead_take(const char *path, WsRestoredText *rt)
{
 int i;

 for (i = 0; i < ws_restore_ahead.n; i++)
  if (ws_restore_ahead.got.text[i] && strcmp(ws_restore_ahead.path[i], path) == 0) {
   memset(rt, 0, sizeof *rt);
   rt->what = WS_RTEXT_BYTES;
   rt->stored_as_is = ws_restore_ahead.got.what[i] == WS_BATCH_STORED;
   rt->text = ws_restore_ahead.got.text[i];
   rt->len = ws_restore_ahead.got.len[i];
   ws_restore_ahead.got.text[i] = NULL;
   return 1;
  }
 return 0;
}

/**
 * ws_git_restored_text - The text `r` writes back for a tracked file: the one owner of that choice.
 * @path: the file; @rel: relative to the workspace; @rt: receives the answer.
 *
 * What the user gets: whoever asks what `r` would put back (the restore itself, and the write
 * that must know if the text it replaces is the one `r` gives) gets the same bytes: a file git
 * stores through a filter comes back as git stores it, a line-end conversion is applied, a link
 * is a link and no text, and a file over WPE_AI_BEFORE_IMAGE_MAX is not given at all (FAILED:
 * `r` cannot put it back either).
 */
static void ws_git_restored_text(const char *path, const char *rel, WsRestoredText *rt)
{
 WsGitReply reply;
 memset(rt, 0, sizeof *rt);
 if (!ws_folders_stay_in_tree(path)) {
  rt->what = WS_RTEXT_REFUSED;
  return;
 }
 if (ws_restore_ahead_take(path, rt)) return;     /* a revert of many files asked git for it already */
 reply = ws_git_entry_is_link(rel);
 rt->reply = reply;
 if (ws_git_reply_is_none(reply)) {
  rt->what = WS_RTEXT_UNASKED;
  return;
 }
 if (reply == WS_GIT_YES) {
  rt->what = WS_RTEXT_LINK;
  return;
 }
 reply = ws_git_names_filter(rel);
 rt->reply = reply;
 if (ws_git_reply_is_none(reply)) {
  rt->what = WS_RTEXT_UNASKED;
  return;
 }
 rt->stored_as_is = reply == WS_GIT_YES;
 rt->shown = ws_git_show_checked(rel, rt->stored_as_is, &rt->text, &rt->len, rt->reason, sizeof rt->reason);
 if (rt->shown != WS_SHOW_OK)
  rt->what = WS_RTEXT_FAILED;
 else
  rt->what = WS_RTEXT_BYTES;
}

/**
 * ws_take_link_away - Take away a link that stands where a file is about to come back.
 * @f: any window of the editor; @path: the file.
 * Return: 0 when no link is there any more, -1 when it could not be taken away (said).
 *
 * What the user gets: the link goes, never what it leads to, and it goes in the folder that was opened, so
 * a link that takes the folder's name in between leads the removal nowhere.  It goes only once the text
 * that comes back is in hand.
 */
static int ws_take_link_away(FENSTER *f, const char *path)
{
 char leaf[WPE_PATH_SIZE];
 struct stat st;
 int dirfd, rc = 0;

 if (!ws_name_is_link(path)) return 0;
 if (ws_revert_folder_open(f, "restore", path, &dirfd, leaf, sizeof leaf, 0) <= 0) return -1;
 if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))
  rc = wpe_write_unlink_at(dirfd, leaf);
 if (rc != 0) ws_revert_failed(f, "restore", path, strerror(errno));
 close(dirfd);
 return rc;
}

/**
 * ws_restore_git - Put one tracked file back from git's copy of it.
 * @f: any window of the editor; @path: the file; @rel: relative to the workspace.
 *
 * A file that existed comes back from git's copy of it (git show) through
 * ws_restore_before_image, never from a checkout that would unlink it and make
 * a new file with the umask's mode.  The one exception is a link, in git's ref
 * or at the name now, which a checkout puts back (ws_revert_by_checkout).
 * Return: 0 when the file is back, -1 when it kept the change.
 */
static int ws_restore_git(FENSTER *f, const char *path, const char *rel)
{
 WsRestoredText rt;
 int rc;
 ws_git_restored_text(path, rel, &rt);
 switch (rt.what) {
 case WS_RTEXT_REFUSED:
  return ws_revert_failed(f, "restore", path, WS_FOLDER_LINK);
 case WS_RTEXT_UNASKED:
  return ws_restore_unasked(f, path, rt.reply);
 case WS_RTEXT_LINK:
  return ws_restore_link(f, path, rel);
 case WS_RTEXT_FAILED:
  return ws_revert_failed(f, "restore", path, rt.reason);
 case WS_RTEXT_BYTES:
  break;
 }
 rc = ws_take_link_away(f, path);
 if (rc == 0) rc = ws_restore_before_image(f, path, rt.text, rt.len);
 if (rc == 0 && rt.stored_as_is) ws_say_restored_raw(f, path);
 free(rt.text);
 return rc;
}

/* The words of what could not be compared, as the door's sentence gives them in its brackets. */
#define WS_DOOR_LINK_WORDS      "the checkpoint holds a link under this name"
#define WS_DOOR_OUTSIDE_WORDS   "a link leads out of the workspace"
#define WS_DOOR_SUBMODULE_WORDS "the file is inside a submodule"
#define WS_DOOR_LATE_WORDS      "the question ran past the time limit"
#define WS_DOOR_NO_TREE_WORDS   "the file is not below the workspace"

/**
 * ws_door_unanswered - Keep that git was asked about a file and gave no text to compare.
 * @real: the file; @d: the door's answer; @words: why, for the sentence the caller makes.
 */
static void ws_door_unanswered(const char *real, WpeAiDoor *d, const char *words)
{
 wpe_ckrec_then_no_text(ck_rec, real, WPE_CK_WHY_TOOL, words);
 ws_door_reason(d, words);
}

/**
 * ws_door_took_failure - Keep what a failed fetch of git's copy says about the file.
 * @real: the file; @d: the door's answer; @rt: what ws_git_restored_text gave.
 *
 * What the user gets: a file git has no copy of is said as not there when the run began; a file
 * inside a submodule is said as not compared; a file git holds over the image limit is said as
 * not copied, since `r` cannot put it back; any other failure is said as not compared with git's
 * own words.
 */
static void ws_door_took_failure(const char *real, WpeAiDoor *d, const WsRestoredText *rt)
{
 if (rt->shown == WS_SHOW_NO_PATH) {
  wpe_ckrec_then_no_text(ck_rec, real, WPE_CK_WHY_NONE, NULL);
  return;
 }
 if (rt->shown == WS_SHOW_TOO_BIG) {
  wpe_ckrec_then_too_large(ck_rec, real);
  d->old = WPE_CK_OLD_NO_COPY;
  ws_door_reason(d, WS_DOOR_TOO_LARGE);
  return;
 }
 if (rt->shown == WS_SHOW_IN_SUBMODULE) {
  ws_door_unanswered(real, d, WS_DOOR_SUBMODULE_WORDS);
  return;
 }
 ws_door_unanswered(real, d, rt->reason);
}

/**
 * ws_door_took_text - Keep what git gave for a file's checkpoint text, as the record's facts.
 * @real: the file; @d: the door's answer; @rt: what ws_git_restored_text gave.
 */
static void ws_door_took_text(const char *real, WpeAiDoor *d, const WsRestoredText *rt)
{
 WpeCkText t;

 switch (rt->what) {
 case WS_RTEXT_BYTES:
  ws_text_of_bytes(&t, rt->text, rt->len);
  wpe_ckrec_then_text(ck_rec, real, &t);
  return;
 case WS_RTEXT_LINK:
  ws_door_unanswered(real, d, WS_DOOR_LINK_WORDS);
  return;
 case WS_RTEXT_REFUSED:
  ws_door_unanswered(real, d, WS_DOOR_OUTSIDE_WORDS);
  return;
 case WS_RTEXT_UNASKED:
  ws_door_unanswered(real, d, ws_git_reply_words(rt->reply));
  return;
 case WS_RTEXT_FAILED:
  ws_door_took_failure(real, d, rt);
  return;
 }
}

/**
 * ws_door_ask_git - Ask git for the text `r` would write back for a file, and keep the answer in the record.
 * @real: the file about to be written; @d: the door's answer (@d->stopped is set when the user stopped it).
 *
 * What the user gets: the first write to a file git holds is compared with the very bytes `r`
 * would put back (a filtered file as git stores it, a converted file through its conversion).
 * When git is slow a box says which file is being checked and one Esc stops it: the file is then
 * not written and the run stops.  A git that runs past the tool limit, or that cannot answer,
 * leaves the file compared as "not checked", which keeps a copy.
 */
static void ws_door_ask_git(const char *real, WpeAiDoor *d)
{
 WpeAiWaitScope scope;
 WsRestoredText rt;
 const char *rel = ws_workspace_rel(real);
 int how;

 if (!rel) {
  ws_door_unanswered(real, d, WS_DOOR_NO_TREE_WORDS);
  return;
 }
 WPE_FMT_SHOWN(ws_door_words_text, "checking %s against the checkpoint", rel);
 wpe_ai_wait_scope_enter(&scope, &ws_words_door, 0);
 ws_git_restored_text(real, rel, &rt);
 how = wpe_ai_wait_scope_leave(&scope);
 if (how == WPE_AI_WAIT_STOPPED || how == WPE_AI_WAIT_ENDING)
  d->stopped = 1;
 else if (how == WPE_AI_WAIT_LATE)
  ws_door_unanswered(real, d, WS_DOOR_LATE_WORDS);
 else
  ws_door_took_text(real, d, &rt);
 free(rt.text);
}

/**
 * ws_revert_git - Put one git-mode file back, or take away one the run created.
 * @f: any window of the editor; @path: the file; @take_away: the record says
 * the run created it.
 *
 * A path in the run's .bak list never gets here (ws_revert_path skips it).
 * Return: 0 when the file is back, -1 when it kept the change.
 */
static int ws_revert_git(FENSTER *f, const char *path, int take_away)
{
 const char *what = take_away ? "remove" : "restore";
 const char *rel = ws_workspace_rel(path);
 if (!rel) return ws_revert_failed(f, what, path, WS_OUTSIDE_WORKSPACE);
 if (ws_revert_root_refused(f, what, path) != 0) return -1;
 if (take_away) return ws_take_away_git(f, path, rel);
 return ws_restore_git(f, path, rel);
}

/**
 * ws_copy_number - The number of the checkpoint's copy of a file that r may put back.
 * @path: the file; @image: receives the number.
 * Return: 1 when there is one: the record says it, or the list of a review kept from an earlier start.
 */
static int ws_copy_number(const char *path, int *image)
{
 const WpeKeptFile *k;

 if (ck_mode != WS_CK_KEPT) return wpe_ckrec_may_restore(ck_rec, path, image);
 k = wpe_kept_find(&ck_kept, path);
 if (!k || k->image == WPE_KEPT_NO_IMAGE) return 0;
 *image = k->image;
 return 1;
}

/** ws_copy_is_target - Is the kept copy of this name where a link led, and not a file's text?  Only a review of an earlier start has such. */
static int ws_copy_is_target(const char *path)
{
 const WpeKeptFile *had = ck_mode == WS_CK_KEPT ? wpe_kept_find(&ck_kept, path) : NULL;

 return had && had->was_link;
}

/**
 * ws_restore_snapshot - Put the checkpoint's copy of one file back.
 * @f: any window of the editor; @path: the file.
 *
 * The before image is the copy the checkpoint made; it goes back through
 * ws_restore_before_image whole, a NUL byte included.
 * Return: 0 when the file is back, -1 when it kept the change.
 */
static int ws_restore_snapshot(FENSTER *f, const char *path)
{
 char snap[WPE_PATH_SIZE], *text;
 WpeReadOutcome ro;
 size_t len;
 int image, rc;
 if (!ws_copy_number(path, &image)) return ws_revert_failed(f, "restore", path, WS_NO_BEFORE_IMAGE);
 if (ws_snapshot_path(snap, sizeof snap, image) != 0) return ws_revert_failed(f, "restore", path, WS_NO_BEFORE_IMAGE);
 text = ws_read_before_image(snap, &len, &ro);
 if (!text) return ws_revert_failed(f, "restore", path, WS_NO_BEFORE_IMAGE);
 if (ws_copy_is_target(path)) rc = ws_put_link(f, path, text);
 else {
  rc = ws_take_link_away(f, path);
  if (rc == 0) rc = ws_restore_before_image(f, path, text, len);
 }
 free(text);
 return rc;
}

/* ---- what r takes away goes to the wastebasket ---------------------------
   A new file can be one of his that a command moved in from another disk: nothing tells it from the run's.  So a file
   r takes away goes where he looks for a file that is gone, into one folder for each review (wpe_fileop_heap_take).  A
   text the assistant wrote itself does not: it is in the run's record.  When his File Manager deletes for good, r does. */
static WpeFileOpHeap ws_heap = { .fd = -1 };
static int           ws_heap_in;        /* since the last line about it: files that went in */
static int           ws_heap_his;       /* and files of his that stood in the place of an old one */
#define WS_HEAP_NAMES 5                 /* so many of them are named: an unpacked archive can have thousands */
static char         *ws_heap_his_name[WS_HEAP_NAMES];
static WsHis         ws_heap_his_last;  /* what was known of the last one */
static int           ws_heap_deleted;   /* and files that were deleted for good */
static int           ws_heap_took;      /* the file r is at went in */
static int           ws_heap_was_cut;   /* the review is of an earlier start, and that editor ended in the middle of its r */
static int           ws_heap_stopped;   /* Esc ended the copy of the file r is at: it is where it was, as if r had not come to it */
#define WS_HEAP_LEAF "basket"            /* the folder's name, in the checkpoint's folder, for an editor that is killed */
#define WS_HAND_LEAF "hand"              /* the file r is writing now, by its name below the workspace; the same folder */
#define WS_HAND_NONE "/"                 /* the record says: no file is half written */
#define WS_HAND_HALF "//\n"             /* and after that, before each half written file: its kind, digest, ':', its name */
static char ws_hand_cut[WPE_PATH_SIZE];  /* the file the killed editor's r was writing, "" when none */
static int  ws_hand_known;               /* that editor kept the record; one of an earlier version did not */
static int  ws_hand_lost;                /* of an earlier start, and its record does not say: gone, torn, or naming no file of the review */
static int  ws_hand_torn;                /* a file may be half written that no record can name: none is written again */
static int  ws_revert_bad;               /* the files the last r was asked to put back and could not */

/* A way back, and the revert after it, write one text over another.  Before the first byte both are on disk: the list of
   his texts is the kept one, as of a review that waits, and the assistant's are in a second list beside it. */
#define WS_OTHER_LEAF "other-way"
static WpeKeptList ws_stands;            /* what stood there when the way back began, for the list that takes the place */
static WpeKeptList ws_other;             /* the assistant's texts of the way back that was taken last */

/** ws_hand_record - The record: the file in hand, then each half written one.  Malloc'd, NULL out of memory. */
static char *ws_hand_record(const char *rel)
{
 char *text = wpe_fmt_dup("%s", rel), *longer;
 int i;

 for (i = 0; text && i < ws_half_n; i++) {
  longer = wpe_fmt_dup("%s%s%c%s:%s", text, WS_HAND_HALF, 'A' + (int)ws_half[i].what, ws_half[i].sha, ws_half[i].rel);
  free(text);
  text = longer;
 }
 return text;
}

/** ws_hand_record_read - Take over the half written files of a record.  @more: what follows the file in hand, cut here. */
static void ws_hand_record_read(char *more)
{
 while (more) {
  char *next = strstr(more, WS_HAND_HALF), *colon;

  if (next) {
   *next = '\0';
   next += strlen(WS_HAND_HALF);
  }
  colon = *more ? strchr(more + 1, ':') : NULL;
  if (colon) {
   *colon = '\0';
   if (ws_half_find(colon + 1) < 0) ws_half_set(colon + 1, (WsIdKind)(*more - 'A'), more + 1);
  }
  more = next;
 }
}

/**
 * ws_hand_say - Write down which file r writes now, or WS_HAND_NONE once its old text is whole.  No record stays rather
 * than an old one, and none while another file may be half written that it cannot name: a record that names one file
 * settles the others.
 */
static void ws_hand_say(const char *rel)
{
 char at[WPE_PATH_SIZE], *text;
 int failed;

 if (!rel || ws_open_path(WS_HAND_LEAF, at, sizeof at) != 0) return;
 text = ws_hand_torn ? NULL : ws_hand_record(rel);
 failed = !text || (ws_half_n ? wpe_journal_write_whole(at, text, strlen(text))
                              : wpe_journal_write_unflushed(at, text, strlen(text))) != 0;
 free(text);
 if (!failed) return;
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_HAND_LEAF);
 wpe_ai_trace("revert in hand: not written down %s", rel);
}

static int ws_kept_may_be_half(const WpeKeptFile *k);
static void ws_other_read(void);

/** ws_hand_settle - The review of an earlier start is opened: which file was that editor's revert writing? */
static void ws_hand_settle(void)
{
 char at[WPE_PATH_SIZE], *text = NULL, *more;
 const WpeKeptFile *k;
 const char *why;
 size_t len;

 if (ck_mode != WS_CK_KEPT || ck_back_way) return;
 ws_other_read();
 ws_hand_lost = 1;
 if (ws_open_path(WS_HAND_LEAF, at, sizeof at) == 0 && wpe_journal_read(at, &text, &len, &why) == 0) {
  ws_hand_known = 1;
  if ((more = strstr(text, WS_HAND_HALF))) {
   *more = '\0';
   ws_hand_record_read(more + strlen(WS_HAND_HALF));
  }
  ws_hand_lost =strcmp(text, WS_HAND_NONE) != 0 && (wpe_path_join(at, sizeof at, ck_dir, text) != 0 || !wpe_kept_find(&ck_kept, at));
  if (strcmp(text, WS_HAND_NONE) == 0 || wpe_path_copy(ws_hand_cut, sizeof ws_hand_cut, text) != 0)
   WPE_FMT_SHOWN(ws_hand_cut, "%s", "");
  free(text);
 }
 if (ws_hand_lost && ws_review_unsettled(NULL) > 0) ws_hand_torn = 1;
 /* The file that editor was killed at is held with the others: the record names the next one r writes. */
 if (ws_hand_cut[0] && wpe_path_join(at, sizeof at, ck_dir, ws_hand_cut) == 0 && (k = wpe_kept_find(&ck_kept, at)) &&
     ws_kept_may_be_half(k)) ws_half_note(k->path);
}

/** ws_basket_wanted - Does he want what is removed in the wastebasket?  Options > File Manager says it. */
static int ws_basket_wanted(void)
{
 return WpeEditor == NULL || (WpeEditor->flopt & FM_REMOVE_INTO_WB) != 0;
}

/** ws_heap_ready - Have this review's folder in the wastebasket, and its name written down before a file goes in.  Return: 0, or -1 (said). */
static int ws_heap_ready(FENSTER *f, const char *path)
{
 WpeFileOpOutcome o;
 char at[WPE_PATH_SIZE];
 const char *slash = strrchr(ck_dir, '/');

 wpe_fileop_heap_forget_gone(&ws_heap);      /* he may have emptied the wastebasket since */
 if (ws_heap.fd >= 0) return 0;
 if (wpe_fileop_heap_make(&ws_heap, slash && slash[1] ? slash + 1 : "home", &o) != 0)
  return ws_revert_failed(f, "move to the wastebasket", path, strerror(o.err ? o.err : EIO));
 ws_name_wastebasket();                    /* it may be new, and the project may be the home */
 if (ws_open_path(WS_HEAP_LEAF, at, sizeof at) == 0 && wpe_journal_write_whole(at, ws_heap.name, strlen(ws_heap.name)) != 0)
  wpe_ai_trace("revert basket: not written down %s", ws_heap.name);
 wpe_ai_trace("revert basket %s", ws_heap.path);
 return 0;
}

/** ws_heap_refused - Say why a file did not go into the wastebasket: it stays.  Return: -1. */
static int ws_heap_refused(FENSTER *f, const char *path, const WpeFileOpOutcome *o)
{
 if (o->step == WPE_FILEOP_STEP_CHANGED && o->dst[0])
  return ws_revert_failed(f, "tell whose the file is that took the name of", path, ws_heap.name);
 if (o->step == WPE_FILEOP_STEP_CHANGED) return ws_revert_left_since(f, path);
 ws_heap_stopped = o->step == WPE_FILEOP_STEP_STOPPED;
 if (ws_heap_stopped) return ws_revert_failed(f, "move to the wastebasket", path, "stopped");
 if (o->err == EFBIG) {
  char why[120];

  WPE_FMT_SHOWN(why, "that is another disk, and r copies at most %lld MB a file and %lld MB in all",
                WPE_FILEOP_HEAP_FILE_MAX >> 20, WPE_FILEOP_HEAP_ALL_MAX >> 20);
  return ws_revert_failed(f, "move to the wastebasket", path, why);
 }
 return ws_revert_failed(f, "move to the wastebasket", path, strerror(o->err ? o->err : EIO));
}

/**
 * ws_heap_has_it_already - Does the wastebasket hold these very bytes under the name the file would take there?
 *
 * So it is after a revert that was killed between its copy and its removal, and when the user reverts again after a
 * way back that wrote his text anew: there is one copy of it already, and the file can go.
 */
static int ws_heap_has_it_already(const char *path, const char *rel)
{
 char held[WPE_PATH_SIZE];
 WsIdent here, there;
 size_t size, held_size;

 if (!rel || wpe_path_join(held, sizeof held, ws_heap.path, rel) != 0) return 0;
 ws_ident_take(path, &here, &size);
 ws_ident_take(held, &there, &held_size);
 return here.what == WS_ID_FILE && there.what == WS_ID_FILE && size == held_size && strcmp(here.sha, there.sha) == 0;
}

/**
 * ws_take_judged - Take away the file r has judged, through the folder it holds open.
 * @f: any window of the editor; @path: the file; @dirfd/@leaf: where it is; @judged: the look it was judged by;
 * @own_text: its text is the assistant's own, or is held elsewhere: the wastebasket does not need it;
 * WS_TAKE_TO_BASKET: into the wastebasket whatever his File Manager does.
 * Return: 0 when it is gone from its place, -1 when it stays (said).
 */
#define WS_TAKE_TO_BASKET (-1)
static int ws_take_judged(FENSTER *f, const char *path, int dirfd, const char *leaf, const WpeSeen *judged, int own_text)
{
 const char *rel = ws_workspace_rel(path);
 WpeFileOpOutcome o;

 ws_heap_took = 0;
 if (own_text != WS_TAKE_TO_BASKET && (own_text || !ws_basket_wanted())) {
  if (wpe_write_unlink_at(dirfd, leaf) != 0) return ws_revert_failed(f, "remove", path, strerror(errno));
  if (!own_text) ws_heap_deleted++;
  return 0;
 }
 if (ws_heap_ready(f, path) != 0) return -1;
 if (ws_heap_has_it_already(path, rel)) {      /* the killed revert had copied it over and not yet taken it away */
  WpeSeen again;      /* reading the copy takes time, and he may have saved meanwhile: looked at again right before */

  wpe_ai_mock_hold("basket-compared");
  if (wpe_seen_look_at(dirfd, leaf, 0, &again) != 0 || wpe_seen_judge_untouched(judged, &again) != WPE_SEEN_SAME)
   return ws_revert_left_since(f, path);
  if (wpe_write_unlink_at(dirfd, leaf) != 0) return ws_revert_failed(f, "remove", path, strerror(errno));
 } else if (wpe_fileop_heap_take(&ws_heap, dirfd, leaf, rel ? rel : leaf, judged, &o) != 0) return ws_heap_refused(f, path, &o);
 ws_heap_in++;
 ws_heap_took = 1;
 return 0;
}

/**
 * ws_heap_give_back - The way back: take a file out of the wastebasket again.
 * Return: 1 when it is back; 0 when it is not there as r left it, and its copy has to do; -1 when Esc stopped it (said).
 */
static int ws_heap_give_back(FENSTER *f, const char *path)
{
 const char *rel = ws_workspace_rel(path);
 WpeFileOpOutcome o;
 char leaf[WPE_PATH_SIZE];
 int dirfd, rc;

 if (ws_heap.fd < 0 || !rel || ws_revert_folder_open(f, "restore", path, &dirfd, leaf, sizeof leaf, 1) <= 0) return 0;
 rc = wpe_fileop_heap_give(&ws_heap, rel, dirfd, leaf, &o);
 close(dirfd);
 ws_heap_stopped = rc != 0 && o.step == WPE_FILEOP_STEP_STOPPED;
 if (rc != 0) return ws_heap_stopped ? ws_revert_failed(f, "restore", path, "stopped") : 0;
 if (ws_heap.files <= 0) wpe_fileop_heap_close(&ws_heap);
 wpe_ai_trace("revert basket gave back %s", path);
 return 1;
}

/** ws_heap_his_drop - Forget the name of the @i-th file of his. */
static void ws_heap_his_drop(int i)
{
 if (i < 0 || i >= WS_HEAP_NAMES) return;
 free(ws_heap_his_name[i]);
 ws_heap_his_name[i] = NULL;
}

/** ws_heap_his_add - One more file that may be his went into the wastebasket. */
static void ws_heap_his_add(const char *path, WsHis whose)
{
 ws_heap_his_drop(ws_heap_his);
 if (ws_heap_his < WS_HEAP_NAMES) ws_heap_his_name[ws_heap_his] = ws_strdup(path);
 ws_heap_his++;
 ws_heap_his_last = whose;
}

/** ws_heap_say_his - One line in the pane for all files that may be his: the first few by name, and where they are. */
static void ws_heap_say_his(FENSTER *f)
{
 int i, one = ws_heap_his == 1;
 WpeFmtText t;
 char *line;

 wpe_fmt_begin_heap(&t);
 for (i = 0; i < ws_heap_his && i < WS_HEAP_NAMES; i++) wpe_fmt_add(&t, "%s%s", i > 0 ? ", " : "", ws_heap_his_name[i] ? ws_heap_his_name[i] : "a file");
 if (ws_heap_his > WS_HEAP_NAMES) wpe_fmt_add(&t, " and %d more", ws_heap_his - WS_HEAP_NAMES);
 if (one) wpe_fmt_add(&t, " had a date from before the run, which had put it in the place of the file that is back now.  It is");
 else     wpe_fmt_add(&t, " had dates from before the run, which had put them in the place of the files that are back now.  They are");
 wpe_fmt_add(&t, " in the wastebasket, in %s.", ws_heap.name);
 line = wpe_fmt_end_heap(&t, NULL);
 if (line) wpe_ai_pane_error(f, line);
 free(line);
 for (i = 0; i < WS_HEAP_NAMES; i++) ws_heap_his_drop(i);
}

/** ws_heap_say - The rows after r: where the new files are that it took away.  Short ones, whole in a narrow Messages. */
static void ws_heap_say(FENSTER *f)
{
 char line[WPE_NAME_SIZE + 120];

 if (ws_heap_his > 0 && ws_heap.fd >= 0) ws_heap_say_his(f);
 if (ws_heap_in + ws_heap_his > 0 && ws_heap.fd >= 0) {
  if (ws_heap_in > 0) {
   WPE_FMT_SHOWN(line, "[AI] %d new file%s in the wastebasket", ws_heap_in, ws_heap_in == 1 ? "" : "s");
   wpe_ai_message(line, f);
  }
  if (ws_heap_his > 0) {
   WPE_FMT_SHOWN(line, "[AI] %d older file%s in the wastebasket", ws_heap_his, ws_heap_his == 1 ? "" : "s");
   wpe_ai_message(line, f);
  }
  WPE_FMT_SHOWN(line, "   in %s", ws_heap.name);
  wpe_ai_message(line, f);
  if (WpeEditor && FM_EMPTIES_AT_EXIT(WpeEditor->flopt)) wpe_ai_message("   until you quit", f);
 }
 if (ws_heap.files <= 0) wpe_fileop_heap_close(&ws_heap);      /* nothing went in: no empty folder stays */
 if (ws_heap_deleted > 0) {
  WPE_FMT_SHOWN(line, "[AI] %d new file%s deleted for good", ws_heap_deleted, ws_heap_deleted == 1 ? "" : "s");
  wpe_ai_message(line, f);
  wpe_ai_message("   as Options > File Manager says", f);
 }
 wpe_ai_trace("revert basket files=%d his=%d deleted=%d", ws_heap_in, ws_heap_his, ws_heap_deleted);
 ws_heap_in = ws_heap_his = ws_heap_deleted = 0;
}

/** ws_heap_settle - The review of an earlier start is opened: did that editor's revert put files into the wastebasket? */
static void ws_heap_settle(FENSTER *f)
{
 char at[WPE_PATH_SIZE], line[WPE_NAME_SIZE + 120], *text = NULL;
 WpeFileOpOutcome o;
 const char *why;
 size_t len;

 if (ck_mode != WS_CK_KEPT || ck_back_way || ws_heap.fd >= 0 || ws_open_path(WS_HEAP_LEAF, at, sizeof at) != 0 ||
     wpe_journal_read(at, &text, &len, &why) != 0) return;
 ws_heap_was_cut = 1;
 if (wpe_fileop_heap_open(&ws_heap, text, &o) == 0) {
  ws_heap.files = 1;                       /* so many that it is never taken for an empty one */
  wpe_ai_message("[AI] an earlier revert was cut off", f);
  wpe_ai_message("   what it took: in the wastebasket", f);
  WPE_FMT_SHOWN(line, "   in %s", ws_heap.name);
  wpe_ai_message(line, f);
 }
 free(text);
}

/**
 * ws_take_away_snapshot - Take away one file the record proves the run made.
 * @f: any window of the editor; @path: the file.
 * Return: 0 when the file is gone, -1 when it kept the change.
 */
static int ws_take_away_snapshot(FENSTER *f, const char *path)
{
 WpeCkVerdict v;
 WsIdent now;
 WpeSeen judged;
 char leaf[WPE_PATH_SIZE];
 size_t size;
 int dirfd, opened, rc;

 opened = ws_revert_folder_open(f, "remove", path, &dirfd, leaf, sizeof leaf, 0);
 if (opened < 0) return -1;
 if (!opened && ws_revert_outside_open(f, "remove", path, &dirfd, leaf, sizeof leaf) != 0) return -1;
 ws_ident_take(path, &now, &size);
 if (wpe_seen_look_at(dirfd, leaf, 0, &judged) != 0 || !wpe_ckrec_may_remove_at(ck_rec, path, dirfd, leaf, &v)) {
  close(dirfd);
  return ws_revert_failed(f, "remove", path, WS_NOT_RUN_CREATED);
 }
 rc = ws_take_judged(f, path, dirfd, leaf, &judged, wpe_ckrec_is_linked_in(ck_rec, path) ||
                     (now.what == WS_ID_FILE && ws_ident_look_same(&now, &judged) && wpe_ckrec_is_wrote(ck_rec, path, now.sha)));
 close(dirfd);
 if (rc == 0) {
  wpe_ckrec_name_taken(ck_rec, &judged, ws_heap_took);
  if (wpe_seen_nlink(&judged) > 1) wpe_ai_mock_hold("name-taken");
 }
 return rc;
}

/**
 * ws_revert_snapshot - Put one snapshot-mode file back, or take away one the run created.
 * @f: any window of the editor; @path: the file; @take_away: the record says
 * the run created it.
 * Return: 0 when the file is back, -1 when it kept the change.
 */
static int ws_revert_snapshot(FENSTER *f, const char *path, int take_away)
{
 if (ws_revert_root_refused(f, take_away ? "remove" : "restore", path) != 0) return -1;
 if (take_away) return ws_take_away_snapshot(f, path);
 return ws_restore_snapshot(f, path);
}

/**
 * ws_revert_image - Put back the checkpoint's own copy of a file, whatever kind of checkpoint it is.
 * @f: any window of the editor; @path: the file.
 * Return: 0 when the file is back, -1 when it kept the change.
 *
 * What the user gets: an untracked or ignored file of theirs, or a file outside the workspace,
 * that the assistant overwrote after the checkpoint copied it, comes back as it was in a git
 * checkpoint as in a snapshot; git is asked only for the files it tracks.
 */
static int ws_revert_image(FENSTER *f, const char *path)
{
 if (ws_revert_root_refused(f, "restore", path) != 0) return -1;
 return ws_restore_snapshot(f, path);
}

/** ws_record_has_link - Did this run's own checkpoint read a link at this name?  A review of an earlier start has the copy instead. */
static int ws_record_has_link(const char *path)
{
 return ck_mode != WS_CK_KEPT && wpe_ckrec_link_then(ck_rec, path) != NULL;
}

/** ws_revert_link - Make the link again that was at this name when the run began, as the checkpoint read it.  Return: 0, or -1 (said). */
static int ws_revert_link(FENSTER *f, const char *path)
{
 if (ws_revert_root_refused(f, "restore", path) != 0) return -1;
 return ws_put_link(f, path, wpe_ckrec_link_then(ck_rec, path));
}

/* ---- a review kept for the next start -----------------------------------------------------
   A review he has not answered is kept in the checkpoint's folder (we_ai_kept.h): the old
   texts, and a list that says what the run did to each file and what it left there.  The next
   start in the same workspace builds the review from it alone (WS_CK_KEPT): no git is asked for
   a text, and a file that is not as the run left it is said and left alone. */

/** Room for the name of a copy in the folder. */
#define WS_KEPT_LEAF_MAX 24
/* The old texts git holds are fetched many at a time, in one start of the sandbox.  When the review begins to
   wait, this many starts are made at once, so the review of a run that changed hundreds of files is not held up;
   the turns of the key loop after it copy the rest (ws_kept_rest_turn), and so does the quit. */
#define WS_KEPT_SOON_STARTS 2
/** How a look is made, and what it keeps for the next start. */
enum { WS_LOOK_ONLY, WS_LOOK_KEEP_SOON, WS_LOOK_KEEP_ALL };
/** Said by a revert of a file the kept list names beyond the workspace: r writes only below it. */
#define WS_KEPT_OUTSIDE     "it is outside the workspace, where a review of an earlier start writes nothing"

/** How a file of the kept list stands now. */
typedef enum {
 WS_KEPT_AS_LEFT,     /* as the run left it: r may put the old one back */
 WS_KEPT_BACK,        /* it is as it was before the run: nothing to show */
 WS_KEPT_SINCE,       /* it was changed since */
 WS_KEPT_ASKS,        /* as the next editor found it after a run that was cut off, by the run or by him: f asks */
 WS_KEPT_NO_COPY      /* the run changed it and no copy of the old text exists, or the copy was damaged */
} WsKeptNow;

/** ws_kept_of_real - The entry of the kept list for a file by its real name, NULL when there is none. */
static const WpeKeptFile *ws_kept_of_real(const char *real)
{
 const char *rel = ws_path_under_root(real, ck_rdir);
 int i;

 for (i = 0; i < ck_kept.n; i++)
  if (strcmp(ws_path_under_root(ck_kept.file[i].path, ck_dir), rel) == 0) return &ck_kept.file[i];
 return NULL;
}

/** ws_kept_mode - The permission bits the kept list gives a file (as ws_mode_recorded). */
static mode_t ws_kept_mode(const char *real)
{
 const WpeKeptFile *k = ws_kept_of_real(real);

 return k && k->mode != WPE_KEPT_NO_MODE ? (mode_t)k->mode : WPE_WRITE_NO_RECORDED_MODE;
}

/** ws_kept_is_the_copy - Has the file with this identity the text of the entry's old copy? */
static int ws_kept_is_the_copy(const WpeKeptFile *k, const WsIdent *now)
{
 return now->what == (k->was_link ? WS_ID_LINK : WS_ID_FILE) && k->copy[0] && strcmp(k->copy, now->sha) == 0;
}

/** ws_kept_copy_digest - Read the digest of copy number @image in the folder.  Return: 0, or -1 when it is no file. */
static int ws_kept_copy_digest(int image, char out[WPE_KEPT_HEX])
{
 char copy[WPE_PATH_SIZE];
 const char *digest = "";
 WsIdent id;
 size_t size;

 if (ws_snapshot_path(copy, sizeof copy, image) == 0) {
  ws_ident_take(copy, &id, &size);
  if (id.what == WS_ID_FILE) digest = id.sha;
 }
 (void)wpe_fmt_shown(out, WPE_KEPT_HEX, "%s", digest);
 return *digest ? 0 : -1;
}

/** ws_kept_copy_is_whole - Is the entry's copy the text that was put there? */
static int ws_kept_copy_is_whole(const WpeKeptFile *k)
{
 char now[WPE_KEPT_HEX];

 return ws_kept_copy_digest(k->image, now) == 0 && strcmp(now, k->copy) == 0;
}

/** ws_is_still_unreadable - Was a file left unreadable, and has it those bits still?  Then nobody has written to it since, as far as can be told. */
static int ws_is_still_unreadable(const WpeKeptFile *k)
{
 WpeSeen look;
 mode_t now;

 return !k->after[0] && k->left != WPE_KEPT_NO_MODE && ws_bits_forbid_reading(k->path) && ws_bits_now(k->path, &now, &look) && (long)now == k->left;
}

/** ws_kept_was_in_hand - Was the killed revert at this file?  Without a record, only a file of his that r moves away can be told. */
static int ws_kept_was_in_hand(const WpeKeptFile *k)
{
 const char *rel = ws_workspace_rel(k->path);

 if (ws_hand_known) return rel && strcmp(rel, ws_hand_cut) == 0;
 return k->his_over && ws_heap_was_cut;
}

/** ws_copy_begins_so - Is this file, @size bytes, the beginning of @k's stored text? */
static int ws_copy_begins_so(const WpeKeptFile *k, const WsIdent *now, size_t size)
{
 char snap[WPE_PATH_SIZE], *old;
 WpeReadOutcome ro;
 WpeCkText begins;
 size_t len;
 int same;

 if (ws_snapshot_path(snap, sizeof snap, k->image) != 0 || !(old = ws_read_before_image(snap, &len, &ro))) return 0;
 memset(&begins, 0, sizeof begins);
 if (size < len) ws_text_of_bytes(&begins, old, size);
 same = begins.known && strcmp(begins.hex, now->sha) == 0;
 if (!same && size > 0 && size < len) {      /* cut in a line that a Save has ended since */
  old[size - 1] = '\n';
  ws_text_of_bytes(&begins, old, size);
  same = begins.known && strcmp(begins.hex, now->sha) == 0;
 }
 free(old);
 return same;
}

/**
 * ws_kept_is_begun - Does the name stand as a revert that was cut off leaves it: free, empty, or the beginning of the
 * text it wrote?  In a way back that was cut off this is the text of the other side.
 */
static int ws_kept_is_begun(const WpeKeptFile *k, const WsIdent *now, size_t size)
{
 const WpeKeptFile *other = wpe_kept_find(&ws_other, k->path);

 if (now->what == WS_ID_GONE) return k->what == WPE_KEPT_CHANGED;      /* a file the run removed is gone as it was left */
 if (now->what != WS_ID_FILE) return 0;
 if (k->after[0] && strcmp(now->sha, k->after) == 0) return 0;      /* whole, as the run left it: a short text of its own */
 return (!k->was_link && ws_copy_begins_so(k, now, size)) || (other && !other->was_link && ws_copy_begins_so(other, now, size));
}

/**
 * ws_kept_is_half_done - Was the editor killed while r was putting this file back?
 *
 * What the user gets: r goes on with that file and with no other.  Taken for a change of his own it would be left,
 * and the old text would go with the checkpoint.  A file r had finished, and he cut short since, is his.
 */
static int ws_kept_is_half_done(const WpeKeptFile *k, const WsIdent *now, size_t size)
{
 return ws_kept_was_in_hand(k) && ws_kept_is_begun(k, now, size);
}

/**
 * ws_kept_judge - How a file of the kept list stands now, by its bytes.
 * @k: the entry; @now: receives the identity the answer was made from.
 *
 * What the user gets: whatever he did to a file after the run is his, so only a file that is
 * still byte for byte what the run left is offered to r.
 */
static WsKeptNow ws_kept_judge(const WpeKeptFile *k, WsIdent *now)
{
 size_t size;
 int as_left, half;

 ws_ident_take(k->path, now, &size);
 half = ws_half_is(k->path);
 as_left = (now->what == (k->link ? WS_ID_LINK : WS_ID_FILE) && k->after[0] && strcmp(now->sha, k->after) == 0) ||
           ws_is_still_unreadable(k);
 switch (k->what) {
 case WPE_KEPT_MADE:
  if (now->what == WS_ID_GONE) return WS_KEPT_BACK;
  break;
 case WPE_KEPT_REMOVED:
  as_left = now->what == WS_ID_GONE || ws_kept_is_half_done(k, now, size);
  break;
 case WPE_KEPT_CHANGED:
  as_left |= ws_kept_is_half_done(k, now, size);
  break;
 case WPE_KEPT_ALONE:
  return WS_KEPT_NO_COPY;
 case WPE_KEPT_BITS:
  return WS_KEPT_BACK;               /* its text is no matter: the row about the bits is made by ws_rows_of_kept_bits */
 }
 as_left |= half && k->what != WPE_KEPT_MADE;
 if (as_left && k->what != WPE_KEPT_MADE && !k->in_basket && !ws_kept_copy_is_whole(k)) return WS_KEPT_NO_COPY;
 if (as_left) return k->asks && !half ? WS_KEPT_ASKS : WS_KEPT_AS_LEFT;
 if (k->what != WPE_KEPT_MADE && ws_kept_is_the_copy(k, now)) return WS_KEPT_BACK;
 /* A record that is torn or missing cannot say which file a killed r was writing: f offers the old text of each that may be it. */
 if (k->what != WPE_KEPT_MADE && ws_hand_lost && ws_kept_is_begun(k, now, size)) return ws_kept_copy_is_whole(k) ? WS_KEPT_ASKS : WS_KEPT_NO_COPY;
 return WS_KEPT_SINCE;
}

/** ws_kept_kind - The review's word for a file of the kept list. */
static WpeCkVerdictKind ws_kept_kind(const WpeKeptFile *k, WsKeptNow stands, const WsIdent *now)
{
 if (stands == WS_KEPT_SINCE) return WPE_CK_CHANGED_SINCE;
 if (stands == WS_KEPT_ASKS) return now->what == WS_ID_GONE ? WPE_CK_MISSING : WPE_CK_DOUBT;
 if (stands == WS_KEPT_NO_COPY)
  return now->what == WS_ID_GONE ? WPE_CK_REMOVED_NO_COPY : WPE_CK_CHANGED_NO_COPY;
 if (k->what == WPE_KEPT_MADE) return WPE_CK_CREATED;
 if (now->what == WS_ID_GONE) return WPE_CK_REMOVED;      /* by the run, or by an r that was cut off */
 return k->what == WPE_KEPT_REMOVED ? WPE_CK_REMOVED : WPE_CK_STAYED;
}

/**
 * ws_unread_is_written_since - The same of a file nobody could read when the run ended: there is no text to compare.
 * Its look tells, when one was taken: with another one somebody wrote to the file or changed its bits.
 */
static int ws_unread_is_written_since(const char *path)
{
 WpeSeen look;

 return ws_left_folder(path) && wpe_seen_look_name(path, 0, &look) == 0 && !ws_folder_is_as_left(path, &look);
}

/**
 * ws_is_written_since - Did somebody write this file after the run had ended, in this session?
 * @path: a file as the review names it.
 *
 * What the user gets: another program of his, or he himself, may write to a file while its review waits or is
 * open.  The list made when the run ended says how the run left each file, so what was written later is never
 * taken for the run's work: the review names the file and r leaves it.  Meant is a file with bytes to lose, or
 * a link he put there; a name that is gone comes back.  Whether the old text was copied already does not matter.
 * While no list is current (a run works, or hooks' fixes were applied) nobody can tell, and the answer is no.
 * Return: 1 when it was, else 0.
 */
static int ws_is_written_since(const char *path)
{
 const WpeKeptFile *k;
 WsIdent now;
 size_t size;

 if (!ck_kept_current || ck_mode == WS_CK_KEPT || ws_half_is(path)) return 0;      /* half: the failed r wrote it */
 k = wpe_kept_find(&ck_kept, path);
 if (k && !k->gone && !k->link && !k->after[0]) return ws_unread_is_written_since(path);
 ws_ident_take(path, &now, &size);
 if (now.what != WS_ID_FILE && now.what != WS_ID_LINK) return 0;
 if (!k) return !ws_is_just_opened(path);                         /* the run had not touched it, or nobody could see that */
 if (k->gone) return !ws_kept_is_the_copy(k, &now);               /* the run had removed it */
 if (ws_kept_is_the_copy(k, &now)) return 0;
 if (k->link) return now.what == WS_ID_FILE || (k->after[0] && strcmp(now.sha, k->after) != 0);      /* the run left a link: a file is there now, or a link of his */
 if (now.what == WS_ID_LINK) return 1;
 return strcmp(now.sha, k->after) != 0 && !ws_kept_is_the_copy(k, &now);
}

/** ws_rows_of_kept_edit - A row per hunk of a file that is as the run left it; one row that says so when a text cannot be read. */
static void ws_rows_of_kept_edit(ws_change **c, int *n, int *cap, const WpeKeptFile *k)
{
 char copy[WPE_PATH_SIZE], *old = NULL, *now;
 WpeCkVerdict lost = wpe_ckrec_verdict_kept(WPE_CK_CHANGED_NO_COPY, k->path, k->image);
 WpeReadOutcome ro;
 size_t len;

 now = ws_read_before_image(k->path, &len, &ro);
 if (ws_snapshot_path(copy, sizeof copy, k->image) == 0) old = ws_read_before_image(copy, &len, &ro);
 if (old && k->was_link) ws_row_of_unread_git_edit(c, n, cap, k->path, WPE_CK_ROW_LINK);
 else if (old && now && !k->link) ws_rows_of_edit(c, n, cap, k->path, old, now);
 else if (old && k->link) ws_row_of_unread_git_edit(c, n, cap, k->path, WS_CHANGED_TO_LINK);      /* a link is not read through */
 else if (old && ws_is_still_unreadable(k)) ws_row_of_unread_git_edit(c, n, cap, k->path, WS_CHANGED_UNREAD);
 else ws_rows_of_verdict(c, n, cap, &lost);
 free(old);
 free(now);
}

/** ws_rows_of_kept_bits - The row about the bits of a file of the kept list, when they are not as they were. */
static void ws_rows_of_kept_bits(ws_change **c, int *n, int *cap, const WpeKeptFile *k)
{
 WpeCkVerdict since = wpe_ckrec_verdict_kept(WPE_CK_CHANGED_SINCE, k->path, k->image);
 WpeSeen look;
 mode_t now;
 int folder;

 if (k->mode == WPE_KEPT_NO_MODE || k->left == WPE_KEPT_NO_MODE) return;
 if (k->mode == k->left) {            /* a folder the run made and closed: nobody has seen what is in it */
  if (k->what != WPE_KEPT_BITS || !ws_bits_object_now(k->path, &now, &look) || !ws_folder_is_closed(k->path)) return;
  ws_note_closed(k->path);
  ws_row_of_new_closed(c, n, cap, k->path);
  return;
 }
 if (!ws_bits_object_now(k->path, &now, &look)) return;
 folder = wpe_seen_kind(&look) == S_IFDIR;
 if (folder && !ck_back_way && ((mode_t)k->mode & ~(mode_t)k->left & (S_IRUSR | S_IXUSR))) ws_note_closed(k->path);      /* the look at the run's end saw nothing in it */
 if ((long)now == k->mode) return;
 if ((long)now != k->left) {
  if (k->what == WPE_KEPT_BITS) ws_rows_of_verdict(c, n, cap, &since);      /* else its text's row says it already */
  return;
 }
 ws_row_of_bits(c, n, cap, k->path, folder, (mode_t)k->mode, (mode_t)k->left, k->asks ? WPE_CK_BITS_DOUBT : WPE_CK_BITS);
}

/** ws_is_shut_in - Is a file of the list in a folder that is closed, so that nobody can say how it is? */
static int ws_is_shut_in(const char *path)
{
 WpeSeen look;

 return wpe_seen_look_name(path, 0, &look) != 0 && errno == EACCES;
}

/**
 * ws_collect_kept - The review's rows for a review kept from an earlier start.
 * @c/@n/@cap: the changeset being built.
 *
 * What the user gets: the review he did not answer, against the files as they are now.
 */
static void ws_collect_kept(ws_change **c, int *n, int *cap)
{
 int i;

 wpe_ckrec_now_begin(ck_rec);
 wpe_ckrec_stopped_then(ck_rec, WPE_CK_THEN, ck_dir, ck_kept.stopped[WPE_CK_THEN]);
 wpe_ckrec_stopped_then(ck_rec, WPE_CK_NOW, ck_dir, ck_kept.stopped[WPE_CK_NOW]);
 for (i = 0; i < ck_kept.n; i++) {
  const WpeKeptFile *k = &ck_kept.file[i];
  WsIdent now;
  WsKeptNow stands;
  WpeCkVerdict v;

  if (ws_is_shut_in(k->path)) continue;            /* the folder's own row says so; r opens it and looks again */
  stands = ws_kept_judge(k, &now);
  if (stands != WS_KEPT_BACK) {
   v = wpe_ckrec_verdict_kept(ws_kept_kind(k, stands, &now), k->path, k->image);
   if (v.kind == WPE_CK_STAYED) ws_rows_of_kept_edit(c, n, cap, k);
   else ws_rows_of_verdict(c, n, cap, &v);
  }
  ws_rows_of_kept_bits(c, n, cap, k);
 }
}

/**
 * ws_kept_take_away - Take away a file the run made, while it is still the one the run left.
 * @f: any window of the editor; @path: the file; @k: its entry; @judged: its identity, read just now.
 * Return: 0 when it is gone, -1 when it stays (said in the pane).
 */
static int ws_kept_take_away(FENSTER *f, const char *path, const WpeKeptFile *k, const WsIdent *judged)
{
 char leaf[WPE_PATH_SIZE];
 WpeSeen look;
 int dirfd, rc, opened = ws_revert_folder_open(f, "remove", path, &dirfd, leaf, sizeof leaf, 0);

 if (opened < 0) return -1;
 if (!opened) return ws_revert_failed(f, "remove", path, WS_OUTSIDE_WORKSPACE);
 if (wpe_seen_look_at(dirfd, leaf, 0, &look) != 0 || !ws_ident_look_same(judged, &look) ||
     (k->linked_in && wpe_seen_nlink(&look) < 2)) {      /* the other name went since: this one is the last */
  close(dirfd);
  return ws_revert_left_since(f, path);
 }
 /* The way back removes again what the run had removed and r brought back: the checkpoint's copy holds that text. */
 rc = ws_take_judged(f, path, dirfd, leaf, &look, k->own_text || k->linked_in || ck_back_way == WS_BACK_REVERTED);
 close(dirfd);
 return rc;
}

/**
 * ws_revert_kept - Put one file of a kept review back, if it is still as the run left it.
 * @f: any window of the editor; @path: the file.
 * Return: 0 when the file is back, -1 when it kept the change.
 */
static int ws_revert_kept(FENSTER *f, const char *path)
{
 const WpeKeptFile *k = wpe_kept_find(&ck_kept, path);
 WsIdent now;
 WsKeptNow stands;
 int back;

 if (!k) return ws_revert_failed(f, "restore", path, WS_NO_BEFORE_IMAGE);
 if (!ws_workspace_rel(path)) return ws_revert_failed(f, "restore", path, WS_KEPT_OUTSIDE);
 if (ws_revert_root_refused(f, "restore", path) != 0) return -1;
 stands = ws_kept_judge(k, &now);
 if (stands == WS_KEPT_BACK) return 0;
 if (stands != WS_KEPT_AS_LEFT && stands != WS_KEPT_ASKS) return ws_revert_left_since(f, path);      /* one that asks comes here by his word alone */
 if (k->what == WPE_KEPT_MADE) return ws_kept_take_away(f, path, k, &now);
 if (k->in_basket && (back = ws_heap_give_back(f, path)) != 0) return back > 0 ? 0 : -1;
 if (!ws_kept_copy_is_whole(k)) return ws_revert_failed(f, "restore", path, WS_NO_BEFORE_IMAGE);
 if (!k->his_over || now.what != WS_ID_FILE || strcmp(now.sha, k->after) != 0) return ws_restore_snapshot(f, path);      /* his file is not there, or not any more */
 back = ws_his_goes_to_basket(f, path, (WsHis)k->his_over);
 return back != 0 ? back : ws_his_came_back(f, path, ws_restore_snapshot(f, path));
}

/**
 * ws_kept_finish_half - He keeps the changes, and a revert that was killed stood in the middle of this file.
 *
 * What the user gets: never a name left empty or half written, with a text of theirs gone.  Their file comes back
 * from the wastebasket, as the run had left it; where it cannot, the old text is put back.  One line says which.
 * Return: 0 when there was nothing to finish or it is finished, -1 when it is not (said).
 */
static int ws_kept_finish_half(FENSTER *f, const WpeKeptFile *k)
{
 char line[WPE_PATH_SIZE + 80];
 const char *what = "your file is back from the wastebasket";
 WsIdent now;
 size_t size;
 int back = 0;

 if (k->what != WPE_KEPT_CHANGED && k->what != WPE_KEPT_REMOVED) return 0;
 ws_ident_take(k->path, &now, &size);
 if (ws_answered_holds(k->path) || !ws_kept_is_half_done(k, &now, size)) return 0;      /* his y holds */
 if (now.what == WS_ID_GONE) back = ws_heap_give_back(f, k->path);
 if (back < 0) return -1;
 if (back == 0) {
  what = "the old text is back";
  if (ws_restore_snapshot(f, k->path) != 0) {
   ws_half_note(k->path);
   return -1;
  }
 }
 ws_half_drop(k->path);
 WPE_FMT_SHOWN(line, "[AI] %s: %s", ws_workspace_rel(k->path), what);
 wpe_ai_message(line, f);
 return 0;
}

/**
 * ws_kept_may_be_half - May this file be what a killed revert left half written, with its old text still wanted?
 *
 * The file that revert had in hand, or any file when the record of it is gone.  A file he answered for is settled.
 * A name that is gone counts only where a revert moved a file of his away first: otherwise somebody removed it.
 */
static int ws_kept_may_be_half(const WpeKeptFile *k)
{
 WsIdent now;
 size_t size;

 if (k->what != WPE_KEPT_CHANGED && k->what != WPE_KEPT_REMOVED) return 0;
 if (ws_half_is(k->path)) return 1;
 if (!ws_hand_lost && !ws_kept_was_in_hand(k)) return 0;
 if (ws_answered_holds(k->path) || !ws_kept_copy_is_whole(k)) return 0;
 ws_ident_take(k->path, &now, &size);
 if (now.what == WS_ID_GONE && !ws_heap_was_cut && !ws_folder_is_a_link_above(k->path)) return 0;
 return ws_kept_is_begun(k, &now, size);
}

/** ws_is_owed - Is the old text of this file still owed to him, because what stands there may be half written? */
static int ws_is_owed(const char *path)
{
 const WpeKeptFile *k = ck_mode == WS_CK_KEPT ? wpe_kept_find(&ck_kept, path) : NULL;

 return ws_half_is(path) || (k && ws_kept_may_be_half(k));
}

/**
 * ws_say_half - Name in the pane a file that may be half written.
 */
static void ws_say_half(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("%s may be half written: its old text is kept, and f offers it.", ws_path_under_root(path, ck_dir));

 if (line) wpe_ai_pane_note(f, line);
 free(line);
}

/**
 * ws_review_unsettled - How many files of a review are not settled: not put back, not whole as the run left them,
 * and not answered.
 * @f: the window whose pane names each of them, or NULL to count only.
 *
 * What the user gets: while one is left the review and its old texts stay on disk, r does not end it, a does not end
 * it, and f can still offer the old text.
 */
static int ws_review_unsettled(FENSTER *f)
{
 char path[WPE_PATH_SIZE];
 int i, n = 0;

 for (i = 0; i < ws_half_n; i++) {      /* in this start and in every later one */
  if (wpe_path_join(path, sizeof path, ck_dir, ws_half[i].rel) != 0 || !ws_half_is(path)) continue;
  n++;
  if (f) ws_say_half(f, path);
 }
 for (i = 0; ck_mode == WS_CK_KEPT && !ck_back_way && i < ck_kept.n; i++) {
  const WpeKeptFile *k = &ck_kept.file[i];

  if (ws_half_is(k->path) || !ws_kept_may_be_half(k)) continue;
  n++;
  if (f) ws_say_half(f, k->path);
 }
 return n;
}

/**
 * ws_kept_finish_halves - Before the old texts go with the checkpoint: no file stays as a killed revert left it.
 * Return: how many could not be finished; the checkpoint is kept for those.
 */
static int ws_kept_finish_halves(FENSTER *f)
{
 int i, left = 0;

 for (i = 0; ck_mode == WS_CK_KEPT && (ws_heap_was_cut || ws_hand_cut[0]) && i < ck_kept.n; i++)
  if (ws_kept_finish_half(f, &ck_kept.file[i]) != 0) left++;
 return left;
}

/**
 * ws_ck_settle_kept - He keeps what was not put back: the checkpoint goes once every file is settled.
 * Return: 1 when the review is over, 0 when a file is not settled (said) and the review stays.
 */
static int ws_ck_settle_kept(FENSTER *f)
{
 if (ws_kept_finish_halves(f) + ws_review_unsettled(f) > 0) return 0;
 ws_ck_settle();
 return 1;
}

/** ws_kept_store_copy - Put an old text in the checkpoint's folder as the copy of @k's file. */
static void ws_kept_store_copy(FENSTER *f, WpeKeptFile *k, const char *text, size_t len)
{
 char leaf[WS_KEPT_LEAF_MAX];
 WpeWriteOutcome wo;
 WpeCkText digest;

 WPE_FMT_SHOWN(leaf, "%d", ck_n);
 k->lost = ws_image_store_ready(f) != 0 || ws_write_state_bytes(ck_leaf, leaf, text, len, &wo) != 0;
 if (k->lost) return;
 ws_text_of_bytes(&digest, text, len);
 WPE_FMT_SHOWN(k->copy, "%s", digest.hex);
 k->image = ck_n++;
 k->what = k->gone ? WPE_KEPT_REMOVED : WPE_KEPT_CHANGED;
}

/** ws_kept_store_link - Copy where a link led when the run began, for the next start's r.  The record knows it, so no git is asked. */
static void ws_kept_store_link(FENSTER *f, WpeKeptFile *k)
{
 const char *target = k->pending && k->was_link ? wpe_ckrec_link_then(ck_rec, k->path) : NULL;

 if (!target) return;
 k->pending = 0;
 ws_kept_store_copy(f, k, target, strlen(target));
}

/** ws_kept_store_git_link - Git gave no text for @k's file: when it holds a link there, copy where that led. */
static void ws_kept_store_git_link(FENSTER *f, WpeKeptFile *k, const char *rel)
{
 char reason[600], *target;
 size_t len;

 if (ws_git_entry_is_link(rel) != WS_GIT_YES || ws_git_show_checked(rel, 1, &target, &len, reason, sizeof reason) != 0) return;
 k->was_link = 1;
 ws_kept_store_copy(f, k, target, len);
 free(target);
}

/**
 * ws_kept_fetch_batch - Copy git's old texts of some files into the checkpoint's folder.
 * @f: any window of the editor; @file/@n: the entries, at most WS_BATCH_FILES, each inside the workspace.
 * Return: 0 when git answered (a file it gave no text for stays WPE_KEPT_ALONE), -1 when it did not.
 */
static int ws_kept_fetch_batch(FENSTER *f, WpeKeptFile *const *file, int n)
{
 const char *rel[WS_BATCH_FILES];
 WsBatchTexts got;
 int i;

 for (i = 0; i < n; i++) rel[i] = ws_workspace_rel(file[i]->path);
 if (ws_git_old_texts(rel, n, &got) != 0) return -1;
 for (i = 0; i < n; i++) {
  file[i]->pending = 0;
  if (got.text[i]) ws_kept_store_copy(f, file[i], got.text[i], got.len[i]);
  else ws_kept_store_git_link(f, file[i], rel[i]);
 }
 ws_batch_free(&got);
 return 0;
}

/**
 * ws_kept_fetch - Copy the old texts git still holds for the entries of @l.
 * @f: any window of the editor; @keep: WS_LOOK_KEEP_ALL for all of them, WS_LOOK_KEEP_SOON for the first ones.
 */
static void ws_kept_fetch(FENSTER *f, WpeKeptList *l, int keep)
{
 WpeKeptFile *some[WS_BATCH_FILES];
 int i = 0, n, starts = 0, rc = 0;

 for (n = 0; n < l->n; n++) ws_kept_store_link(f, &l->file[n]);
 while (rc == 0 && i < l->n && (keep == WS_LOOK_KEEP_ALL || starts < WS_KEPT_SOON_STARTS)) {
  for (n = 0; i < l->n && n < WS_BATCH_FILES; i++)
   if (l->file[i].pending) some[n++] = &l->file[i];
  if (n > 0) rc = ws_kept_fetch_batch(f, some, n);
  starts++;
 }
}

/** ws_kept_mode_now - The bits recorded for a file as the review names it, or WPE_KEPT_NO_MODE. */
static long ws_kept_mode_now(const char *path)
{
 char real[WPE_PATH_RESOLVED_MAX];
 const char *rel = ws_workspace_rel(path);
 mode_t mode;

 if (!rel || wpe_path_join(real, sizeof real, ck_rdir, rel) != 0) return WPE_KEPT_NO_MODE;
 mode = ws_mode_recorded(real);
 return mode == WPE_WRITE_NO_RECORDED_MODE ? WPE_KEPT_NO_MODE : (long)mode;
}

/**
 * ws_kept_old_text - Find where the old text of an entry's file is.
 * @k: the entry; a copy in the folder is named in it, and one that git holds makes it pending.
 *
 * What the user gets: the text the next start's r writes is the one r would write now, git's too.
 */
static void ws_kept_old_text(WpeKeptFile *k)
{
 const WpeKeptFile *had = wpe_kept_find(&ck_kept, k->path);
 int image;

 k->was_link = had ? had->was_link || wpe_ckrec_link_then(ck_rec, k->path) : wpe_ckrec_link_then(ck_rec, k->path) != NULL;
 if (k->was_link && (!had || had->image == WPE_KEPT_NO_IMAGE)) {
  k->pending = 1;                    /* ws_kept_fetch copies where it led */
  return;
 }
 if (k->left == WPE_KEPT_NO_MODE) k->mode = ws_kept_mode_now(k->path);      /* else the look at the bits has said it */
 if (wpe_ckrec_may_restore(ck_rec, k->path, &image)) {
  if (ws_kept_copy_digest(image, k->copy) != 0) return;
 } else if (had && had->image != WPE_KEPT_NO_IMAGE) {
  image = had->image;
  WPE_FMT_SHOWN(k->copy, "%s", had->copy);
 } else {
  k->pending = ck_mode == WS_CK_GIT && ws_workspace_rel(k->path) && ws_folders_stay_in_tree(k->path);
  return;
 }
 k->image = image;
 k->what = k->gone ? WPE_KEPT_REMOVED : WPE_KEPT_CHANGED;
}

/**
 * ws_folder_mark - A digest of a folder as it is now: of which one it is and of its last change, not of what is in it.
 * @hex: receives it, WPE_KEPT_HEX bytes; "" when there is no folder.
 *
 * It stands in the list where a file has the digest of its text.  The next start tells by it that nobody was in a
 * folder the run closed.
 */
static void ws_folder_mark(const char *path, char *hex)
{
 long long number[WPE_SEEN_NUMBERS];
 WpeCkText digest;
 WpeSeen look;
 mode_t bits;

 memset(&digest, 0, sizeof digest);
 if (ws_folder_bits_raw(path, &bits, &look)) {
  wpe_seen_to_numbers(&look, number);
  ws_text_of_bytes(&digest, (const char *)number, sizeof number);
 }
 (void)wpe_fmt_shown(hex, WPE_KEPT_HEX, "%s", digest.hex);
}

/**
 * ws_changed_outside_the_run - Is there a sign that somebody else changed this file?
 * @path: the file; @now: the look the review took of it, before r touched anything.
 *
 * What the user gets: r takes back what the assistant did and does not write over what he did meanwhile.  The sign is
 * a change time outside every time the run was at work (we_ai_openrun.h), of a text the assistant's write tool did
 * not leave.  An engine's turn that told of no tool is one time of work as a whole.  A file that is gone, or that
 * cannot be dated on this system, shows no sign and is judged by the record alone.
 */
static int ws_changed_outside_the_run(const char *path, const WsIdent *now)
{
 char real[WPE_PATH_SIZE];
 WpeOpenRunClock clock;

 if (ws_open_real_name(path, real, sizeof real) != 0 && wpe_path_copy(real, sizeof real, path) != 0) return 0;
 if (now->what == WS_ID_FILE && wpe_ckrec_is_wrote(ck_rec, real, now->sha)) return 0;
 if (!wpe_openrun_way_is_folders(ck_rdir, real)) return 0;     /* what stands at this name is gone */
 ws_work_clock(&clock, WPE_OPENRUN_WORKS);
 if (ws_live.at_work) (void)wpe_openrun_work_note(&ws_live, WPE_OPENRUN_WORKS, &clock);
 if (ws_turn.running && !ws_turn.reported && wpe_seen_changed_within(&now->seen, &ws_turn.from.at, &clock.at)) return 0;
 return wpe_openrun_dates_count(&ws_live, path, &clock) && wpe_openrun_changed_outside(&ws_live, &now->seen);
}

/**
 * ws_kept_asks - Is this row of the list the user's to answer?
 * @path: the file; @after: the digest the list takes of it, "" for none; @now: what is there.
 *
 * What the user gets: what one look showed of a text is what a later look says of it, whatever was done in the
 * folder since.
 */
static int ws_kept_asks(const char *path, const char *after, const WsIdent *now)
{
 const WpeKeptFile *was = wpe_kept_find(&ck_kept, path);

 if (was && strcmp(was->after, after) == 0) return was->asks;
 return ws_changed_outside_the_run(path, now);
}

/** ws_name_leads_elsewhere - Does the name the review lists show another object than the name in the held
    workspace?  Then a link on the way was changed, and r refuses it with its own words. */
static int ws_name_leads_elsewhere(const char *path)
{
 unsigned long long dev, ino, rdev, rino;
 char real[WPE_PATH_SIZE];
 WpeSeen listed, held;

 if (ws_open_real_name(path, real, sizeof real) != 0) return 0;
 if (wpe_seen_look_name(path, 0, &listed) != 0 || wpe_seen_look_name(real, 0, &held) != 0) return 0;
 return wpe_seen_object_key(&listed, &dev, &ino) && wpe_seen_object_key(&held, &rdev, &rino) && (dev != rdev || ino != rino);
}

/**
 * ws_row_is_left_to_him - Is this row of the session's review a doubt, as it would be at a next start?
 * @path: the file; @kind: what the record says of it; @gone: receives 1 when nothing is at the name.
 *
 * What the user gets: r leaves such a file and names it, f asks about it.  Not so for a look that only makes a list,
 * for a kept review (its list says it), or where r refuses the name by its own words.
 */
static int ws_row_is_left_to_him(const char *path, WpeCkVerdictKind kind, int *gone)
{
 const WpeKeptFile *k;
 WsIdent now;
 size_t size;

 if (ws_names_only || ws_cut.waits || ck_mode == WS_CK_KEPT || !ws_root_unchanged()) return 0;
 if (kind != WPE_CK_STAYED && kind != WPE_CK_CREATED && kind != WPE_CK_REMOVED) return 0;
 if (ws_half_is(path) || ws_name_leads_elsewhere(path)) return 0;      /* half: a failed r wrote it, not he */
 ws_ident_take(path, &now, &size);
 *gone = now.what == WS_ID_GONE;
 k = wpe_kept_find(&ck_kept, path);
 return k ? k->asks : ws_changed_outside_the_run(path, &now);
}

/** ws_kept_link_over_a_file - The run left a link here: does the checkpoint hold a plain file's text for the name? */
static int ws_kept_link_over_a_file(const char *path)
{
 const char *rel = ws_workspace_rel(path);
 int image;

 if (!rel) return 0;
 if (wpe_ckrec_may_restore(ck_rec, path, &image)) return 1;
 return ck_mode == WS_CK_GIT && ws_git_entry_is_link(rel) == WS_GIT_NO;
}

/** ws_kept_was_link - Was a link at this name before the run, as the record or the list of an earlier look says? */
static int ws_kept_was_link(const char *path)
{
 const WpeKeptFile *had = wpe_kept_find(&ck_kept, path);

 return (had && had->was_link) || wpe_ckrec_link_then(ck_rec, path) != NULL;
}

/** ws_kept_entry - What the kept list says of one row's file. */
static void ws_kept_entry(const ws_change *c, WpeKeptFile *k)
{
 const WsBitsRow *bits = ws_bits_row_of(c->path);
 mode_t closed;
 WsIdent now;
 size_t size;
 int image;

 memset(k, 0, sizeof *k);
 k->path = c->path;
 k->what = c->kind == WPE_CK_BITS ? WPE_KEPT_BITS : WPE_KEPT_ALONE;
 k->image = WPE_KEPT_NO_IMAGE;
 k->mode = bits ? (long)bits->was : WPE_KEPT_NO_MODE;
 k->left = bits ? (long)bits->left : WPE_KEPT_NO_MODE;
 if (c->folder && !bits && ws_folder_bits_raw(c->path, &closed, &now.seen)) k->mode = k->left = (long)closed;      /* a new one: it had no other bits */
 ws_ident_take(c->path, &now, &size);
 if (now.what == WS_ID_FILE) WPE_FMT_SHOWN(k->after, "%s", now.sha);
 if (c->folder && ws_folder_is_closed(c->path)) ws_folder_mark(c->path, k->mark);
 if (c->kind == WPE_CK_BITS && !c->folder && ck_mode == WS_CK_GIT && !k->after[0]) k->what = WPE_KEPT_ALONE;      /* nobody read its text: the next start says so */
 if (c->kind == WPE_CK_BITS) return;
 k->asks = !c->folder && ws_kept_asks(c->path, k->after, &now);
 k->link = now.what == WS_ID_LINK;
 if (k->link && c->kind != WPE_CK_CREATED && (ck_mode == WS_CK_GIT || ws_kept_was_link(c->path) || ws_kept_link_over_a_file(c->path))) {
  WPE_FMT_SHOWN(k->after, "%s", now.sha);      /* so that the next start knows the run's link from another one */
  ws_kept_old_text(k);
  return;
 }
 if (k->link && c->kind != WPE_CK_CREATED)          /* a link nobody could read when the run began */
  k->lost = c->kind == WPE_CK_STAYED || wpe_ckrec_may_restore(ck_rec, c->path, &image);
 if (c->kind == WPE_CK_CREATED && now.what == WS_ID_FILE) k->what = WPE_KEPT_MADE;
 k->linked_in = k->what == WPE_KEPT_MADE && wpe_ckrec_is_linked_in(ck_rec, c->path);
 if (c->kind != WPE_CK_STAYED && c->kind != WPE_CK_REMOVED) return;
 if (now.what != WS_ID_FILE && now.what != WS_ID_GONE) return;
 k->gone = now.what == WS_ID_GONE;
 ws_kept_old_text(k);
 k->his_over = k->gone ? 0 : (int)ws_is_his_in_its_place(c->path, 1);
}

/**
 * ws_opened_take_over - The look after a folder was opened: what is in it is how the run left it.
 * @c/@n: the rows of that look.
 *
 * What the user gets: r and f know these files as they know those the look at the run's end saw, and what he writes
 * into one from now on is his.
 */
static void ws_opened_take_over(ws_change *c, int n)
{
 WpeKeptFile k;
 int i;

 if (!ck_kept_current) return;           /* the list is still to be made, from this look: who makes it asks which folders were opened */
 for (i = 0; ws_opened_n > 0 && ck_mode != WS_CK_KEPT && i < n; i++) {
  if (!ws_is_just_opened(c[i].path) || wpe_kept_find(&ck_kept, c[i].path)) continue;
  if (c[i].folder || ws_bits_forbid_reading(c[i].path)) ws_left_folder_note(c[i].path);      /* a closed one inside it: as the look at the run's end */
  ws_kept_entry(&c[i], &k);
  if (wpe_kept_add(&ck_kept, &k) != 0) wpe_ai_trace("changeset opened folder: no memory for %s", c[i].path);
 }
 ws_opened_forget();
}

/** ws_kept_stopped - The list says which look stopped at its limit: the next start has no checkpoint that could tell. */
static void ws_kept_stopped(WpeKeptList *l)
{
 l->stopped[WPE_CK_THEN] = wpe_ckrec_stopped(ck_rec, WPE_CK_THEN);
 l->stopped[WPE_CK_NOW] = wpe_ckrec_stopped(ck_rec, WPE_CK_NOW);
}

/** ws_kept_build - The kept list for the rows of a look.  Return: 0, or -1 out of memory. */
static int ws_kept_build(const ws_change *c, int n, WpeKeptList *l)
{
 int i;

 if (wpe_kept_begin(l, ck_rdir) != 0) return -1;
 ws_kept_stopped(l);
 for (i = 0; i < n; i++) {
  const WpeKeptFile *had;
  WpeKeptFile k;

  if (wpe_kept_find(l, c[i].path)) continue;           /* a row for each hunk, an entry for each file */
  if (ws_half_is(c[i].path) && (had = wpe_kept_find(&ck_kept, c[i].path))) {      /* what the run left, not what a failed r did */
   if (wpe_kept_add(l, had) != 0) return -1;
   continue;
  }
  ws_kept_entry(&c[i], &k);
  if (wpe_kept_add(l, &k) != 0) return -1;
 }
 return ws_kept_folders(l, 0);
}

/** ws_kept_pending - How many entries of the list wait for a text of git's. */
static int ws_kept_pending(void)
{
 int i, n = 0;

 for (i = 0; i < ck_kept.n; i++) n += ck_kept.file[i].pending != 0;
 return n;
}

static int ws_look_silent;           /* git did not say everything in the look the list is made from */

/** ws_kept_names_shut - Is a folder in the list that the run left closed?  Nobody saw what is in it. */
static int ws_kept_names_shut(void)
{
 int i;

 for (i = 0; i < ck_kept.n; i++) if (ck_kept.file[i].mark[0]) return 1;
 return 0;
}

/**
 * ws_kept_tells_all - The list is of a whole look and is on disk with its old texts, or there is nothing to list.
 *
 * What the user gets: once the run is over the file of the open run goes, so the next start offers a review that
 * waited and not an editor that ended in the middle.  While a session rests between two turns the file says so.
 * It says so too when the run left a folder closed: the list cannot tell what is in it, and what the checkpoint
 * holds lets r at the next start give that back.  The answer to the review ends the file then.
 */
static void ws_kept_tells_all(void)
{
 if (!ck_kept_current || ws_look_silent || ws_kept_pending() > 0 || (ck_kept_unwritten && ck_kept.n > 0)) return;
 if (ws_open_run_over && !(ws_open_stands && ws_kept_names_shut())) {
  ws_open_end();
  return;
 }
 ws_open_rest_say();
}

/**
 * ws_kept_write - Write the list into the checkpoint's folder, with the old texts that are not there yet.
 * @f: any window of the editor; @keep: as ws_kept_fetch.
 *
 * What the user gets: the review is on disk before he is told that it waits, so an editor that is
 * killed loses it no more than one he leaves.  One that cannot be written is in the pane, once for
 * each try, and the review of this session is not touched by it.
 */
static void ws_kept_write(FENSTER *f, int keep)
{
 int first = ck_kept_unwritten == 0;

 ck_kept_unwritten = 1;
 if (ws_image_store_ready(f) != 0) return;
 if (first && ws_kept_pending() > 0) ws_kept_put(f);      /* before a single copy is made: with git's part of the open run it is enough */
 ck_kept_unwritten = 1;
 ws_kept_fetch(f, &ck_kept, keep);
 ws_kept_put(f);
}

/** ws_kept_put - Write the list as it is, and end what the open run was kept for once it tells all. */
static void ws_kept_put(FENSTER *f)
{
 WpeWriteOutcome wo;
 char *text = wpe_kept_text(&ck_kept);

 if (!text) return;
 if (ws_write_state_file(ck_leaf, WPE_KEPT_LEAF, text, &wo) != 0)
  ws_write_failed(f, "keep the review in", ck_snapdir, errno);
 else {
  ck_kept_unwritten = 0;
  ws_ck_index_write();
  wpe_ai_trace("changeset kept files=%d pending=%d", ck_kept.n, ws_kept_pending());
  ws_kept_tells_all();
 }
 free(text);
}

/**
 * ws_kept_say_open - A look was made while the run goes on: say how it left each file until now.
 *
 * What the user gets: after an end of the editor later in the run, r still knows these texts for the run's.
 */
static void ws_kept_say_open(void)
{
 int i;

 if (ws_open_run_over) return;
 for (i = 0; i < ck_kept.n; i++)
  if (!ck_kept.file[i].asks) ws_open_say_text(WPE_OPENRUN_WROTE, ck_kept.file[i].path, ck_kept.file[i].after);
}

/** ws_kept_forget - No review is kept: it was shown and answered, or there is nothing to show. */
static void ws_kept_forget(void)
{
 if (ws_review_must_stay()) return;     /* the list says which old texts are still owed, and whose index the names are of */
 if (ck_kept.n > 0) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WPE_KEPT_LEAF);
 wpe_kept_free(&ck_kept);
 ck_kept_unwritten = 0;
}

#define WS_GONE_FOLDERS_LEAF "gone-folders"      /* in the checkpoint's folder: a list of the form of the kept one */

/**
 * ws_gone_folders_keep - The run is over: write down which folders of the checkpoint are gone.
 *
 * What the user gets: r after a restart makes his moved or removed folder again, as r at once does.
 */
static void ws_gone_folders_keep(FENSTER *f)
{
 WpeKeptList gone;
 WpeWriteOutcome wo;
 WsIdent now;
 size_t size;
 char *text;
 int i;

 ws_folders_then_take();
 if (wpe_kept_begin(&gone, ck_dir) != 0) return;
 for (i = 0; i < ck_folders_then.folders; i++) {
  ws_ident_take(ck_folders_then.folder[i].path, &now, &size);
  if (now.what == WS_ID_GONE) (void)wpe_kept_add_folder(&gone, ck_folders_then.folder[i].path, 0);
 }
 if (gone.folders == 0) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_GONE_FOLDERS_LEAF);
 else if ((text = wpe_kept_text(&gone)) != NULL) {
  if (ws_write_state_file(ck_leaf, WS_GONE_FOLDERS_LEAF, text, &wo) != 0) ws_write_failed(f, "keep the review in", ck_snapdir, errno);
  free(text);
 }
 wpe_kept_free(&gone);
}

/** ws_gone_folders_read - A review of an earlier start: the folders it wrote down as gone take the place of the checkpoint's. */
static void ws_gone_folders_read(void)
{
 char at[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 wpe_kept_free(&ck_folders_then);
 if (ws_open_path(WS_GONE_FOLDERS_LEAF, at, sizeof at) != 0 || wpe_journal_read(at, &text, &len, &why) != 0) return;
 (void)wpe_kept_read(&ck_folders_then, text);
 free(text);
}

/**
 * ws_kept_take - Make the list from the rows of the look just made, and write it.
 * @f: any window of the editor; @c/@n: the rows; @keep: as ws_kept_fetch.
 *
 * What the user gets: the list says how the run left each file, and it is made once, when the run
 * has just ended: what he does to a file after that is his, however long the review waits.
 */
static void ws_kept_take(FENSTER *f, const ws_change *c, int n, int keep)
{
 WpeKeptList l;

 memset(&l, 0, sizeof l);
 if (n > 0 && ws_kept_build(c, n, &l) != 0) {
  wpe_kept_free(&l);
  return;
 }
 if (n == 0) {
  ws_kept_forget();
  ck_kept_current = 1;
  ws_kept_tells_all();                /* nothing was changed: the next editor offers nothing */
  return;
 }
 wpe_kept_free(&ck_kept);
 ck_kept = l;
 ck_kept_current = 1;
 ws_left_folders_take(c, n);
 ws_kept_say_open();
 ws_kept_write(f, keep);
 if (ck_mode != WS_CK_KEPT) ws_gone_folders_keep(f);
}

/** What a revert answers for a file that the record says r leaves where the run put it. */
#define WS_REVERT_KEPT 1

/* ---- the way back from a revert -------------------------------------------
   r is a decision he can take back.  Before a file is put back, the text that
   goes away is kept in the run's folder beside the old ones, and a second list
   says for each file how to bring it back.  When the review is over the
   checkpoint that is held becomes a kept review of that list (ws_back_begin),
   so the way back is a revert like any other, with its rule for a file that was
   written since, and it can be taken back in its turn. */
static int ws_revert_path(FENSTER *f, const char *path, WpeCkVerdictKind kind);
static void ws_remains_forget(void);
static void ws_remains_add(const char *path, int made, int said);
static int  ws_remains_fresh;        /* what is left of the run was read since the last file was put back */

static WpeKeptList ws_back;        /* the list, while the files are put back */
static int         ws_back_cut;    /* a write of the way back failed half way: the next list is a review he owes */

/** ws_back_forget - Another checkpoint takes the place: there is no way back any more. */
static void ws_back_forget(void)
{
 wpe_kept_free(&ws_back);
 wpe_ways_free(&ws_back_made);
 ws_remains_forget();
 wpe_fileop_heap_close(&ws_heap);      /* the next review has a folder of its own */
 ws_half_forget();
 wpe_kept_free(&ws_stands);
 wpe_kept_free(&ws_other);
 ws_heap_was_cut = ws_hand_known = ws_hand_lost = ws_hand_torn = 0;
 WPE_FMT_SHOWN(ws_hand_cut, "%s", "");
 ck_back_way = 0;
}

/**
 * ws_text_or_target - Read what a way back needs to make this name again: a file's text, or where a link leads.
 * @path: the name; @now: what is there, read just now; @len: receives how many bytes.
 * Return: the bytes (the caller frees them), or NULL when there are none to keep.
 */
static char *ws_text_or_target(const char *path, const WsIdent *now, size_t *len)
{
 char leads[WPE_PATH_SIZE];
 WpeReadOutcome ro;
 ssize_t got;

 if (now->what == WS_ID_FILE) return ws_read_before_image(path, len, &ro);
 if (now->what != WS_ID_LINK) return NULL;
 got = readlink(path, leads, sizeof leads);
 if (got <= 0 || (size_t)got >= sizeof leads) return NULL;
 *len = (size_t)got;
 return wpe_fmt_dup("%.*s", (int)got, leads);
}

/** ws_back_before - Read what is about to go away.  @k: its entry; @text/@len: its bytes, NULL when there are none to keep. */
static void ws_back_before(const char *path, WpeCkVerdictKind kind, WpeKeptFile *k, char **text, size_t *len)
{
 WsIdent now;
 mode_t bits;
 size_t size;

 memset(k, 0, sizeof *k);
 k->path = (char *)path;              /* the list copies it */
 k->image = WPE_KEPT_NO_IMAGE;
 k->mode = k->left = WPE_KEPT_NO_MODE;
 k->what = WPE_KEPT_ALONE;
 *text = NULL;
 *len = 0;
 if (kind == WPE_CK_BITS) {           /* its text stays: only the bits come back */
  k->what = WPE_KEPT_BITS;
  if (ws_bits_object_now(path, &bits, &now.seen)) k->mode = (long)bits;
  return;
 }
 ws_ident_take(path, &now, &size);
 if (now.what == WS_ID_GONE) k->what = WPE_KEPT_MADE;        /* the revert makes it: the way back takes it away */
 if (now.what == WS_ID_FILE) k->mode = (long)(wpe_seen_mode(&now.seen) & WS_MODE_BITS);
 k->was_link = now.what == WS_ID_LINK;
 *text = ws_text_or_target(path, &now, len);
}

/** ws_back_bits_after - The bits are back: note how to undo that, in the entry of the file's text when it has one. */
static void ws_back_bits_after(WpeKeptFile *k)
{
 WpeKeptFile *had = wpe_kept_find(&ws_back, k->path);
 WpeSeen look;
 mode_t bits;

 if (k->mode == WPE_KEPT_NO_MODE || !ws_bits_object_now(k->path, &bits, &look) || (long)bits == k->mode) return;
 k->left = (long)bits;
 if (had) {
  had->mode = k->mode;
  had->left = k->left;
  return;
 }
 if (!ws_back.root && wpe_kept_begin(&ws_back, ck_rdir) != 0) return;
 if (wpe_kept_add(&ws_back, k) != 0) wpe_ai_trace("changeset way back: no memory for the bits of %s", k->path);
}

/** ws_stands_has - Was this text stored when the way back began?  Then @k takes that copy, and the disk holds it once. */
static int ws_stands_has(WpeKeptFile *k, const char *text, size_t len)
{
 const WpeKeptFile *had = wpe_kept_find(&ws_stands, k->path);
 WpeCkText digest;

 if (!had || had->image == WPE_KEPT_NO_IMAGE) return 0;
 ws_text_of_bytes(&digest, text, len);
 if (!digest.known || strcmp(digest.hex, had->copy) != 0) return 0;
 k->image = had->image;
 WPE_FMT_SHOWN(k->copy, "%s", had->copy);
 k->what = k->gone ? WPE_KEPT_REMOVED : WPE_KEPT_CHANGED;
 return 1;
}

/** ws_back_after - The file is back: note how to undo that. */
static void ws_back_after(FENSTER *f, WpeKeptFile *k, const char *text, size_t len)
{
 WsIdent now;
 mode_t bits;
 size_t size;

 if (k->what == WPE_KEPT_BITS) {
  ws_back_bits_after(k);
  return;
 }
 if (wpe_kept_find(&ws_back, k->path)) return;
 ws_ident_take(k->path, &now, &size);
 k->link = now.what == WS_ID_LINK;
 if (now.what == WS_ID_FILE || k->link) WPE_FMT_SHOWN(k->after, "%s", now.sha);
 if (!k->link && ws_bits_forbid_reading(k->path) && ws_bits_now(k->path, &bits, &now.seen)) k->left = (long)bits;      /* it went back to be unreadable */
 k->gone = now.what == WS_ID_GONE;
 k->in_basket = k->gone && ws_heap_took;
 if (text && !ws_stands_has(k, text, len)) ws_kept_store_copy(f, k, text, len);
 if (k->in_basket) k->what = WPE_KEPT_REMOVED;      /* one too large to copy comes back too */
 else if (text) {
  if (k->image == WPE_KEPT_NO_IMAGE) return;
 } else if (k->what != WPE_KEPT_MADE || (now.what != WS_ID_FILE && !k->link)) return;
 if (!ws_back.root && wpe_kept_begin(&ws_back, ck_rdir) != 0) return;
 if (wpe_kept_add(&ws_back, k) != 0) wpe_ai_trace("changeset way back: no memory for %s", k->path);
}

/** ws_back_source_hold - Keep the entry a failed write took its text from, for the list that takes the place. */
static void ws_back_source_hold(const WpeKeptFile *from)
{
 WpeKeptFile held = *from;
 WsIdent now;
 size_t size;

 if (wpe_kept_find(&ws_back, from->path)) return;
 ws_ident_take(from->path, &now, &size);
 if (now.what == WS_ID_FILE) WPE_FMT_SHOWN(held.after, "%s", now.sha);
 held.gone = now.what == WS_ID_GONE;
 if (!ws_back.root && wpe_kept_begin(&ws_back, ck_rdir) != 0) return;
 if (wpe_kept_add(&ws_back, &held) != 0) wpe_ai_trace("changeset way back: no memory for %s", held.path);
}

/** ws_back_other_side - His text is back over a half written one: the way back brings the assistant's whole one, when it is held. */
static void ws_back_other_side(const char *path)
{
 const WpeKeptFile *other = wpe_kept_find(&ws_other, path);

 if (other && other->image != WPE_KEPT_NO_IMAGE) ws_back_source_hold(other);
}

/**
 * ws_back_hold_cut - A write of the way back, or of the revert after it, failed half way: hold his text.
 * @from: the entry the write took its text from; @way/@text/@len: what stood there before it.
 *
 * What the user gets: his text is owed again, whichever way was being taken.  Bringing the assistant's work back, it
 * is what the write cut off; reverting that again, it is what was being written.
 */
static void ws_back_hold_cut(FENSTER *f, const WpeKeptFile *from, WpeKeptFile *way, const char *text, size_t len)
{
 ws_half_note(way->path);
 if (ck_back_way == WS_BACK_REVERTED) ws_back_after(f, way, text, len);
 else if (from) ws_back_source_hold(from);
 ws_back_cut = 1;
}

/** ws_other_read - A review of an earlier start: the assistant's texts of the way back that editor was taking, when it was. */
static void ws_other_read(void)
{
 char at[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 if (ws_other.n > 0 || ws_open_path(WS_OTHER_LEAF, at, sizeof at) != 0 || wpe_journal_read(at, &text, &len, &why) != 0) return;
 (void)wpe_kept_read(&ws_other, text);
 free(text);
}

/**
 * ws_stands_add - Store what stands at one file of the way back, as the entry that undoes it.
 * Return: 0, or -1 when there is a text and it could not be stored.
 */
static int ws_stands_add(FENSTER *f, const WpeKeptFile *k)
{
 WpeKeptFile m = *k;
 WpeSeen look;
 WsIdent now;
 mode_t bits;
 size_t len;
 char *text;

 if (k->what == WPE_KEPT_BITS) {
  if (!ws_bits_object_now(k->path, &bits, &look) || (long)bits != k->left) return 0;
  m.mode = k->left;
  m.left = k->mode;
  return wpe_kept_add(&ws_stands, &m);
 }
 if (ws_kept_judge(k, &now) != WS_KEPT_AS_LEFT) return 0;      /* it is back already, or he changed it since: it is not written */
 m.asks = m.in_basket = m.pending = m.lost = 0;
 m.link = k->was_link;      /* what is written now is what the entry that undoes it finds */
 m.was_link = now.what == WS_ID_LINK;
 m.his_over = k->his_back;
 m.image = WPE_KEPT_NO_IMAGE;
 m.mode = m.left = WPE_KEPT_NO_MODE;
 m.gone = k->what == WPE_KEPT_MADE;
 WPE_FMT_SHOWN(m.after, "%s", m.gone ? "" : k->copy);
 WPE_FMT_SHOWN(m.copy, "%s", "");
 if (now.what == WS_ID_GONE) {
  m.what = WPE_KEPT_MADE;
  return m.after[0] ? wpe_kept_add(&ws_stands, &m) : 0;
 }
 if (!(text = ws_text_or_target(k->path, &now, &len))) return 0;
 if (!m.was_link) m.mode = (long)(wpe_seen_mode(&now.seen) & WS_MODE_BITS);
 ws_kept_store_copy(f, &m, text, len);
 free(text);
 return m.lost ? -1 : wpe_kept_add(&ws_stands, &m);
}

/** ws_list_store - Write a list into the checkpoint's folder.  Return: 0, or -1. */
static int ws_list_store(const char *leaf, const WpeKeptList *l)
{
 char *text = wpe_kept_text(l);
 WpeWriteOutcome wo;
 int rc = text ? ws_write_state_file(ck_leaf, leaf, text, &wo) : -1;

 free(text);
 return rc;
}

/** ws_stands_drop - The way back is over, or was not begun: no review waits because of it. */
static void ws_stands_drop(void)
{
 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WPE_KEPT_LEAF);
 ws_ck_settle();
}

/**
 * ws_stands_store - He takes the way back, or the revert after it: put on disk what it is about to write over.
 * @f: any window of the editor.
 *
 * What the user gets: an editor that is killed or a disk that fills in the middle costs none of his texts.  The next
 * start finds a review that waits, with his texts to put back.  Where there is no room to keep them, nothing of his is
 * written over and one line says so.
 * Return: 0 when the way may be taken, -1 when not (said).
 */
static int ws_stands_store(FENSTER *f)
{
 int brings_back = ck_back_way == WS_BACK_REVERTED, i, bad = 0;

 wpe_kept_free(&ws_stands);
 if (wpe_kept_begin(&ws_stands, ck_rdir) != 0) return -1;
 for (i = 0; i < ck_kept.n && (!bad || !brings_back); i++) bad |= ws_stands_add(f, &ck_kept.file[i]) != 0;
 if (!bad || !brings_back) {
  ws_hand_say(WS_HAND_NONE);
  bad |= ws_list_store(WS_OTHER_LEAF, brings_back ? &ck_kept : &ws_stands) != 0;
  bad |= ws_list_store(WPE_KEPT_LEAF, brings_back ? &ws_stands : &ck_kept) != 0;
  ws_ck_set_state(0);
  wpe_kept_free(&ws_other);
  ws_other_read();
 }
 if (!bad || !brings_back) return 0;      /* his texts are what is written then: they are in the folder */
 ws_stands_drop();
 wpe_kept_free(&ws_stands);
 wpe_ai_message("[AI] nothing brought back:", f);
 wpe_ai_message("   no room to keep your texts", f);
 wpe_ai_trace("changeset way back refused: his texts were not stored");
 return -1;
}

/**
 * ws_ways_give - Give the folders in the list the bits they are owed, the inner ones first.
 * @f: any window of the editor, or NULL to say nothing; @bad/@nb/@cap: the names of those that did not get them, or NULL.
 *
 * A folder that has other bits than the revert gave it was changed by somebody else meanwhile: it is left.
 */
static void ws_ways_give(FENSTER *f, char ***bad, int *nb, int *cap)
{
 WpeModeKept kept;
 WpeSeen look;
 mode_t now;
 int i, err;

 for (i = ws_ways.n - 1; i >= 0; i--) {
  const WpeWay *way = &ws_ways.way[i];

  if (!ws_folder_bits_raw(way->path, &now, &look) || now != way->gave || now == way->owed) continue;
  err = wpe_write_put_bits_back(way->path, &look, way->owed, &kept);
  if (err == 0 && way->untouched) ws_left_folder_note(way->path);      /* the revert's own change of it is not his */
  if (err == 0) continue;
  if (ck_back_way != WS_BACK_REVERTED) ws_remains_add(way->path, 0, 1);
  if (f) (void)ws_revert_failed(f, "restore the permissions of", way->path, strerror(err));
  if (bad && !ws_list_has(*bad, *nb, way->path)) ws_list_push(bad, nb, cap, ws_strdup(way->path));
 }
 if (ws_ways.n > 0) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_WAYS_LEAF);
 wpe_ways_free(&ws_ways);
}

/** ws_ways_end - The revert is over, whatever failed in it: every folder gets the bits it is owed.  As ws_ways_give. */
static void ws_ways_end(FENSTER *f, char ***bad, int *nb, int *cap)
{
 ws_ways_give(f, bad, nb, cap);
 ws_ways_on = 0;
}

/**
 * ws_ways_settle - The review of an earlier start is opened: was that editor killed in a revert?
 * @f: any window of the editor.
 *
 * What the user gets: the folders that revert had opened for itself have their bits again.
 */
static void ws_ways_settle(FENSTER *f)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 if (ck_mode != WS_CK_KEPT || ck_back_way || ws_open_path(WS_WAYS_LEAF, path, sizeof path) != 0 ||
     wpe_journal_read(path, &text, &len, &why) != 0) return;
 wpe_ways_free(&ws_ways);
 (void)wpe_ways_read(&ws_ways, text, ck_rdir, ck_dir);
 free(text);
 wpe_ai_trace("revert ways of an earlier start: %d", ws_ways.n);
 ws_ways_give(f, NULL, NULL, NULL);
}

/** ws_closed_since_then - A folder he could enter at the checkpoint: is it closed now, itself or by an outer one?  @data: the list of them. */
static void ws_closed_since_then(const char *path, mode_t was, void *data)
{
 if ((was & (S_IRUSR | S_IXUSR)) == (S_IRUSR | S_IXUSR) && ws_folder_is_closed(path)) (void)wpe_ways_set(data, path, was, was);
}

/** ws_ways_unclose_reached - Open the folders the run closed, as far as they can be told now.  Return: how many. */
static int ws_ways_unclose_reached(void)
{
 WpeWays closed = { NULL, 0, 0 };     /* in the order of the names: an outer folder comes before those in it */
 const WpeWay *way;
 int i, opened = 0;

 if (ck_mode != WS_CK_KEPT) wpe_ckrec_each_folder(ck_rec, ws_closed_since_then, &closed);
 for (i = 0; ck_mode == WS_CK_KEPT && i < ck_kept.n; i++) {
  const WpeKeptFile *k = &ck_kept.file[i];
  WpeSeen look;
  mode_t now;

  if (k->mode != WPE_KEPT_NO_MODE && ws_bits_object_now(k->path, &now, &look) && wpe_seen_kind(&look) == S_IFDIR)
   ws_closed_since_then(k->path, (mode_t)k->mode, &closed);
 }
 for (i = 0; i < closed.n; i++) {
  if (!ws_folder_is_closed(closed.way[i].path)) continue;      /* only an outer one was */
  ws_ways_to(closed.way[i].path);
  if (!ws_folder_is_closed(closed.way[i].path) || ws_way_open(closed.way[i].path) != 0 || ws_folder_is_closed(closed.way[i].path)) continue;
  way = wpe_ways_find(&ws_ways, closed.way[i].path);
  ws_opened_add(closed.way[i].path, way && way->untouched);
  opened++;
 }
 wpe_ways_free(&closed);
 return opened;
}

/**
 * ws_ways_unclose - Open every folder the run closed, before the revert reads what is in them.
 * Return: how many: the changes must be read anew then.
 *
 * In a way back a folder inside a closed one is told only once the outer one is open, so it goes on while one opens.
 */
static int ws_ways_unclose(void)
{
 int opened = 0, now;

 while ((now = ws_ways_unclose_reached()) > 0) opened += now;
 return opened;
}

/** ws_folder_is_the_runs - Did the run make this folder, as far as the checkpoint can tell?  In a way back: did a revert take it away, or make it again? */
static int ws_folder_is_the_runs(const char *path)
{
 mode_t bits;

 if (wpe_ways_find(&ws_back_made, path)) return 1;
 if (ck_mode == WS_CK_KEPT) return wpe_kept_find_folder(&ck_kept, path) != NULL;
 if (ws_cut.waits) return !ws_folder_was_then(path);
 return ck_hash_then_ok && !wpe_ckrec_then_mode(ck_rec, path, &bits);
}

static char **ws_stays;              /* the run's folders that held something when a file in them went */
static int    ws_stays_n;

/** ws_stays_forget - They are in the list of what is left, or another checkpoint takes the place. */
static void ws_stays_forget(void)
{
 int i;

 for (i = 0; i < ws_stays_n; i++) free(ws_stays[i]);
 free(ws_stays);
 ws_stays = NULL;
 ws_stays_n = 0;
}

/** ws_folder_stays - A folder the run made cannot go now: another file of the run may still be in it, or something of his. */
static void ws_folder_stays(const char *path)
{
 char **grown;
 int i;

 for (i = 0; i < ws_stays_n; i++) if (strcmp(ws_stays[i], path) == 0) return;
 grown = realloc(ws_stays, ((size_t)ws_stays_n + 1) * sizeof *grown);
 if (!grown) return;
 ws_stays = grown;
 ws_stays[ws_stays_n] = ws_strdup(path);
 if (ws_stays[ws_stays_n]) ws_stays_n++;
}

/**
 * ws_made_folders_go - A file the run made was taken away: its folder goes too when the run made it and it is empty now.
 * @path: the file.
 *
 * What the user gets: no empty folder of the run stays behind "ALL changes reverted".  A folder is the run's only when
 * the checkpoint saw every folder and not this one; the system keeps one that holds anything.  Its bits are remembered
 * for the way back.
 */
static void ws_made_folders_go(const char *path)
{
 char made[1][WPE_PATH_SIZE], at[WPE_PATH_SIZE], *slash;
 const char *rel;
 WpeSeen look;
 mode_t bits;
 int rootfd;

 if (!ws_workspace_rel(path) || wpe_path_copy(at, sizeof at, path) != 0) return;
 rootfd = open(ck_rdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 while (rootfd >= 0 && (slash = strrchr(at, '/')) != NULL) {
  *slash = '\0';
  rel = ws_workspace_rel(at);
  if (!rel || !ws_folder_is_the_runs(at) || !ws_bits_folder_now(at, &bits, &look) ||
      wpe_path_copy(made[0], sizeof made[0], rel) != 0) break;
  if (wpe_write_folders_remove(rootfd, made, 1) != 1) {
   ws_folder_stays(at);
   break;
  }
  (void)wpe_ways_set(&ws_back_made, at, bits, bits);
  wpe_ai_trace("changeset revert took away the folder %s", at);
 }
 if (rootfd >= 0) close(rootfd);
}

/* ---- the folders of the run that no file took along ----------------------- */

#define WS_REMAINS_NAMED 8              /* so many are named in the pane, the others are counted */

/** The run's folders that are still there, by name, and which of them hold something that is not the run's folder. */
typedef struct { WpeKeptFolder *folder; char *held; int n; } WsLeftFolders;

/** ws_left_folder_at - The place of a folder in the list, or -1. */
static int ws_left_folder_at(const WsLeftFolders *l, const char *path)
{
 WpeKeptFolder one = { (char *)path, 0 };
 const WpeKeptFolder *hit = bsearch(&one, l->folder, (size_t)l->n, sizeof one, ws_folder_order);

 return hit ? (int)(hit - l->folder) : -1;
}

/** ws_left_folder_hold - This stays, so every folder of the run above it does. */
static void ws_left_folder_hold(const char *path, void *data)
{
 WsLeftFolders *l = data;
 char at[WPE_PATH_SIZE], *slash;
 int i;

 if (wpe_path_copy(at, sizeof at, path) != 0) return;
 while ((slash = strrchr(at, '/')) != NULL) {
  *slash = '\0';
  i = ws_left_folder_at(l, at);
  if (i < 0 || l->held[i]) return;
  l->held[i] = 1;
 }
}

/** ws_left_folder_met - The walk met a folder: one that is not the run's, or that nobody can look into, holds those above it. */
static void ws_left_folder_met(const char *path, void *data)
{
 WsLeftFolders *l = data;
 int i = ws_left_folder_at(l, path);

 if (i >= 0 && !l->folder[i].asks && !ws_folder_is_closed(path)) return;
 if (i >= 0) l->held[i] = 1;
 ws_left_folder_hold(path, data);
}

/** ws_left_folder_top - The outermost folder of the run this one is in, or itself. */
static int ws_left_folder_top(const WsLeftFolders *l, int i)
{
 char at[WPE_PATH_SIZE], *slash;
 int above;

 if (wpe_path_copy(at, sizeof at, l->folder[i].path) != 0) return i;
 while ((slash = strrchr(at, '/')) != NULL) {
  *slash = '\0';
  above = ws_left_folder_at(l, at);
  if (above < 0) break;
  i = above;
 }
 return i;
}

/** ws_left_folders_find - Which folders of the run are there still, and what is in them?  @l->n is 0 when there are none, or no memory. */
static void ws_left_folders_find(WsLeftFolders *l)
{
 WpeSeen look;
 mode_t bits;
 int i;

 memset(l, 0, sizeof *l);
 if (ck_kept.folders == 0) return;
 l->folder = malloc((size_t)ck_kept.folders * sizeof *l->folder);
 l->held = calloc((size_t)ck_kept.folders, 1);
 for (i = 0; l->folder && l->held && i < ck_kept.folders; i++)
  if (ws_workspace_rel(ck_kept.folder[i].path) && ws_bits_folder_now(ck_kept.folder[i].path, &bits, &look)) l->folder[l->n++] = ck_kept.folder[i];
 if (l->n == 0) return;
 qsort(l->folder, (size_t)l->n, sizeof *l->folder, ws_folder_order);
 (void)ws_walk_tree(ck_dir, ws_left_folder_hold, ws_left_folder_met, l);
}

/** ws_left_folder_goes - Take one away, and note it for the way back.  Return: 1 when it went, else 0. */
static int ws_left_folder_goes(int rootfd, const char *path)
{
 char made[1][WPE_PATH_SIZE];
 WpeSeen look;
 mode_t bits;

 if (!ws_bits_folder_now(path, &bits, &look) || wpe_path_copy(made[0], sizeof made[0], ws_workspace_rel(path)) != 0 ||
     wpe_write_folders_remove(rootfd, made, 1) != 1) return 0;
 (void)wpe_ways_set(&ws_back_made, path, bits, bits);
 if (ws_back.n > 0) (void)wpe_kept_add_folder(&ws_back, path, 0);
 wpe_ai_trace("changeset revert took away the folder %s", path);
 return 1;
}

/**
 * ws_left_folders_named - Say in the pane which empty folders r took away that no file of the run took along.
 * @went: the outermost ones, by their place in @l; @n: how many.
 *
 * Nobody can tell whose an empty folder is: one he made while the run worked goes too, and he reads its name here.
 */
static void ws_left_folders_named(FENSTER *f, const WsLeftFolders *l, const int *went, int n)
{
 char *line;
 int i;

 for (i = 0; i < n && i < WS_REMAINS_NAMED; i++) {
  line = wpe_fmt_dup("Took away the empty folder %s.", ws_path_under_root(l->folder[went[i]].path, ck_dir));
  if (line) wpe_ai_pane_note(f, line);
  free(line);
 }
 if (n <= WS_REMAINS_NAMED) return;
 line = wpe_fmt_dup("Took away %d more empty folders.", n - WS_REMAINS_NAMED);
 if (line) wpe_ai_pane_note(f, line);
 free(line);
}

/** ws_left_folders_come - In a way back: make again the empty folders the revert took away. */
static void ws_left_folders_come(FENSTER *f, int rootfd)
{
 WpeSeen look;
 mode_t bits;
 int i;

 for (i = ck_kept.folders - 1; i >= 0; i--) {         /* they went the inner ones first */
  const char *path = ck_kept.folder[i].path, *rel = ws_workspace_rel(path);

  if (!rel || ws_bits_folder_now(path, &bits, &look) || ws_revert_remake_folders(f, rootfd, rel) != 0) continue;
  if (ws_back.n > 0) (void)wpe_kept_add_folder(&ws_back, path, 0);
 }
}

/**
 * ws_old_folders_make - Make again the folders the checkpoint saw that are gone, and name them.
 *
 * What the user gets: a run that moved or removed an empty folder of his does not leave him without it after r.
 */
static void ws_old_folders_make(FENSTER *f, int rootfd)
{
 WsIdent now;
 size_t size;
 int i;

 if (ck_mode == WS_CK_KEPT) ws_gone_folders_read();
 else ws_folders_then_take();
 for (i = 0; i < ck_folders_then.folders; i++) {
  const char *path = ck_folders_then.folder[i].path, *rel = ws_workspace_rel(path);
  char *line;

  if (!rel) continue;
  ws_ident_take(path, &now, &size);
  if (now.what != WS_ID_GONE || ws_revert_remake_folders(f, rootfd, rel) != 0) continue;
  line = wpe_fmt_dup("Made the folder %s again, which was there before the run.", ws_path_under_root(path, ck_dir));
  if (line) wpe_ai_pane_note(f, line);
  free(line);
 }
}

/**
 * ws_left_folders_go - The files are back: take away the folders of the run that hold nothing but such folders.
 * @f: any window of the editor.
 *
 * What the user gets: a run that made empty folders leaves none behind r, and a folder that stays, for a file of
 * his, one git does not show, or because it may be his own, is named and not passed over.  Such a folder keeps
 * all that is in it.
 */
static void ws_left_folders_go(FENSTER *f)
{
 int rootfd = open(ck_rdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC), i;
 int went[WS_REMAINS_NAMED], gone = 0;
 WpeSeen look;
 WsLeftFolders l;
 mode_t bits;

 if (rootfd < 0) return;
 if (ck_back_way == WS_BACK_REVERTED) {
  ws_left_folders_come(f, rootfd);
  close(rootfd);
  return;
 }
 ws_left_folders_find(&l);
 for (i = l.n - 1; i >= 0; i--) {
  int top = ws_left_folder_top(&l, i);

  if (l.held[top] || !ws_left_folder_goes(rootfd, l.folder[i].path) || top != i) continue;
  if (gone < WS_REMAINS_NAMED) went[gone] = i;
  gone++;
 }
 ws_left_folders_named(f, &l, went, gone);
 ws_old_folders_make(f, rootfd);
 for (i = 0; i < l.n; i++)
  if (ws_left_folder_top(&l, i) == i && ws_bits_folder_now(l.folder[i].path, &bits, &look)) ws_folder_stays(l.folder[i].path);
 free(l.folder);
 free(l.held);
 close(rootfd);
}

/** ws_text_is_the_runs_own - Did the assistant write itself what is at this path now?  In a way back the list has it from the first revert. */
static int ws_text_is_the_runs_own(const char *path)
{
 const WpeKeptFile *k = ck_back_way ? wpe_kept_find(&ck_kept, path) : NULL;
 WsIdent now;
 size_t size;

 if (ck_back_way) return k && k->own_text;
 if (ck_mode == WS_CK_KEPT) return 0;
 ws_ident_take(path, &now, &size);
 return now.what == WS_ID_FILE && wpe_ckrec_is_wrote(ck_rec, path, now.sha);
}

/** ws_hand_test_hold - A test stops the editor right before the first file is written: in r, the way back, or the revert after it. */
static void ws_hand_test_hold(void)
{
 if (ck_back_way == WS_BACK_REVERTED) wpe_ai_mock_hold("in-hand-back");
 else if (ck_back_way) wpe_ai_mock_hold("in-hand-again");
 else wpe_ai_mock_hold("in-hand");
}

/** ws_revert_and_note - Put one file back (ws_revert_path, whose result it returns) and keep the way back. */
static int ws_revert_and_note(FENSTER *f, const char *path, WpeCkVerdictKind kind)
{
 const WpeKeptFile *from = ck_mode == WS_CK_KEPT ? wpe_kept_find(&ck_kept, path) : NULL;
 int his_files = ws_heap_his;
 int writes = kind != WPE_CK_CREATED && kind != WPE_CK_BITS;      /* an old text is written there */
 WpeKeptFile way;
 WsIdent was, is;
 char *text;
 size_t len, size;
 int rc, owed = 0;

 ws_ways_to(path);
 ws_back_before(path, kind, &way, &text, &len);
 way.own_text = ws_text_is_the_runs_own(path);
 way.his_over = from && from->his_back;      /* his file is back now: a revert of this finds it there */ ws_heap_took = ws_heap_stopped = 0;
 if (writes) {
  ws_ident_take(path, &was, &size);
  owed = ws_is_owed(path);
  ws_hand_say(ws_workspace_rel(path));
  ws_hand_test_hold();
 }
 rc = ws_revert_path(f, path, kind);
 if (writes) {
  if (rc == 0) ws_half_drop(path);
  else if (rc != WS_REVERT_KEPT) {
   ws_ident_take(path, &is, &size);
   if (owed || is.what != was.what || strcmp(is.sha, was.sha) != 0) {
    if (ck_back_way) ws_back_hold_cut(f, from, &way, text, len);
    else ws_half_note(path);
   }
  }
  ws_hand_say(WS_HAND_NONE);
 }
 ws_remains_fresh = 0;
 way.his_back = ws_heap_his > his_files ? (int)ws_heap_his_last : 0;
 if (rc != 0 && ck_back_way != WS_BACK_REVERTED) ws_remains_add(path, kind == WPE_CK_CREATED, 1);
 if (rc == 0 && kind == WPE_CK_CREATED) ws_made_folders_go(path);
 if (rc == 0 && owed) ws_back_other_side(path);      /* what stood there was half a text: no way leads back to it */
 else if (rc == 0) ws_back_after(f, &way, text, len);
 if (rc == 0) ws_rest_refresh(path);
 free(text);
 return rc;
}

/** ws_is_linked_in - Did the run link this new file in from a place where it still has a name?  Said by the list, or by the look. */
static int ws_is_linked_in(const char *path)
{
 const WpeKeptFile *k = wpe_kept_find(&ck_kept, path);

 return k ? k->linked_in : wpe_ckrec_is_linked_in(ck_rec, path);
}

/** ws_back_too_large - Name, before he answers, the files whose text r would take away for good. */
static void ws_back_too_large(FENSTER *f, const ws_change *c, int n)
{
 char line[WPE_PATH_SIZE + 32];
 struct stat st;
 int i, said = 0;

 for (i = 0; i < n; i++) {
  if (i > 0 && strcmp(c[i].path, c[i - 1].path) == 0) continue;
  if (c[i].kind == WPE_CK_BITS || wpe_ckrec_kind_is_kept(c[i].kind) || lstat(c[i].path, &st) != 0) continue;
  if (S_ISREG(st.st_mode) && st.st_size <= WPE_AI_BEFORE_IMAGE_MAX) continue;
  if (c[i].kind == WPE_CK_CREATED && ws_basket_wanted() && !ws_is_linked_in(c[i].path)) continue;      /* it comes back from the wastebasket */
  if (!said) wpe_ai_message("[AI] r cannot be taken back for:", f);
  said = 1;
  WPE_FMT_SHOWN(line, S_ISREG(st.st_mode) ? "   (too large) %s" : "   (no plain file) %s", ws_path_under_root(c[i].path, ck_dir));
  wpe_ai_message(line, f);
 }
}

/* ---- what his reverts left ------------------------------------------------
   "ALL" is a statement about the files as they are after r, not about the rows r had: what is still there is
   counted and named.  The way back takes the checkpoint's place, and nobody can compare with that any more, so
   this list outlives it. */
typedef struct { char *path; int made, said; } WsRemains;

static WsRemains *ws_remains;
static int     ws_remains_n;
static int     ws_remains_unseen;       /* places nobody could look into */

/** ws_remains_forget - Another checkpoint takes the place. */
static void ws_remains_forget(void)
{
 int i;

 ws_stays_forget();
 for (i = 0; i < ws_remains_n; i++) free(ws_remains[i].path);
 free(ws_remains);
 ws_remains = NULL;
 ws_remains_n = ws_remains_unseen = ws_remains_fresh = 0;
}

/** ws_remains_add - This file still holds something of the run.  @made: the run made it; @said: the pane has named it.  Without memory for it a place counts as not seen. */
static void ws_remains_add(const char *path, int made, int said)
{
 WsRemains *grown;
 int i;

 for (i = 0; i < ws_remains_n; i++) if (strcmp(ws_remains[i].path, path) == 0) return;
 grown = realloc(ws_remains, ((size_t)ws_remains_n + 1) * sizeof *grown);
 if (grown) {
  ws_remains = grown;
  grown[ws_remains_n].made = made;
  grown[ws_remains_n].said = said;
  grown[ws_remains_n].path = ws_strdup(path);
 }
 if (!grown || !grown[ws_remains_n].path) ws_remains_unseen++;
 else ws_remains_n++;
}

/** ws_is_as_put_back - Is a file as the revert left it?  Each one is read, for that its text is all there is to tell. */
static int ws_is_as_put_back(const WpeKeptFile *k)
{
 WsIdent now;
 size_t size;

 if (k->what == WPE_KEPT_BITS) return 1;            /* its text was not touched */
 ws_ident_take(k->path, &now, &size);
 if (k->gone) return now.what == WS_ID_GONE;
 return now.what == (k->link ? WS_ID_LINK : WS_ID_FILE) && strcmp(now.sha, k->after) == 0;
}

/** ws_stays_for_another - Does this folder stay for a file in the list, or for a folder in it that stays itself? */
static int ws_stays_for_another(char *folder)
{
 WpeSeen look;
 mode_t bits;
 int i;

 for (i = 0; i < ws_remains_n; i++) if (ws_nearest_above(&folder, 1, ws_remains[i].path)) return 1;
 for (i = 0; i < ws_stays_n; i++)
  if (strcmp(ws_stays[i], folder) != 0 && ws_nearest_above(&folder, 1, ws_stays[i]) && ws_bits_folder_now(ws_stays[i], &bits, &look)) return 1;
 return 0;
}

/**
 * ws_remains_folders - The folders the run made that are still there.
 *
 * What the user gets: a folder that stays because of something of his in it, which may be an empty folder that no
 * review can show, is named.  One that stays for a file that is in the list is not counted a second time.
 */
static void ws_remains_folders(void)
{
 WpeSeen look;
 mode_t bits;
 int i;

 for (i = 0; i < ws_stays_n; i++)
  if (ws_bits_folder_now(ws_stays[i], &bits, &look) && !ws_stays_for_another(ws_stays[i])) ws_remains_add(ws_stays[i], 1, 0);
 ws_stays_forget();
}

/**
 * ws_remains_look - Complete the list of what is left of the run, now that his files were put back.
 *
 * What a revert did not put back is in it already (ws_revert_and_note), and a folder it opened was read before the
 * rest went on.  Two more can be there: a file he kept with y, for his answer takes it out of the review and not out
 * of the workspace; and a file that somebody wrote again after it was put back.  The rest of the tree is not read:
 * the rows and his answers are all that the run changed.
 */
static void ws_remains_look(void)
{
 const WpeKeptFile *k;
 int i;

 if (ws_remains_fresh) return;
 if (!ck_back_way) ws_remains_unseen = wpe_ckrec_unseen(ck_rec);
 for (i = 0; i < ws_answered_n; i++) {
  k = wpe_kept_find(&ck_kept, ws_answered[i].path);
  if (ws_answered_holds(ws_answered[i].path)) ws_remains_add(ws_answered[i].path, k && k->what == WPE_KEPT_MADE, 0);
 }
 for (i = 0; i < ws_back.n; i++)
  if (!ws_is_as_put_back(&ws_back.file[i])) ws_remains_add(ws_back.file[i].path, ws_back.file[i].gone, 0);
 ws_remains_folders();
 ws_remains_fresh = 1;
 wpe_ai_trace("changeset left after the revert files=%d unseen=%d", ws_remains_n, ws_remains_unseen);
}

/** ws_remains_name - Name in the pane what is still there of the run.  Return: how many files; one the run made that is gone is none. */
static int ws_remains_name(FENSTER *f)
{
 struct stat st;
 char *line;
 int i, left = 0, unsaid = 0;

 for (i = 0; i < ws_remains_n; i++) {
  if (ws_remains[i].made && lstat(ws_remains[i].path, &st) != 0 && errno == ENOENT) continue;
  left++;
  if (ws_remains[i].said || ++unsaid > WS_REMAINS_NAMED) continue;
  line = wpe_fmt_dup("Not put back: %s still has what the run left, or a later change.", ws_remains[i].path);
  if (line) wpe_ai_pane_error(f, line);
  free(line);
 }
 if (unsaid > WS_REMAINS_NAMED) {
  line = wpe_fmt_dup("Not put back: %d more files.", unsaid - WS_REMAINS_NAMED);
  if (line) wpe_ai_pane_error(f, line);
  free(line);
 }
 return left;
}

/**
 * ws_back_owe - The list that just took the place holds his text of a file left half written: it is a review he owes.
 * @f: any window of the editor.
 *
 * What the user gets: that list and its copies are on disk, a does not give them up, the next start offers them, and
 * r puts his text back once it can be written.
 */
static void ws_back_owe(FENSTER *f)
{
 ws_back_cut = 0;
 ck_back_way = 0;
 ck_seen = 0;
 ws_hand_known = 1;
 ws_hand_lost = ws_hand_torn = 0;
 WPE_FMT_SHOWN(ws_hand_cut, "%s", "");
 ws_hand_say(WS_HAND_NONE);
 ws_kept_write(f, WS_LOOK_KEEP_ALL);
}

/**
 * ws_back_begin - The review is over and files were put back: hold the way back in the checkpoint's place.
 * @f: any window of the editor.
 *
 * What the user gets: Alt-A O offers it until his next task takes a checkpoint
 * or he leaves the editor.  It is no review he owes: nothing waits for it and
 * nothing asks for it.  Not so after a write of a way back that failed half
 * way (ws_back_owe).
 * Return: 1 when there is a way back, 0 when nothing was put back.
 */
static int ws_back_begin(FENSTER *f)
{
 WpeCkRecord *fresh;
 int i;

 if (ws_back.n == 0) return 0;
 fresh = ws_new_record();
 if (!fresh) return 0;
 if (ck_back_way != WS_BACK_REVERTED) ws_remains_look();      /* the last moment the checkpoint can tell */
 for (i = 0; i < ws_remains_n; i++) ws_remains[i].said = 0;    /* the next revert names them for itself */
 if (ws_back_cut) wpe_kept_free(&ck_kept);      /* the list on disk has his texts, and may be the last that could be written */
 else ws_kept_forget();
 ws_answered_forget();
 ws_hash_forget();
 ws_store_drop();
 wpe_ckrec_free(ck_rec);
 ck_rec = fresh;
 wpe_ckrec_hold_root(ck_rec, ck_dir);
 ck_kept = ws_back;
 memset(&ws_back, 0, sizeof ws_back);
 ck_mode = WS_CK_KEPT;
 ck_seen = 1;
 ck_places_said = 0;
 ck_back_way = ck_back_way == WS_BACK_REVERTED ? WS_BACK_BROUGHT : WS_BACK_REVERTED;
 ws_look_stale();
 if (ws_back_cut) ws_back_owe(f);
 ws_ck_settle();                      /* nothing waits: the folder goes with the next checkpoint or the editor */
 wpe_ai_trace("changeset way back files=%d way=%d", ck_kept.n, ck_back_way);
 return 1;
}

/** wpe_ai_changeset_back - See we_ai.h. */
int wpe_ai_changeset_back(int *brought)
{
 *brought = ck_back_way == WS_BACK_BROUGHT;
 return ck_back_way ? ck_kept.n : 0;
}

/** wpe_ai_changeset_no_run - See we_ai.h. */
void wpe_ai_changeset_no_run(void)
{
 if (!ck_mode || ck_mode == WS_CK_KEPT) return;
 wpe_ai_trace("changeset dropped: nothing of the assistant ran");
 ws_ck_abandon();
 ck_clear();
}

/** wpe_ai_changeset_back_over - See we_ai.h. */
void wpe_ai_changeset_back_over(void)
{
 if (!ck_back_way) return;
 wpe_ai_trace("changeset way back over");
 wpe_ai_checkpoint_end();
 ck_clear();
}

/** ws_bits_wanted - The bits a file had and those the run left it, from the review's look or from the kept list.  Return: 1, or 0. */
static int ws_bits_wanted(const char *path, mode_t *was, mode_t *left)
{
 const WpeKeptFile *k = ck_mode == WS_CK_KEPT ? wpe_kept_find(&ck_kept, path) : NULL;
 const WsBitsRow *row = ck_mode == WS_CK_KEPT ? NULL : ws_bits_row_of(path);

 if (row) {
  *was = row->was;
  *left = row->left;
  return 1;
 }
 if (!k || k->mode == WPE_KEPT_NO_MODE || k->left == WPE_KEPT_NO_MODE) return 0;
 *was = (mode_t)k->mode;
 *left = (mode_t)k->left;
 return 1;
}

/**
 * ws_revert_folder_bits - A folder is owed the bits it had before the run: it gets them when the revert is over.
 * @f: any window of the editor; @path: the folder; @look: the look it was judged by; @was: the bits.
 * Return: 0, or -1 when the system does not let him change it (said in the pane).
 */
static int ws_revert_folder_bits(FENSTER *f, const char *path, const WpeSeen *look, mode_t was)
{
 WpeModeKept kept;
 mode_t has = wpe_seen_mode(look) & WS_MODE_BITS;
 int err, closed = ws_folder_is_closed(path), nobodys = ws_folder_was_nobodys(path, look);
 int held = wpe_ways_find(&ws_ways, path) != NULL;

 if (!held) {                                     /* its own bits, as a question whether he may change them */
  err = ws_revert_opens(path, look, has, &kept);
  if (err != 0) return ws_revert_failed(f, "restore the permissions of", path, strerror(err));
 }
 if (ws_way_note(path, has, was) != 0) return ws_revert_failed(f, "restore the permissions of", path, strerror(ENOMEM));
 if (!held) wpe_ways_find(&ws_ways, path)->untouched = nobodys;
 if (closed) ws_opened_add(path, nobodys);        /* f: nobody has read what is in it */
 wpe_ai_trace("changeset revert bits %s %04o", path, (unsigned)was);
 return 0;
}

/** ws_bits_are_back - Has a file the bits it had before the run? */
static int ws_bits_are_back(const char *path)
{
 WpeSeen look;
 mode_t was, left, now;

 if (ws_is_new_closed(path)) return 0;
 return !ws_bits_wanted(path, &was, &left) || !ws_bits_object_now(path, &now, &look) || now == was;
}

/**
 * ws_revert_new_closed - A folder the run made and closed: nobody has seen what is in it.
 * @f: any window of the editor; @path: the folder.  Return: WS_REVERT_KEPT from r, which leaves it; else as ws_revert_folder_bits.
 *
 * What the user gets: r takes nothing away that the review did not show.  His n for the folder itself (f) opens it, and
 * the review comes again with its files; one with nothing in it goes at once.
 */
static int ws_revert_new_closed(FENSTER *f, const char *path)
{
 char in_it[WPE_PATH_SIZE];
 WpeSeen look;
 mode_t now;
 int rc;

 if (!ws_one_answer || !ws_folder_bits_raw(path, &now, &look)) return WS_REVERT_KEPT;
 rc = ws_revert_folder_bits(f, path, &look, now | S_IRWXU);
 if (rc == 0 && WPE_FMT_WHOLE(in_it, "%s/.", path) == WPE_FMT_OK) ws_made_folders_go(in_it);
 return rc;
}

/**
 * ws_revert_text_stays - Say that r gave a file its permissions back and left its text, which was written after the run.
 * @f: any window of the editor; @path: the file.  Return: WS_REVERT_KEPT.
 */
static int ws_revert_text_stays(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("%s has its permissions back.  Its text may have been changed since the run ended: it stays.", path);

 if (line) wpe_ai_pane_error(f, line);
 free(line);
 wpe_ai_trace("changeset revert left the text of %s: changed since the run ended", path);
 return WS_REVERT_KEPT;
}

static int ws_text_unread;       /* the text r is about to put back stands in the place of one nobody could read */

/**
 * ws_revert_bits - Put the permission bits of a file back, while it has those the run left.
 * @f: any window of the editor; @path: the file.
 * Return: 0 when it has the bits it had, -1 when it keeps the others (said in the pane), WS_REVERT_KEPT when its text stays.
 *
 * What the user gets: a script runs again, a private file is private again, and a file the run made unreadable
 * can be read: the file need not be opened for it.  Two names of one file are put right by the first.  Bits he
 * set himself since are his.  A setuid the run gave goes too.
 */
static int ws_revert_bits(FENSTER *f, const char *path)
{
 WpeModeKept kept;
 WpeSeen look;
 mode_t was, left, now;
 int err, closed = ws_bits_forbid_reading(path), unread = ck_mode == WS_CK_GIT && closed;
 int his_text = closed && ws_is_written_since(path);      /* asked before the revert changes it */

 if (ws_is_new_closed(path)) return ws_revert_new_closed(f, path);
 if (!ws_bits_wanted(path, &was, &left)) return 0;
 if (ws_revert_root_refused(f, "restore", path) != 0) return -1;
 if (strcmp(path, ck_dir) != 0 && (!ws_workspace_rel(path) || !ws_folders_stay_in_tree(path)))
  return ws_revert_failed(f, "restore the permissions of", path, WS_FOLDER_LINK);
 if (!ws_bits_object_now(path, &now, &look)) return ws_revert_left_since(f, path);
 if (now == was) return 0;
 if (now != left) return ws_revert_left_since(f, path);
 if (wpe_seen_kind(&look) == S_IFDIR) return ws_revert_folder_bits(f, path, &look, was);
 err = wpe_write_put_bits_back(path, &look, was, &kept);
 if (err != 0) return ws_revert_failed(f, "restore the permissions of", path, strerror(err));
 wpe_ai_trace("changeset revert bits %s %04o", path, (unsigned)was);
 if (his_text && unread) return ws_revert_text_stays(f, path);      /* without git its text has a row of its own */
 if (closed && !his_text) ws_left_folder_note(path);      /* the revert's own change of it is not his */
 if (unread && ws_is_his_in_its_place(path, 0) != WS_HIS_NO)
  return ws_revert_his_stays(f, path, "could not be read, so the review had not shown its text");
 if (!unread || ws_bits_forbid_reading(path) || !ws_bits_tracked(path, &now)) return 0;
 ws_text_unread = 1;
 err = ws_revert_and_note(f, path, WPE_CK_STAYED);      /* nobody could see whether the run wrote to it: its text goes back too */
 ws_text_unread = 0;
 return err;
}

/* ---- what the review has shown -------------------------------------------
   r takes a file away only when a row of the review named it.  It opens folders the run had closed, and what it meets
   in them nobody has seen: a new file there can be the run's, or one of his that the run moved in, and neither its
   times nor the folder's tell which.  Such a file stays, and is named and counted.  An old text the checkpoint holds is
   put back all the same, and the pane names the file: the way back has the text that was there. */
static struct {
 char **name;             /* sorted; the files of the rows, and the new files git ignores that were there to be seen */
 int    n, cap;
 int    on;               /* 1 while r is at work: an answer about one file is about a file he was shown */
 int    met;              /* ignored files met in the folders r opened: they have no row */
} ws_shown;

/** ws_shown_forget - r is over. */
static void ws_shown_forget(void)
{
 wpe_ai_free_list(ws_shown.name, ws_shown.n);
 memset(&ws_shown, 0, sizeof ws_shown);
}

/** ws_shown_take - r begins: what did the review show?  @c/@n: its rows. */
static void ws_shown_take(const ws_change *c, int n)
{
 const char **made;
 int i, ignored = ck_mode == WS_CK_KEPT ? 0 : wpe_ckrec_ignored_made(ck_rec, &made);

 ws_shown_forget();
 for (i = 0; i < n; i++) if (i == 0 || strcmp(c[i].path, c[i - 1].path) != 0) ws_list_push(&ws_shown.name, &ws_shown.n, &ws_shown.cap, ws_strdup(c[i].path));
 for (i = 0; i < ignored; i++) ws_list_push(&ws_shown.name, &ws_shown.n, &ws_shown.cap, ws_strdup(made[i]));
 for (i = 0; ck_back_way && i < ck_kept.n; i++) ws_list_push(&ws_shown.name, &ws_shown.n, &ws_shown.cap, ws_strdup(ck_kept.file[i].path));      /* ws_back_show names each */
 if (ignored > 0) free(made);
 if (ws_shown.n > 0) qsort(ws_shown.name, (size_t)ws_shown.n, sizeof *ws_shown.name, ws_bits_name_order);
 ws_shown.on = 1;
}

/** ws_was_shown - Has the review named this file? */
static int ws_was_shown(const char *path)
{
 return !ws_shown.on || (ws_shown.n > 0 && bsearch(&path, ws_shown.name, (size_t)ws_shown.n, sizeof *ws_shown.name, ws_bits_name_order) != NULL);
}

/** ws_revert_never_shown - Say that r leaves a file it met in a folder it opened.  Return: WS_REVERT_KEPT. */
static int ws_revert_never_shown(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("%s was in a closed folder, so the review had not shown it.  It stays.", path);

 if (line) wpe_ai_pane_error(f, line);
 free(line);
 wpe_ai_trace("changeset revert left %s: the review had not shown it", path);
 return WS_REVERT_KEPT;
}

/**
 * ws_is_his_in_its_place - Is the file at a tracked name one of his that the run put there?
 *
 * It has a date from before the run, so nothing shows that the run wrote it anew.  Another file than the one that was
 * there, made before the run, is his.  A text with an old date alone is a doubt: his file from another disk is a new
 * one here and can even take the number of the old one, and what the run unpacked or copied with its date looks the
 * same.  With git a text git has is not his only copy.  A file the run wrote into has a new date, and is not asked about.
 * All files of an archive have one date, so his text can even have the date and the size of the old one: @changed says
 * that the text at the name was read and is another one.  Somebody set its date back then, and it is a doubt too.
 */
static WsHis ws_is_his_in_its_place(const char *path, int changed)
{
 WpeSeen look, then;
 WpeCkWhy why;
 WpeCkThen held;
 WsHis by_text;
 int other = ck_mode == WS_CK_GIT;

 if ((ck_mode != WS_CK_GIT && ck_mode != WS_CK_SNAPSHOT) || wpe_seen_look_name(path, 0, &look) != 0) return WS_HIS_NO;
 by_text = wpe_ckrec_text_before_run(ck_rec, &look) ? WS_HIS_MAYBE : WS_HIS_NO;
 if (ck_mode == WS_CK_GIT)
  switch (ws_object_then(path, &look)) {
  case WS_OBJECT_TRACKED:      return WS_HIS_NO;
  case WS_OBJECT_TRACKED_HERE: return changed ? by_text : WS_HIS_NO;
  case WS_OBJECT_OTHER_TEXT:
  case WS_OBJECT_CANNOT_TELL:  return by_text;
  case WS_OBJECT_NOT_TRACKED:  break;
  }
 held = wpe_ckrec_then_of(ck_rec, path, &look, &then, &why);
 if (held == WPE_CK_THEN_HELD || (held == WPE_CK_THEN_LISTED && wpe_ckrec_link_then(ck_rec, path))) {
  other = wpe_seen_judge(&then, &look) == WPE_SEEN_OTHER;
  if (!other && !changed && wpe_seen_same_text_stamps(&then, &look)) return WS_HIS_NO;
 } else if (!other) return WS_HIS_NO;
 return other && wpe_ckrec_birth_before_run(ck_rec, &look) ? WS_HIS_OLDER : by_text;
}

/**
 * ws_revert_his_stays - Say that r leaves a file of his that nobody had seen in the place of another one.
 * @unshown: why the review had not shown it.  Return: WS_REVERT_KEPT.
 */
static int ws_revert_his_stays(FENSTER *f, const char *path, const char *unshown)
{
 char *line = wpe_fmt_dup("%s %s.  It has a date from before the run, which put it in the place of the file that was there: it stays.", path, unshown);

 if (line) wpe_ai_pane_error(f, line);
 free(line);
 wpe_ai_trace("changeset revert left %s: older than the run", path);
 return WS_REVERT_KEPT;
}

/**
 * ws_his_goes_to_basket - Before r writes the old text at a name, put his file that the run moved there into the wastebasket.
 * @f: any window of the editor; @path: the file; @whose: what is known of it.
 * Return: 0 when it is in there and the name is free, WS_REVERT_KEPT when it stays as it is (said), -1 when Esc stopped it (said).
 *
 * What the user gets: a command moved a file git does not have over one it has.  He wants the old one back, and his
 * own text with it: it was the only one, and the way back has it for a while only.  One that is only in doubt never
 * stays because his File Manager deletes for good: r puts it into the wastebasket all the same.
 */
static int ws_his_goes_to_basket(FENSTER *f, const char *path, WsHis whose)
{
 char leaf[WPE_PATH_SIZE];
 WpeSeen look;
 int dirfd, rc = -1;

 if (ws_revert_root_refused(f, "restore", path) != 0) return -1;
 if (whose == WS_HIS_OLDER && !ws_basket_wanted())
  return ws_revert_his_stays(f, path, "would be deleted for good, as Options > File Manager says");
 if (ws_revert_folder_open(f, "restore", path, &dirfd, leaf, sizeof leaf, 0) <= 0) return -1;
 if (wpe_seen_look_at(dirfd, leaf, 0, &look) == 0) rc = ws_take_judged(f, path, dirfd, leaf, &look, WS_TAKE_TO_BASKET);
 close(dirfd);
 if (rc != 0 && ws_heap_stopped) return -1;
 if (rc != 0) return ws_revert_his_stays(f, path, "did not go into the wastebasket");
 ws_heap_in--;                             /* it is no new file: it has a line of its own */
 ws_heap_his_add(path, whose);
 wpe_ai_trace("changeset revert put his file into the basket %s", path);
 wpe_ai_mock_hold("his-in-basket");
 return 0;
}

/** ws_his_came_back - The old text was to follow, and @rc says how that went: when it did not come, his file stands there again.  Return: @rc. */
static int ws_his_came_back(FENSTER *f, const char *path, int rc)
{
 if (rc != 0 && ws_heap_give_back(f, path) > 0) ws_heap_his_drop(--ws_heap_his);
 return rc;
}

/** ws_say_put_back_unseen - The old text took the place of one nobody had seen: the run's, or one of his that the run moved there. */
static void ws_say_put_back_unseen(FENSTER *f, const char *path)
{
 char *line = wpe_fmt_dup("%s was in a closed folder, so the review had not shown it.  Its old text is back; "
                          "take the revert back to have the other one.", path);

 if (line) wpe_ai_pane_note(f, line);
 free(line);
 wpe_ai_trace("changeset revert put back unseen %s", path);
}

/** ws_shown_met_ignored - Name and count the files git ignores that are in the folders r has opened: no row is about them. */
static void ws_shown_met_ignored(FENSTER *f)
{
 const char **made;
 int i, n = ck_mode == WS_CK_KEPT ? 0 : wpe_ckrec_ignored_made(ck_rec, &made);

 for (i = 0; i < n; i++) {
  if (ws_was_shown(made[i])) continue;
  (void)ws_revert_never_shown(f, made[i]);
  ws_remains_add(made[i], 1, 1);
  ws_shown.met++;
 }
 if (n > 0) free(made);
}

/**
 * ws_revert_path - Put one file back the way the checkpoint found it.
 * @f: any window of the editor; @path: the file to put back;
 * @kind: what the record says about it.
 *
 * Every way this can fail is said, because a revert that reports success over a
 * file that kept the change leaves the user believing the workspace is clean:
 * the workspace's own tool refusing the restore (git's sentence is the reason,
 * not an errno), a directory that will not let a created file go, a copy that
 * could not be written back, and a checkpoint that holds no before image of the
 * file at all.  A file the record says was moved, linked, replaced or removed
 * with no copy is not touched: it is WS_REVERT_KEPT, and the pane has said why.
 * Nor is a new file that no row of the review named (ws_was_shown).
 * Return: 0 when the file is back, -1 when it kept the change, WS_REVERT_KEPT
 * when it was left alone on purpose.
 */
static int ws_revert_path(FENSTER *f, const char *path, WpeCkVerdictKind kind)
{
 int rc = 0, take_away = kind == WPE_CK_CREATED, image;
 WsHis his;
 if (ws_is_run_backup(path)) return 0;      /* the price of a write, not the run's work */
 if (kind == WPE_CK_BITS) return ws_revert_bits(f, path);
 if ((take_away || wpe_ckrec_kind_is_kept(kind)) && !ws_was_shown(path)) return ws_revert_never_shown(f, path);
 if (wpe_ckrec_kind_is_kept(kind)) return WS_REVERT_KEPT;
 if (ws_is_written_since(path))              /* since its row was shown */
  return ws_revert_left_since(f, path);
 his = take_away || ws_half_is(path) ? WS_HIS_NO : ws_is_his_in_its_place(path, !ws_text_unread);
 if (his != WS_HIS_NO && !ws_was_shown(path)) return ws_revert_his_stays(f, path, "was in a closed folder, so the review had not shown it");
 if (his) rc = ws_his_goes_to_basket(f, path, his);
 if (rc != 0) return rc;
 if (!take_away && ws_record_has_link(path)) rc = ws_revert_link(f, path);
 else if (!take_away && wpe_ckrec_may_restore(ck_rec, path, &image)) rc = ws_revert_image(f, path);
 else if (ck_mode == WS_CK_GIT) rc = ws_revert_git(f, path, take_away);
 else if (ck_mode == WS_CK_SNAPSHOT) rc = ws_revert_snapshot(f, path, take_away);
 else if (ck_mode == WS_CK_KEPT) rc = ws_revert_kept(f, path);
 if (his) rc = ws_his_came_back(f, path, rc);
 if (rc != 0) return rc;
 if (!ws_was_shown(path)) ws_say_put_back_unseen(f, path);
 if (!take_away) ws_reload_window(f, path);
 wpe_ai_trace("changeset revert %s", path);
 return 0;
}

/** ws_still_closed - The first folder the look was refused at, that could be entered at the checkpoint and cannot be now; or NULL. */
static const char *ws_still_closed(void)
{
 const WpeCkNote *now;
 int i, n = wpe_ckrec_notes(ck_rec, WPE_CK_NOW, &now);

 for (i = 0; i < n; i++)
  if (now[i].why == WPE_CK_WHY_REFUSED && now[i].where && !ws_note_was_there(&now[i]) && ws_folder_is_closed(now[i].where)) return now[i].where;
 return NULL;
}

/**
 * ws_say_last_line - Say what a revert did, in the window the review speaks through.
 * @f: any window of the editor; @failed: files that could not be put back;
 * @kept: files left where the run put them on purpose; @unseen: places not seen.
 *
 * The review's last line is what the user believes about the workspace, so it
 * says "ALL changes reverted" only when a look at the files as they are now
 * finds nothing of the run (ws_remains_look), nothing failed, nothing was kept and
 * nothing was left unseen; the pane holds each file's name and the reason.
 */
static void ws_say_last_line(FENSTER *f, int failed, int kept, int unseen, int saved)
{
 char line[WPE_CK_SENTENCE_MAX];
 const char *closed = unseen > 0 ? ws_still_closed() : NULL;

 if (ck_back_way) unseen = ws_remains_unseen;
 if (failed == 0 && kept == 0 && saved == 0) {
  ws_remains_look();
  kept = ws_remains_name(f);
  if (ws_remains_unseen > unseen) unseen = ws_remains_unseen;
 }
 if (!ck_back_way && (ck_folders_undated || ck_folders_unreached)) {
  wpe_ai_pane_note(f, "Not every folder could be reached or dated: an empty folder the run made may be left.");
  unseen++;
 }
 if (closed) wpe_ckrec_last_line_closed(line, sizeof line, ws_path_under_root(closed, ck_dir), failed);
 else wpe_ckrec_last_line(line, sizeof line, failed, kept, unseen, saved);
 wpe_ai_message(line, f);
}

/**
 * ws_say_kept_unseen - Say how many files a review stopped asking about.
 * @f: any window of the editor; @left: how many files were never answered.
 *
 * Backing out of a per-file question leaves the files as the run wrote them,
 * which is the right outcome but not a visible one: without a count the user
 * cannot tell afterwards how much of the changeset went unreviewed.  The line
 * names the count and no path, so it fits the Messages window the review speaks
 * through at its narrowest.
 */
static void ws_say_kept_unseen(FENSTER *f, int left)
{
 char line[200];
 if (left <= 0) return;
 snprintf(line, sizeof line, "[AI] Esc: %d file%s left for later",
          left, left == 1 ? "" : "s");
 wpe_ai_message(line, f);
}

/**
 * ws_files_left - How many files a review backed out of never had their answer.
 * @c/@n: the changeset; @from: the entry the review stopped at, included;
 * @seen/@ns: the files the review had already asked about, the current one
 * among them.
 *
 * One file can carry several rows (a row per hunk), and the count the user is
 * told is a count of files, not of rows.  The file the review was asking about
 * is part of it, since a question backed out of was never answered; a file
 * answered earlier whose later hunk still lies ahead is not, since its answer
 * covered the whole file.
 */
static int ws_files_left(ws_change *c, int n, int from, char **seen, int ns)
{
 char **l = NULL; int nl = 0, cap = 0, i;
 ws_list_push(&l, &nl, &cap, ws_strdup(c[from].path));
 for (i = from + 1; i < n; i++)
  if (!ws_list_has(seen, ns, c[i].path) && !ws_list_has(l, nl, c[i].path))
   ws_list_push(&l, &nl, &cap, ws_strdup(c[i].path));
 wpe_ai_free_list(l, nl);
 return nl;
}

/**
 * ws_path_under_root - The spelling a Messages row names a file by.
 * @path: the file, absolute as the changeset holds it; @root: the workspace root.
 *
 * A row is read in a window that is 38 columns wide in the default layout, and
 * an absolute path fills it on its own: the user sees a fragment of a temporary
 * directory where the line and the counts should be.  Naming the file the way a
 * compiler run from the root names it leaves room for both, and matches the
 * spelling the rest of the editor's output uses.  Only the row is spelled this
 * way; the list the Next/Prev-Error keys walk keeps the absolute path, so a jump
 * opens the file it always opened.  A file outside the root has no shorter
 * spelling and keeps its absolute one.
 * Return: @path's tail under @root, or @path itself when it is not under it.
 */
static const char *ws_path_under_root(const char *path, const char *root)
{
 size_t rl = strlen(root);
 if (rl && !strncmp(path, root, rl) && path[rl] == '/') return path + rl + 1;
 return path;
}

/* The words of the question "does this repository sign its commits with
   ssh?": git itself reads commit.gpgsign as a boolean (true, yes, on, 1, a
   bare key) and answers true or false, and names gpg.format. */
#define WS_SIGN_SETTINGS_FMT \
 "cd %s || exit 3; " \
 "S=$(" WS_GIT_WORD " config --type=bool --get commit.gpgsign 2>/dev/null); R=$?; [ $R -le 1 ] || exit 3; " \
 "F=$(" WS_GIT_WORD " config --get gpg.format 2>/dev/null); R=$?; [ $R -le 1 ] || exit 3; " \
 "echo sign=\"$S\"; echo format=\"$F\""
#define WS_SIGN_KEY      "sign="
#define WS_SIGN_FORMAT_KEY "format="
#define WS_SIGN_ON       "true"
#define WS_SIGN_SSH      "ssh"
#define WS_SIGN_WORD_MAX 128

/**
 * ws_sign_kind_of - The kind of signing the two settings of a repository name.
 * @sign: commit.gpgsign as git prints a boolean ("true", "false" or "" when unset); @format: gpg.format.
 * Return: WPE_CONTAIN_SIGN_SSH, WPE_CONTAIN_SIGN_GPG or WPE_CONTAIN_SIGN_NONE.
 */
static int ws_sign_kind_of(const char *sign, const char *format)
{
 if (strcmp(sign, WS_SIGN_ON) != 0) return WPE_CONTAIN_SIGN_NONE;
 return strcmp(format, WS_SIGN_SSH) == 0 ? WPE_CONTAIN_SIGN_SSH : WPE_CONTAIN_SIGN_GPG;
}

/**
 * ws_commit_signing_read - Ask git for the two settings that say how this repository signs.
 * @q: the shell-quoted repository folder; @sign/@format/@sz: receive the two values.
 * Return: YES when both were read, else the reply of a git that did not answer.
 */
static WsGitReply ws_commit_signing_read(const char *q, char *sign, char *format, size_t sz)
{
 char cmd[WS_GIT_COMMAND_SIZE(1)], *out;
 int status = 0;
 WsGitReply reply;

 if (ws_git_fmt(cmd, sizeof cmd, WS_SIGN_SETTINGS_FMT, q) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 out = ws_git_run(WS_GITQ_SIGNING, cmd, &status, WS_GIT_KIND_READ, WPE_CONTAIN_SIGN_NONE);
 reply = ws_git_reply_of_done(status);
 if (reply == WS_GIT_YES &&
     (ws_line_value(out, WS_SIGN_KEY, sign, sz) != 0 || ws_line_value(out, WS_SIGN_FORMAT_KEY, format, sz) != 0))
  reply = WS_GIT_UNANSWERED;
 free(out);
 return reply;
}

/**
 * ws_commit_signing - How does git sign this repository's commits?
 * @q: the shell-quoted repository folder.
 *
 * Only a signed commit needs an agent, and which one decides what the commit
 * is shown: the ssh agent's socket for ssh, gpg's folder and agent otherwise.
 * Every other commit and every stage runs without any.
 *
 * A repository whose settings could not be read (the sandbox would not start, git did not answer) is
 * taken as one that does not sign: the commit is made unsigned, as it has always been.  This is the one
 * place that reads it so, and the trace names the unread question (git question signing).
 * Return: WPE_CONTAIN_SIGN_SSH, WPE_CONTAIN_SIGN_GPG or WPE_CONTAIN_SIGN_NONE.
 */
static int ws_commit_signing(const char *q)
{
 char sign[WS_SIGN_WORD_MAX], format[WS_SIGN_WORD_MAX];

 if (ws_commit_signing_read(q, sign, format, sizeof sign) != WS_GIT_YES) return WPE_CONTAIN_SIGN_NONE;
 return ws_sign_kind_of(sign, format);
}

/* ---- the user's hooks at `c`, in a private copy ------------------------------------------
   The hooks run in the hooks form of the sandbox (we_contain.h): the work
   tree and the git folder are both shown as overlays, writable, and dropped
   when the run ends, so nothing a hook writes (the index, refs, reflogs,
   state files like MERGE_HEAD, the stash, objects) reaches the real ones.
   The run stages the listed files and makes the commit there, as the user's
   own `git commit` would, and leaves three files in the run's scratch folder:
   the tree HEAD held before the hooks' work (the listed bytes) and the tree
   after, and, when they differ, what the hooks changed.  The editor reads
   those, shows the changes as a diff made from the bytes themselves, and the
   user chooses: apply the changes to the project (written by the editor's
   own write owner) and commit them, or commit without them.  The real commit
   is then made by the editor with hooks off, from the bytes the review
   listed plus the changes the user chose. */

/** One path of the commit: where it is on the disk and where the stage and git name it. */
typedef struct {
 char          *rel;        /* below the workspace: how the user's rows name it */
 char          *top;        /* below the repository's top: how git names it */
 char          *full;       /* the path on the disk, NULL for a file the hooks made */
 const WsIdent *id;         /* what the review recorded, NULL for a file the hooks made */
 int            gone;       /* the path is removed */
 int            added;      /* a file git may refuse as ignored (not a tracked edit) */
 int            left_out;   /* not in the commit: ignored by the user's .gitignore, or untracked before the run */
 int            before_run; /* left_out because the file existed, untracked or ignored, before the run */
 int            doubt;      /* left_out because the review lists it as maybe his: "changed since", "by it or by you" */
 int            half;       /* left_out as the others in doubt, because a failed r left it: it may be half written */
 int            never_in;   /* left_out because it is removed and the last commit does not hold it: nothing to commit */
} WsStageEntry;

/** The stage: a held room and the paths the commit holds (made in the section "the stage" below). */
typedef struct {
 WpeContainRoom room;
 WsStageEntry  *e;
 int            n;
 int            modes_out;  /* rows about bits git does not keep: said, not staged */
 char           prefix[WPE_PATH_SIZE];
 size_t         total;
} WsStage;

#define WS_COMMIT_LINE_MAX   200     /* the longest line shown whole */
#define WS_HOOK_SAID_LINES   12      /* the most lines of a refusing hook's output shown in Messages */
#define WS_HOOK_OUT_MAX      (2 * 1024 * 1024)   /* the most bytes of the hooks' changes the editor reads back */
#define WS_HOOK_RESULT_MAX        ((size_t)8 << 20)   /* the most one answer of the hooks' run is read to */
#define WS_COMMIT_SUFFIX_RAW      "raw"         /* git's raw difference of what the hooks left against the tree they started from, NUL separated */
#define WS_COMMIT_SUFFIX_BLOBS    "blobs"       /* the old and new bytes of each changed file, as git cat-file prints them */
#define WS_COMMIT_SUFFIX_MSG      "msg"         /* the message of the copy's commit, as the hooks left it */
#define WS_MODE_PLAIN             0100644       /* git's mode of a plain file: the room's modes only make the editor refuse */
#define WS_MODE_EXEC              0100755

/** Where HEAD stands: the commit and its tree. */
typedef struct {
 char head[WS_OBJECT_ID_ROOM];
 char tree[WS_OBJECT_ID_ROOM];
 char parent[WS_OBJECT_ID_ROOM];
 char sym[WPE_PATH_SIZE];
 char prefix[WPE_PATH_SIZE];       /* the workspace's folder below the repository's top, "" at the top, with its slash */
} WsCommitWhere;

/* Each value is taken by its own command, and a value git does not have (exit 1: no commit yet, no parent,
   a detached HEAD) is an empty one; any other failure ends the line 3, so a git that failed is never
   an answer that HEAD is empty. */
#define WS_WHERE_VALUE_END " 2>/dev/null); R=$?; [ $R -le 1 ] || exit 3; "
#define WS_COMMIT_WHERE_FMT \
 "cd %s || exit 3; " \
 "H=$(" WS_GIT_WORD " rev-parse -q --verify HEAD" WS_WHERE_VALUE_END \
 "T=$(" WS_GIT_WORD " rev-parse -q --verify 'HEAD^{tree}'" WS_WHERE_VALUE_END \
 "P=$(" WS_GIT_WORD " rev-parse -q --verify 'HEAD^'" WS_WHERE_VALUE_END \
 "Y=$(" WS_GIT_WORD " symbolic-ref -q HEAD" WS_WHERE_VALUE_END \
 "X=$(" WS_GIT_WORD " rev-parse --show-prefix 2>/dev/null) || exit 3; " \
 "echo head=\"$H\"; echo tree=\"$T\"; echo parent=\"$P\"; echo sym=\"$Y\"; echo prefix=\"$X\""
/* The line the hooks run on.  Inside the copy: the tree the listed bytes make
   (a private index, so the user's own index is not asked), then the user's own
   stage and commit of those files, hooks on and signing off (the real commit
   signs), then what the hooks left: the tree and, when it is not the first,
   what changed between them with the old and new bytes of each file. */
#define WS_OUT_HOOKRAW   "\"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_RAW "\""
#define WS_OUT_HOOKBLOBS "\"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_BLOBS "\""
#define WS_OUT_HOOKMSG   "\"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_MSG "\""
#define WS_STAGE_FILE(leaf) "\"$" WS_ROOM_STAGE_VAR "/" leaf "\""
/* The commit's own record of its hooks: git's trace of the commit (only the top process, not a git a
   hook runs itself) is read for a hook that ran and exited non-zero, and one line is left for each.
   What the editor reads is that file, never the commit's status: a commit that failed with no hook
   refusing (a locked branch, no identity) leaves it empty. */
#define WS_COMMIT_SUFFIX_TRACE "trace"
#define WS_COMMIT_SUFFIX_HOOKEXIT "hookexit"
#define WS_OUT_HOOKEXIT "\"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_HOOKEXIT "\""
#define WS_HOOK_EXIT_AWK \
 "awk '{ s = \"\"; i = \"\"; " \
 "if (match($0, /\"sid\":\"[^\"]*\"/)) s = substr($0, RSTART + 7, RLENGTH - 8); " \
 "if (match($0, /\"child_id\":[0-9]+/)) i = substr($0, RSTART + 11, RLENGTH - 11); " \
 "if (s == \"\" || index(s, \"/\")) next; " \
 "if ($0 ~ /\"event\":\"child_start\"/ && $0 ~ /\"child_class\":\"hook\"/) h[s \" \" i] = 1; " \
 "else if ($0 ~ /\"event\":\"child_exit\"/ && h[s \" \" i] && $0 ~ /\"code\":-?[1-9]/) print \"1\" }'"
/* Attributes off, as the no-attributes form of the editor's git has them: a file the hooks changed is
   hashed as the bytes it holds, whatever a filter of the user's would store.  The words are the
   containment owner's (wpe_contain_git_noattr_words), given to the line twice after the workspace. */
#define WS_HOOK_NOATTR "%s"
/* What the hooks start from, and what they leave (the stage is the room's `in/`, read-only here):
   1 the reviewed bytes over the listed files, with the stage's modes (cp -p); 2 the removed paths
   removed; 3 B, the tree the hooks start from: the copy's own index (its stat data kept) brought up to
   the work tree, so the user's own untracked files and edits to unlisted files are in it already;
   4 the user's own stage and commit of the listed files, hooks on, signing off, as literal pathspecs
   (an option would export GIT_LITERAL_PATHSPECS into the hooks); 5 Y, what the hooks left: the copy's
   index after the commit reset to B (--reset: a hook may have forged an entry, which a plain merge
   refuses as not up to date; the matching stat data is kept), brought up to the
   work tree, and its raw difference against B with the old and new bytes of each file; 6 the message
   of the copy's commit.  The line ends with the status of step 4.
   GIT_TRACE2_EVENT is exported into the hooks for the length of step 4 (and unset after it).  That is
   harmless: the trace file is in the room's out/, read by nobody but the classifier's awk and dropped
   with the room, and a hook that rewrote it could only change the one bit the classifier keeps. */
#define WS_HOOKRUN_FMT \
 "cd %s || exit 1; T=$(" WS_GIT_WORD " rev-parse --show-toplevel) || exit 1; cd \"$T\" || exit 1; " \
 "I=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path index) || exit 1; " \
 "B=\"$" WS_ROOM_OUT_VAR "/B\"; Y=\"$" WS_ROOM_OUT_VAR "/Y\"; " \
 "ET=$(" WS_GIT_WORD " hash-object -t tree /dev/null) || exit 1; " \
 "cp -RPp \"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_TREE "/.\" . || exit 1; " \
 "if [ -s " WS_STAGE_FILE(WS_STAGE_GONE_LIT) " ]; then " WS_GIT_WORD " rm -q -f --ignore-unmatch " \
 "--pathspec-from-file=" WS_STAGE_FILE(WS_STAGE_GONE_LIT) " --pathspec-file-nul || exit 1; fi; " \
 "if [ -e \"$I\" ]; then cp \"$I\" \"$B\" || exit 1; fi; " \
 "GIT_INDEX_FILE=\"$B\" " WS_GIT_WORD " update-index -q --refresh; " \
 "GIT_INDEX_FILE=\"$B\" " WS_HOOK_NOATTR WS_GIT_WORD " -c core.autocrlf=false add -A --ignore-errors; " \
 "BT=$(GIT_INDEX_FILE=\"$B\" " WS_GIT_WORD " write-tree) || exit 1; " \
 "export GIT_TRACE2_EVENT=\"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_TRACE "\"; " \
 "{ [ ! -s " WS_STAGE_FILE(WS_STAGE_ADD_LIT) " ] || " WS_GIT_WORD " add --pathspec-from-file=" \
 WS_STAGE_FILE(WS_STAGE_ADD_LIT) " --pathspec-file-nul 2>&1; } && " \
 WS_GIT_WORD " -c commit.gpgsign=false commit -q -F " WS_STAGE_FILE(WS_STAGE_MSG_LEAF) " --pathspec-from-file=" WS_STAGE_FILE(WS_STAGE_LIST_LIT) \
 " --pathspec-file-nul 2>&1; R=$?; unset GIT_TRACE2_EVENT; " \
 WS_HOOK_EXIT_AWK " < \"$" WS_ROOM_OUT_VAR "/" WS_COMMIT_SUFFIX_TRACE "\" > " WS_OUT_HOOKEXIT "; " \
 "if [ -e \"$I\" ]; then cp \"$I\" \"$Y\" || exit 1; fi; " \
 "GIT_INDEX_FILE=\"$Y\" " WS_GIT_WORD " read-tree --reset \"$BT\" || exit 1; " \
 "GIT_INDEX_FILE=\"$Y\" " WS_GIT_WORD " update-index -q --refresh; " \
 "GIT_INDEX_FILE=\"$Y\" " WS_HOOK_NOATTR WS_GIT_WORD " -c core.autocrlf=false add -A --ignore-errors; " \
 "GIT_INDEX_FILE=\"$Y\" " WS_GIT_WORD " diff-index --cached -z --no-renames --raw \"$BT\" > " WS_OUT_HOOKRAW " || exit 1; " \
 "GIT_INDEX_FILE=\"$Y\" " WS_GIT_WORD " diff-index --cached --no-renames --raw \"$BT\" | awk '{print $3; print $4}' | " \
 WS_GIT_WORD " cat-file --batch > " WS_OUT_HOOKBLOBS " || exit 1; " \
 "if [ $R -eq 0 ]; then " WS_GIT_WORD " log -1 --format=%%B > " WS_OUT_HOOKMSG "; fi; exit $R"
#define WS_COMMIT_DIFF_NONE "[AI] (the hooks' changes could not be shown)"

/**
 * ws_commit_where - Ask git where HEAD stands.
 * @w: receives the answer.
 * Return: YES when git answered, else the reply of a git that did not.
 */
static WsGitReply ws_commit_where(WsCommitWhere *w)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(1)], *out;
 int status = 0;
 WsGitReply reply;

 memset(w, 0, sizeof *w);
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_git_fmt(cmd, sizeof cmd, WS_COMMIT_WHERE_FMT, q) != WPE_FMT_OK)
  return WS_GIT_UNANSWERED;
 out = ws_git_run(WS_GITQ_WHERE, cmd, &status, WS_GIT_KIND_PLAIN, WPE_CONTAIN_SIGN_NONE);
 reply = ws_git_reply_of_done(status);
 if (reply == WS_GIT_YES &&
     (ws_line_value(out, "head=", w->head, sizeof w->head) != 0 ||
      ws_line_value(out, "tree=", w->tree, sizeof w->tree) != 0 ||
      ws_line_value(out, "parent=", w->parent, sizeof w->parent) != 0 ||
      ws_line_value(out, "sym=", w->sym, sizeof w->sym) != 0 ||
      ws_line_value(out, "prefix=", w->prefix, sizeof w->prefix) != 0))
  reply = WS_GIT_UNANSWERED;
 free(out);
 return reply;
}

static int ws_review_key(WpeAsk *ask);
static void ws_ask_settle(FENSTER *f, WpeAsk *ask);
static void ws_say_whole(FENSTER *f, const char *text);
static char *ws_stage_bytes(WsStage *s, const char *rel, size_t *len, int *exec);
static int ws_bytes_equal(const char *a, size_t alen, const char *b, size_t blen);

/**
 * ws_say_notice - Say one line in Messages and in the pane.
 * @f: any window of the editor; @line: the words.
 */
static void ws_say_notice(FENSTER *f, char *line)
{
 wpe_ai_message(line, f);
 wpe_ai_pane_error(f, line);
}

/** One file the hooks changed in the copy: what git says of it and its bytes before and after. */
typedef struct {
 char       *rel;                    /* the path below the workspace */
 char        status;                 /* git's letter: A added, M modified, D deleted, T type changed */
 int         exec;                   /* the commit gives it the executable bit: the editor's own knowledge of the file, never the room's */
 const char *mode_why;               /* the room's modes made the editor refuse it (a link, a changed mode); they never make it write */
 char       *old_text, *new_text;    /* the bytes before and after, NULL when the file was not there or not read */
 size_t      old_len, new_len;
 const char *why_not;                /* NULL when the editor can apply it, else the words that say why not */
 int         unlisted;               /* a tracked file the review did not list: only its own y applies it */
 int         left_out;               /* the commit leaves this file out: the apply leaves it alone */
} WsHookChange;

/** What the user's hooks did in the copy. */
typedef struct {
 int           refused;              /* git or a hook refused the commit in the copy */
 char         *said;                 /* what the copy's stage and commit printed */
 WsHookChange *ch;
 int           nch;
 int           unread;               /* the hooks changed files and the editor could not read what */
 int           changed;              /* what the hooks left differs from what they started from */
 int           msg_differs;          /* the copy's commit holds another message than the one typed (a trailer, a ticket number) */
 int           msg_chosen;           /* the user took that message: the commit holds it, not the typed one */
 int           how;                  /* WS_HOOKS_ENDED, WS_HOOKS_STOPPED or WS_HOOKS_TIMED_OUT */
 size_t        dropped;              /* the bytes of their output that fell out of the tail */
 char         *raw;                  /* what the run wrote for the editor, read back before its room went: git's raw difference ... */
 char         *blobs;                /* ... the old and new bytes of each changed file ... */
 char         *msg;                  /* ... and the message of the copy's commit */
 size_t        rl, bl, ml;           /* their byte counts */
 char         *hookexit;             /* one line per hook of the copy's commit that ran and exited non-zero */
 size_t        hl;                   /* its byte count */
 int           unanswered;           /* the run left no answer (ws_hook_room_changes returned -1) */
 int           hook_exited;         /* the one bit of it the editor keeps: a hook ran and exited non-zero (set by ws_hook_room_changes) */
 int           commit_failed;        /* the exit status of a copy's commit that failed with no hook refusing it (a lock, no identity), else 0: git's own words are in @said */
} WsHookRun;

/** ws_hook_run_free - Let go of what a hooks' run holds. */
static void ws_hook_run_free(WsHookRun *r)
{
 int i;

 for (i = 0; i < r->nch; i++) {
  free(r->ch[i].rel);
  free(r->ch[i].old_text);
  free(r->ch[i].new_text);
 }
 free(r->ch);
 free(r->said);
 free(r->msg);
 free(r->raw);
 free(r->blobs);
 free(r->hookexit);
 memset(r, 0, sizeof *r);
}

/**
 * ws_hook_command - Build the line the user's hooks run on, in the copy.
 * @cmd/@sz: receive the line.
 * Return: 0, or -1 when a name does not fit.
 *
 * The stage (paths, bytes and message) is the room's read-only `in/` and the files the run leaves
 * for the editor are in its `out/`; the line names them by the room's variables.
 */
static int ws_hook_command(char *cmd, size_t sz)
{
 char q[WS_QUOTED_PATH_SIZE];

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0) return -1;
 return ws_git_fmt(cmd, sz, WS_HOOKRUN_FMT, q, wpe_contain_git_noattr_words(), wpe_contain_git_noattr_words()) == WPE_FMT_OK ? 0 : -1;
}

/**
 * ws_hook_change_add - Add one changed file to a run, from one record of git's raw difference.
 * @r: the run; @meta: ":<old mode> <new mode> <old id> <new id> <letter>"; @path: the file.
 * Return: 0, or -1 when the record is not one.
 *
 * The letter and the path are taken, and the modes only to refuse: a link, a mode that is not a plain
 * file's, or a mode that changed is said and never applied.  A mode can only make the editor refuse: the
 * room is the hooks' to write, so no mode of it decides what is written or what the commit gives a file,
 * and the ids it names are not kept.
 */
static int ws_hook_change_add(WsHookRun *r, const char *meta, const char *path)
{
 WsHookChange *grown, *c;
 unsigned om = 0, nm = 0;
 char letter = 0;

 if (sscanf(meta, ":%o %o %*s %*s %c", &om, &nm, &letter) != 3) return -1;
 grown = realloc(r->ch, (size_t)(r->nch + 1) * sizeof *grown);
 if (!grown) return -1;
 r->ch = grown;
 c = &r->ch[r->nch];
 memset(c, 0, sizeof *c);
 c->rel = ws_strdup(path);
 c->status = letter;
 if (nm != WS_MODE_PLAIN && nm != WS_MODE_EXEC) c->mode_why = "it is not a plain file";
 else if (letter == 'A' && nm != WS_MODE_PLAIN) c->mode_why = "its mode is not the plain one";
 else if (letter != 'A' && om != nm) c->mode_why = "its mode changed";
 r->nch++;
 return c->rel ? 0 : -1;
}

/**
 * ws_hook_parse_raw - Read git's raw difference (NUL separated) into the run's changes.
 * @raw/@len: the bytes; @r: the run.
 * Return: 0, or -1 when the bytes are not that.
 */
static int ws_hook_parse_raw(const char *raw, size_t len, WsHookRun *r)
{
 size_t i = 0;

 while (i < len) {
  const char *meta = raw + i, *path;
  size_t ml = strnlen(meta, len - i), pl;

  i += ml + 1;
  if (i >= len) return -1;
  path = raw + i;
  pl = strnlen(path, len - i);
  i += pl + 1;
  if (ws_hook_change_add(r, meta, path) != 0) return -1;
 }
 return 0;
}

/**
 * ws_hook_blob_next - Take the next object of the `git cat-file --batch` stream.
 * @buf/@len: the stream; @pos: where the next header starts, moved past the object;
 * @text/@tl: receive the bytes (NULL when the object is not there or is no blob).
 * Return: 0, or -1 when the stream ends or is not well formed.
 */
static int ws_hook_blob_next(const char *buf, size_t len, size_t *pos, char **text, size_t *tl)
{
 const char *h = buf + *pos, *nl = *pos < len ? memchr(h, '\n', len - *pos) : NULL;
 char line[200], type[32];
 unsigned long size = 0;
 size_t hl, room;

 *text = NULL;
 *tl = 0;
 if (!nl) return -1;
 hl = (size_t)(nl - h);
 if (hl >= sizeof line) return -1;
 memcpy(line, h, hl);
 line[hl] = '\0';
 *pos += hl + 1;
 if (strstr(line, " missing") != NULL) return 0;
 if (sscanf(line, "%*s %31s %lu", type, &size) != 2) return -1;
 room = len - *pos;
 if (size > room || (room - size < 1)) return -1;      /* the object and the newline after it */
 if (strcmp(type, "blob") == 0) {
  *text = malloc(size + 1);
  if (!*text) return -1;
  memcpy(*text, buf + *pos, size);
  (*text)[size] = '\0';
  *tl = size;
 }
 *pos += size + 1;
 return 0;
}

/**
 * ws_hook_parse_blobs - Give each changed file its new bytes from the cat-file stream.
 * @buf/@len: the stream, two objects per change in order (the old side is read past and dropped: the
 * copy's own store holds it and the hooks can rewrite it); @r: the run.
 * Return: 0, or -1 when the stream does not hold them all.
 */
static int ws_hook_parse_blobs(const char *buf, size_t len, WsHookRun *r)
{
 size_t pos = 0;
 int i;

 for (i = 0; i < r->nch; i++) {
  WsHookChange *c = &r->ch[i];
  char *hooks_old_side;                 /* what the hooks' copy says the file was: never kept (ws_hook_trust_old) */
  size_t hooks_old_len;

  if (ws_hook_blob_next(buf, len, &pos, &hooks_old_side, &hooks_old_len) != 0) return -1;
  free(hooks_old_side);
  if (ws_hook_blob_next(buf, len, &pos, &c->new_text, &c->new_len) != 0) return -1;
 }
 return 0;
}

/**
 * ws_hook_listed - Is this file one the review listed?
 * @c/@n: the changeset on screen; @rel: the path below the workspace.
 */
static int ws_hook_listed(ws_change *c, int n, const char *rel)
{
 int i;

 for (i = 0; i < n; i++)
  if (strcmp(ws_path_under_root(c[i].path, ck_dir), rel) == 0) return 1;
 return 0;
}

/** ws_hook_has_nul - Does a text hold a NUL byte (it is not text the editor shows or writes)? */
static int ws_hook_has_nul(const char *text, size_t len)
{
 return text && memchr(text, '\0', len) != NULL;
}

/* Why a change of a hook cannot be written where it says (the words of "cannot be applied: ..."). */
#define WS_WHY_NESTED   "it is inside another repository"
#define WS_WHY_LINK     "a link sits on the way to it"
#define WS_WHY_UNSAVED  "it is open with unsaved changes"
#define WS_WHY_FOLDED   "two names that some filesystems read as one"
#define WS_WHY_TOO_LONG "its name is too long"

/** The repositories nested in the workspace: the folder each one's own git entry sits in. */
typedef struct {
 char **dir;
 int    n, cap;
} WsNested;

/**
 * ws_nested_free - Let go of the list of nested repositories.
 * @nested: the list.
 */
static void ws_nested_free(WsNested *nested)
{
 wpe_ai_free_list(nested->dir, nested->n);
 nested->dir = NULL;
 nested->n = nested->cap = 0;
}

/**
 * ws_nested_add - Put the folder of one git entry of the real tree into the list, unless it is the workspace's own.
 * @nested: the list; @e: the entry the enumerator found.
 */
static void ws_nested_add(WsNested *nested, const WpeGitEntry *e)
{
 char folder[WPE_PATH_SIZE], *slash;

 if (e->outside || wpe_path_copy(folder, sizeof folder, e->path) != 0) return;
 if (e->kind != WPE_GIT_BARE) {
  slash = strrchr(folder, '/');
  if (!slash) return;
  *slash = '\0';
 }
 if (strcmp(folder, ck_dir) == 0) return;           /* the workspace's own repository is where hooks work */
 ws_list_push(&nested->dir, &nested->n, &nested->cap, ws_strdup(folder));
}

/** ws_nested_lies_in - Is the path the folder itself or below it?  Both are spelled from the workspace's own name. */
static int ws_nested_lies_in(const char *folder, const char *full)
{
 size_t len = strlen(folder);

 return strncmp(full, folder, len) == 0 && (full[len] == '/' || full[len] == '\0');
}

/**
 * ws_nested_make - List the repositories nested in the real workspace.
 * @nested: receives the list.
 *
 * What the user gets: a file a hook made is never written into a folder that holds another repository
 * (a submodule, a linked worktree, a clone), because the judge is the enumerator on the real tree, which
 * sees what the copy may not.  A repository that exists only in the copy is caught by the name rule, since
 * every path into it has a .git component or makes one.
 */
static void ws_nested_make(WsNested *nested)
{
 WpeGitScan s;
 size_t i;

 memset(nested, 0, sizeof *nested);
 if (wpe_git_scan(ck_dir, &s) != 0) return;
 for (i = 0; i < s.n; i++) ws_nested_add(nested, &s.v[i]);
 wpe_git_scan_free(&s);
}

/**
 * ws_nested_holds - Does the path lie inside one of the nested repositories?
 * @nested: the list; @rel: the path below the workspace.
 */
static int ws_nested_holds(const WsNested *nested, const char *rel)
{
 char full[WPE_PATH_SIZE];
 int i;

 if (wpe_path_join(full, sizeof full, ck_dir, rel) != 0) return 1;
 for (i = 0; i < nested->n; i++)
  if (ws_nested_lies_in(nested->dir[i], full)) return 1;
 return 0;
}

/**
 * ws_apply_window_unsaved - Is the file open in a window that holds changes not yet saved?
 * @f: any window of the editor; @real/@x: the place the look resolved and what it found there.
 *
 * What the user gets: a hook's change is never written under text the user is still editing, which
 * the window would then keep and overwrite at its next save.
 */
static int ws_apply_window_unsaved(FENSTER *f, const char *real, const WpeWriteExpect *x)
{
 FENSTER *w = ws_window_of_file(f, real, x);

 return w && w->save != 0 && wpe_write_window_asks_at_close(w);
}

/**
 * ws_apply_fold_why - Why the first name a new file brings cannot be made, or NULL.
 * @rel: the path of a file that is not there yet, below the workspace.
 *
 * Walks the path from the workspace down to the first part that is not there yet (a folder the plan would
 * make, or the file itself) and compares it with the names of the folder it goes in: a file system that
 * folds names would read it as one that is already there.  The parts below it are new, so one check is enough.
 */
static const char *ws_apply_fold_why(const char *rel)
{
 char dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE], key[WPE_PATH_SIZE], part[WPE_PATH_SIZE];
 const char *at = rel, *end;
 struct stat st;

 if (wpe_path_copy(dir, sizeof dir, ck_dir) != 0) return WS_WHY_TOO_LONG;
 while (*at) {
  end = strchr(at, '/');
  if (!end) end = at + strlen(at);
  if ((size_t)(end - at) >= sizeof part) return WS_WHY_TOO_LONG;
  memcpy(part, at, (size_t)(end - at));
  part[end - at] = '\0';
  if (wpe_path_join(path, sizeof path, dir, part) != 0) return WS_WHY_TOO_LONG;
  if (lstat(path, &st) != 0) {
   if (errno != ENOENT) return WS_WHY_LINK;
   wpe_path_fold_key(part, key, sizeof key);
   return wpe_path_fold_taken(dir, key) ? WS_WHY_FOLDED : NULL;
  }
  if (wpe_path_copy(dir, sizeof dir, path) != 0) return WS_WHY_TOO_LONG;
  at = *end ? end + 1 : end;
 }
 return NULL;
}

/**
 * ws_apply_place_why - Why a change cannot be written at this place on the disk, or NULL.
 * @f: any window of the editor; @rel: the path below the workspace; @adds: the change makes a file that is not there yet.
 *
 * A link on the way, a file open with unsaved changes, and, for a new file, a name that a case-folding
 * file system would take for one already in its folder.
 */
static const char *ws_apply_place_why(FENSTER *f, const char *rel, int adds)
{
 char full[WPE_PATH_SIZE], real[WPE_PATH_RESOLVED_MAX];
 WpeWriteExpect x;

 if (wpe_path_join(full, sizeof full, ck_dir, rel) != 0) return WS_WHY_TOO_LONG;
 if (wpe_path_look_name(full, real, sizeof real, &x) != 0 || !ws_real_stays_in_tree(full, real)) return WS_WHY_LINK;
 if (ws_apply_window_unsaved(f, real, &x)) return WS_WHY_UNSAVED;
 if (!adds) return NULL;
 return ws_apply_fold_why(rel);
}

/**
 * ws_apply_name_why - Why a change cannot be written at this name, judged on the name and the real tree, or NULL.
 * @nested: the nested repositories; @rel: the path below the workspace.
 */
static const char *ws_apply_name_why(const WsNested *nested, const char *rel)
{
 const char *why = NULL;

 if (!wpe_path_git_safe(rel, &why)) return why;
 if (wpe_own_path_passes(ck_dir, rel)) return "it is not in a place the editor writes for a hook";
 if (ws_nested_holds(nested, rel)) return WS_WHY_NESTED;
 return NULL;
}

/** ws_hook_mark_left_out - Note the changes of files the commit leaves out: maybe his, older than the run, or ignored. */
static void ws_hook_mark_left_out(const WsStage *stage, WsHookRun *r)
{
 int i, j;

 for (i = 0; i < r->nch; i++)
  for (j = 0; r->ch[i].rel && j < stage->n; j++)
   if (stage->e[j].left_out && strcmp(stage->e[j].rel, r->ch[i].rel) == 0) r->ch[i].left_out = 1;
}

/**
 * ws_hook_why_not - Why can the editor not apply this change to the project?
 * @f: any window of the editor; @c/@n: the changeset on screen; @nested: the nested repositories; @ch: the change.
 * Return: the words, or NULL when it can be applied.
 *
 * What the commit leaves out is left alone: a hook's copy of it is not written over it.  Else only a file modified in its bytes alone, or a plain new file nobody has at
 * that name, is applied; a removal, a link or a mode change is not something
 * the editor writes for a hook.  A tracked file the review did not list is
 * marked @ch->unlisted: it could overwrite what the user changed there, so
 * only its own y in file by file applies it, and only when the file still
 * holds what HEAD holds.
 * The name, the nested repositories, the links and the windows are the apply
 * plan's rules (ws_apply_name_why, ws_apply_place_why).
 */
static const char *ws_hook_why_not(FENSTER *f, ws_change *c, int n, const WsNested *nested, WsHookChange *ch)
{
 char full[WPE_PATH_SIZE];
 struct stat st;
 const char *why;

 if (ch->status != 'A' && ch->status != 'M') return "it is removed or is another kind of file now";
 if (ch->mode_why) return ch->mode_why;
 if (!ch->rel || !ws_rel_stays_inside(ch->rel)) return "it is not in a place the editor writes for a hook";
 why = ws_apply_name_why(nested, ch->rel);
 if (why) return why;
 if (ch->left_out) return "the commit leaves it out";
 if (!ch->new_text || (ch->status == 'M' && !ch->old_text)) return "its bytes could not be read back";
 if (ws_hook_has_nul(ch->new_text, ch->new_len) || ws_hook_has_nul(ch->old_text, ch->old_len)) return "it is not text";
 if (ch->status == 'A') {
  if (wpe_path_join(full, sizeof full, ck_dir, ch->rel) != 0) return WS_WHY_TOO_LONG;
  if (lstat(full, &st) == 0) return "a file of that name is already there";
  return ws_apply_place_why(f, ch->rel, 1);
 }
 ch->unlisted = !ws_hook_listed(c, n, ch->rel);
 return ws_apply_place_why(f, ch->rel, 0);
}

/**
 * ws_hook_judge_pairs - Refuse two changes whose names some file system reads as one.
 * @r: the run, each change judged alone.
 *
 * What the user gets: `A.c` and `a.c`, or a name written with an accent in two ways, are never both
 * written: on a file system that folds names the second would overwrite the first.  Both are marked.
 */
static void ws_hook_judge_pairs(WsHookRun *r)
{
 char *key;
 int i, j;

 key = r->nch > 0 ? malloc((size_t)r->nch * WPE_PATH_SIZE) : NULL;
 if (!key) return;
 for (i = 0; i < r->nch; i++) wpe_path_fold_key(r->ch[i].rel ? r->ch[i].rel : "", key + (size_t)i * WPE_PATH_SIZE, WPE_PATH_SIZE);
 for (i = 0; i < r->nch; i++)
  for (j = i + 1; j < r->nch; j++)
   if (strcmp(key + (size_t)i * WPE_PATH_SIZE, key + (size_t)j * WPE_PATH_SIZE) == 0)
    r->ch[i].why_not = r->ch[j].why_not = WS_WHY_FOLDED;
 free(key);
}

/** ws_hook_judge - Say, for each change of a run, whether the editor can apply it: alone, and in pairs. */
static void ws_hook_judge(FENSTER *f, ws_change *c, int n, WsHookRun *r)
{
 WsNested nested;
 int i;

 ws_nested_make(&nested);
 for (i = 0; i < r->nch; i++) r->ch[i].why_not = ws_hook_why_not(f, c, n, &nested, &r->ch[i]);
 ws_nested_free(&nested);
 ws_hook_judge_pairs(r);
}

#define WS_HOOK_PLANT_ENV  "XWPE_TEST_HOOK_PLANT"   /* the test seam: paths, one per line, offered as files the hooks made */
#define WS_HOOK_PLANT_TEXT "PLANTED\n"

/** ws_hook_test_plants - Does the test seam name paths to offer as the hooks' changes? */
static int ws_hook_test_plants(void)
{
 const char *list = ws_test_value(WS_HOOK_PLANT_ENV);

 return list && list[0];
}

/**
 * ws_hook_plant_test - Offer the paths a test names as new files the hooks made.
 * @r: the run, its changes parsed.
 *
 * git refuses to add a path through a name it reads as its own folder, so the hooks' line can never
 * report one; the apply owner still judges every path it is handed, and a row needs a way to hand it one.
 * A test seam only: a user's session never sets the variable.
 */
static void ws_hook_plant_test(WsHookRun *r)
{
 const char *p = ws_test_value(WS_HOOK_PLANT_ENV);

 while (p && *p) {
  size_t len = strcspn(p, "\n");
  char *path = len ? strndup(p, len) : NULL;

  if (path && ws_hook_change_add(r, ":000000 100644 0 0 A", path) == 0) {
   WsHookChange *c = &r->ch[r->nch - 1];

   c->new_text = ws_strdup(WS_HOOK_PLANT_TEXT);
   c->new_len = c->new_text ? strlen(c->new_text) : 0;
  }
  free(path);
  p += len;
  if (*p == '\n') p++;
 }
}

/** ws_hook_change_release - Let go of what one change holds. */
static void ws_hook_change_release(WsHookChange *c)
{
 free(c->rel);
 free(c->old_text);
 free(c->new_text);
}

/** ws_hook_keep_unless - Take out of the run's changes every one the test says to drop. */
static void ws_hook_keep_unless(WsHookRun *r, int (*drop)(const WsHookChange *))
{
 int i, kept = 0;

 for (i = 0; i < r->nch; i++) {
  if (drop(&r->ch[i])) {
   ws_hook_change_release(&r->ch[i]);
   continue;
  }
  r->ch[kept++] = r->ch[i];
 }
 r->nch = kept;
}

/** ws_hook_is_own - Is this change a file only the editor writes (its recovery copies, its state folders)? */
static int ws_hook_is_own(const WsHookChange *c)
{
 return c->rel && wpe_own_path_passes(ck_dir, c->rel);
}

/**
 * ws_hook_drop_own - Take out of the hooks' changes the files only the editor writes.
 * @r: the run, its changes parsed.
 *
 * What the user gets: the editor's own bookkeeping (its recovery copies, its state folders) that it wrote
 * on the live disk while the hooks ran is seen in the hooks' copy too, and is never offered as a hook's
 * change, as the review never lists it.
 */
static void ws_hook_drop_own(WsHookRun *r)
{
 ws_hook_keep_unless(r, ws_hook_is_own);
}

/**
 * ws_hook_old_side - The bytes a changed file held before the hooks, from what the editor itself holds.
 * @stage: the stage; @rel: the file; @len: receives the count.
 * Return: the malloc'd bytes, NULL when the file was not readable.
 *
 * The hooks can write everything in their copy and in their room, so nothing they hand back says what a
 * file was.  A listed file was what the stage holds; any other file is what the editor reads of the real
 * file now.
 */
static char *ws_hook_old_side(WsStage *stage, const char *rel, size_t *len, int *exec)
{
 char full[WPE_PATH_SIZE], *bytes = ws_stage_bytes(stage, rel, len, exec);
 WpeReadOutcome ro;
 struct stat st;

 if (bytes) return bytes;
 if (wpe_path_join(full, sizeof full, ck_dir, rel) != 0) return NULL;
 *exec = lstat(full, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR) != 0;
 return ws_read_before_image(full, len, &ro);
}

/** ws_hook_is_no_change - Is this change one whose bytes after are the bytes the editor holds as before? */
static int ws_hook_is_no_change(const WsHookChange *c)
{
 return c->status == 'M' && ws_bytes_equal(c->old_text, c->old_len, c->new_text, c->new_len);
}

/**
 * ws_hook_trust_old - Put the editor's own bytes in as the old side of every changed file.
 * @stage: the stage; @r: the run, its changes parsed.
 *
 * What the user gets: the diff of a file shows what the file is, not what a hook says it was, and a change
 * that is only the user's own edit during the run (the new bytes are the bytes the file holds now) is not
 * offered as the hooks'.
 */
static void ws_hook_trust_old(WsStage *stage, WsHookRun *r)
{
 int i;

 for (i = 0; i < r->nch; i++) {
  WsHookChange *c = &r->ch[i];

  free(c->old_text);
  c->exec = 0;                                   /* a new file is a plain one: its mode is not the hooks' to give */
  c->old_text = c->status == 'A' || !c->rel ? NULL : ws_hook_old_side(stage, c->rel, &c->old_len, &c->exec);
  if (!c->old_text) c->old_len = 0;
 }
 ws_hook_keep_unless(r, ws_hook_is_no_change);
}

/**
 * ws_hook_room_changes - THE reader of the hooks' room: the two answers become the run's changes.
 * @r: the run, its answers taken (ws_hook_take_answers).
 * Return: -1 when the run left no answer, else 0, with @r->hook_exited set when a hook exited non-zero,
 * @r->changed set when the difference is not empty,
 * @r->unread set when the answers are not what the line writes, and one change for each file named.
 *
 * The room is the hooks' to write, so exactly three things cross from it: the path of each changed file,
 * which the plan judges, its new bytes, which are shown whole against bytes the editor holds itself, and
 * the one bit of `hookexit` (the commit's own record that a hook ran and exited non-zero), which the
 * classifier of the run's end reads to tell a refusal from a failed commit.
 * The letter is kept only to be judged against the disk; no mode, id or flag of the room is kept.  Every
 * other fact (the old side, the mode the commit gives, whether the file may be written) is the editor's
 * own; the room's modes can only make the editor refuse (a link, a changed mode).  No other
 * function reads the answers (check-contain-sites.sh keeps it so).
 */
static int ws_hook_room_changes(WsHookRun *r)
{
 r->hook_exited = r->hookexit != NULL && r->hl > 0;
 if (!r->raw) return -1;
 r->changed = r->rl > 0;
 if (r->changed && (!r->blobs || ws_hook_parse_raw(r->raw, r->rl, r) != 0 || ws_hook_parse_blobs(r->blobs, r->bl, r) != 0))
  r->unread = 1;
 return 0;
}

/**
 * ws_hook_read_changes - Read back what the hooks changed, after the run.
 * @f: any window of the editor; @c/@n: the changeset on screen; @stage: the stage; @r: the run, whose trees differ.
 *
 * What the editor reads is the hooks' own output: it names the paths and gives the new bytes, which are
 * shown whole against bytes the editor holds itself, and written by the editor itself after the user said
 * so, never run.
 */
static void ws_hook_read_changes(FENSTER *f, ws_change *c, int n, WsStage *stage, WsHookRun *r)
{
 if (!r->unread) ws_hook_drop_own(r);
 if (!r->unread) ws_hook_trust_old(stage, r);
 if (!r->unread && ws_hook_test_plants()) ws_hook_plant_test(r);
 if (!r->unread) ws_hook_mark_left_out(stage, r);
 if (!r->unread) ws_hook_judge(f, c, n, r);
}

#define HOOK_ANSWERS 4            /* the files a hooks' run leaves for the editor: the raw difference, the bytes, the message, the hooks' exits */

/**
 * ws_hook_room_use - What the hooks' start needs of its room: the stage in (read-only), three answers out.
 * @use/@answers: filled; @ask: the bound the answers are read to; @stage: the stage the hooks start from.
 */
static void ws_hook_room_use(WsGitRoom *use, WsRoomAnswer *answers, const WpeReadAsk *ask, const WsStage *stage)
{
 static const char *const leaves[HOOK_ANSWERS] = { WS_COMMIT_SUFFIX_RAW, WS_COMMIT_SUFFIX_BLOBS, WS_COMMIT_SUFFIX_MSG, WS_COMMIT_SUFFIX_HOOKEXIT };
 int i;

 memset(use, 0, sizeof *use);
 memset(answers, 0, HOOK_ANSWERS * sizeof *answers);
 for (i = 0; i < HOOK_ANSWERS; i++) {
  answers[i].leaf = leaves[i];
  answers[i].ask = ask;
 }
 use->held = &stage->room;
 use->ans = answers;
 use->nans = HOOK_ANSWERS;
}

/** ws_hook_take_answers - Give the hooks' run the three files its start left, read before its room went. */
static void ws_hook_take_answers(WsHookRun *r, const WsRoomAnswer *answers)
{
 r->raw = answers[0].text;
 r->rl = answers[0].len;
 r->blobs = answers[1].text;
 r->bl = answers[1].len;
 r->msg = answers[2].text;
 r->ml = answers[2].len;
 r->hookexit = answers[3].text;
 r->hl = answers[3].len;
}

/**
 * ws_hook_classify_end - Name how the copy's commit ended, from the hooks' recorded exits.
 * @r: the run, ended by itself, its answers read (ws_hook_room_changes); @status: the exit of the whole line.
 *
 * What the user gets: only a hook that ran and exited non-zero is a refusal; a commit that failed for
 * another reason (a locked branch, a missing identity) is named a failed commit with git's own line,
 * and never offers hook fixes nor opens the hooks' output box.
 */
static void ws_hook_classify_end(WsHookRun *r, int status)
{
 r->refused = 0;
 r->commit_failed = 0;
 if (status == 0) return;
 if (r->hook_exited) r->refused = 1;
 else r->commit_failed = status;
}

/* ---- the hooks' run: the words of its wait ------------------------------------------------------------
   The hooks run on the editor's loop; the editor waits for them in the assistant's one wait
   (we_ai_wait.c), which takes the keys (Esc stops the hooks), draws the seconds, serves the display and
   ends the wait when the capture is done or the editor must end. */
#define WS_HOOK_TIME_MIN      600       /* the shortest limit: seconds */
#define WS_HOOK_TIME_ENV      "XWPE_TEST_HOOK_TIME"          /* the test seam: the limit in seconds */
#define WS_HOOK_WAIT_WHAT     "the hooks"
#define WS_HOOK_WAIT_TITLE    " Your hooks "
#define WS_HOOK_WAIT_WORDS    "your hooks are running"
#define WS_HOOK_WAIT_KEYS     " Esc stops them "
#define WS_HOOK_WAIT_TRACE    "changeset hooks"
#define WS_HOOK_WAIT_HOLD     "hooks-wait"

/**
 * ws_hook_words - Say the words of the hooks' box and of its trace lines.
 * @out: receives them.
 *
 * What the user gets: a box that says "Your hooks" with the seconds, and Esc stopping them.
 */
static void ws_hook_words(WpeAiWaitWords *out)
{
 out->what = WS_HOOK_WAIT_WHAT;       /* what the loop waits for */
 out->title = WS_HOOK_WAIT_TITLE;     /* the box's title */
 out->words = WS_HOOK_WAIT_WORDS;     /* the body, before the seconds */
 out->keys = WS_HOOK_WAIT_KEYS;       /* the key row */
 out->trace = WS_HOOK_WAIT_TRACE;     /* the trace lines' prefix */
 out->hold = WS_HOOK_WAIT_HOLD;       /* the hold of the keys typed before the box */
}

/** How a hooks' wait ended. */
enum { WS_HOOKS_ENDED, WS_HOOKS_STOPPED, WS_HOOKS_TIMED_OUT };

/** One wait for the hooks. */
typedef struct {
 WpeContainRoom          room;      /* the START room of the run */
 WsGitRoom              *use;       /* what its line reads and leaves */
 WpeAiWaitWords          words;     /* what the run's box says */
 WpeAiWaitRun            run;       /* the command, and how its wait went */
 int                     leader;    /* the command's leader, to ask the children's owner whether it ended after a stop */
} WsHookWait;

/**
 * ws_hook_time_limit - The seconds the hooks may run.
 *
 * The larger of the tool limit and WS_HOOK_TIME_MIN, so a formatter that takes a while is not cut by
 * the short limit meant for a command of the model; the test seam sets it exactly.
 */
static int ws_hook_time_limit(void)
{
 const char *seam = ws_test_value(WS_HOOK_TIME_ENV);
 int limit = e_ai_tool_timeout > WS_HOOK_TIME_MIN ? e_ai_tool_timeout : WS_HOOK_TIME_MIN;

 if (seam && atoi(seam) > 0) return atoi(seam);
 return limit;
}

/**
 * ws_hook_wait_begin - Make the run's room and start the hooks on the loop.
 * @w: the wait; @cmd: the line (ws_hook_command); @stage: the stage the hooks start from;
 * @use: the answers the run leaves; @own: with the user's own network and his home to read, as he asked.
 * Return: 0 when the hooks run, -1 when they could not be started (the room is dropped).
 *
 * The third maker of a room: the same steps as ws_git_run_with (prepare, line, give), the start made
 * on the loop and not waited for here.
 */
static int ws_hook_wait_begin(WsHookWait *w, const char *cmd, const WsStage *stage, WsGitRoom *use, int own)
{
 const WpeContainRoom *read_only[3] = { stage ? &stage->room : NULL, NULL, NULL };
 char *line;

 memset(w, 0, sizeof *w);
 w->use = use;
 if (wpe_contain_room_make(&w->room, WPE_ROOM_START) != 0) return -1;
 line = ws_git_room_prepare(&w->room, use, 0) == 0 ? ws_git_line_make(&w->room, stage ? &stage->room : NULL, cmd, 0) : NULL;
 if (!line) {
  ws_git_room_finish(&w->room, use, 0);          /* the room goes by its one function */
  return -1;
 }
 ws_hook_words(&w->words);
 wpe_ai_wait_run_init(&w->run);
 wpe_contain_start_gives(&w->room, read_only);
 w->run.cap = wpe_ai_capture_start_hooks(line, ws_hook_time_limit(), own, wpe_ai_wait_run_done, &w->run);
 wpe_contain_start_gives(NULL, NULL);
 free(line);
 if (!w->run.cap) {
  ws_git_room_finish(&w->room, use, 0);
  return -1;
 }
 w->leader = wpe_ai_capture_leader(w->run.cap);
 return 0;
}

/**
 * ws_hook_wait_run - Wait for the hooks in the box, until they end, Esc, or the editor must end.
 * @w: the wait, begun.
 * Return: WS_HOOKS_ENDED (the capture's done ran), WS_HOOKS_TIMED_OUT (its own limit passed) or WS_HOOKS_STOPPED
 * (Esc, an end request, or a loop with nothing left to wait on): the run is then cancelled.
 *
 * What the user gets: a hook that hangs is stopped with one key; the box closes by itself when the
 * hooks end; nothing else typed meanwhile reaches the text.  The hooks are one family (one level) whose
 * box opens at once.
 */
static int ws_hook_wait_run(WsHookWait *w)
{
 WpeAiWaitScope scope;
 int how;

 wpe_ai_wait_scope_enter(&scope, &w->words, WPE_AI_WAIT_VOICE_NOW);
 how = wpe_ai_wait_run(&w->run);
 wpe_ai_wait_scope_leave(&scope);
 switch (how) {
 case WPE_AI_WAIT_WHOLE: return WS_HOOKS_ENDED;
 case WPE_AI_WAIT_LATE:  return WS_HOOKS_TIMED_OUT;
 default:                return WS_HOOKS_STOPPED;
 }
}

/**
 * ws_hook_wait_end - The run is over or stopped: read its answers when it ended by itself, drop its room.
 * @w: the wait; @how: its outcome.
 *
 * After Esc or an end request the owner defers the drop until the run has left its table, and no answer
 * is read; after the run's own timeout the answers may be partial and are not read either.
 */
static void ws_hook_wait_end(WsHookWait *w, int how)
{
 ws_git_room_finish(&w->room, w->use, how == WS_HOOKS_ENDED);
}

/**
 * ws_hook_msg_same - Is the message the copy's commit holds the one the user typed, as git cleans it?
 * @left: the copy's message (git log's body); @typed: the user's.
 *
 * Git's cleanup of a message that is not edited drops trailing blank lines and the white space at the end
 * of each line, so both are compared without them.
 */
static int ws_hook_msg_same(const char *left, const char *typed)
{
 size_t ln = strlen(left), tn = strlen(typed);

 while (ln && (left[ln - 1] == '\n' || left[ln - 1] == ' ' || left[ln - 1] == '\t')) ln--;
 while (tn && (typed[tn - 1] == '\n' || typed[tn - 1] == ' ' || typed[tn - 1] == '\t')) tn--;
 return ln == tn && strncmp(left, typed, ln) == 0;
}

/**
 * ws_hook_read_result - Say what the hooks changed, from what their run left.
 * @f: any window; @c/@n: the changeset on screen; @r: the run, ended by itself.
 * Return: 0 when the run's answer is known, -1 when it left none.
 */
static int ws_hook_read_result(FENSTER *f, ws_change *c, int n, WsStage *stage, WsHookRun *r, const char *typed)
{
 if (r->unanswered) return -1;
 if (ws_hook_test_plants()) r->changed = 1;
 if (r->changed) ws_hook_read_changes(f, c, n, stage, r);
 if (r->changed && !r->unread && r->nch == 0) r->changed = 0;      /* only the editor's own files moved */
 r->msg_differs = r->msg && !ws_hook_msg_same(r->msg, typed);
 return 0;
}

/**
 * ws_hook_run - Run the user's hooks in the private copy, and wait for them in the box.
 * @f: any window of the editor; @c/@n: the changeset on screen; @stage: the stage, published;
 * @own: with the user's own network and his home to read (he asked for it after a refusal); @r: receives what happened.
 * Return: 0 when the run ended by itself and what the hooks left is known, -1 otherwise
 * (@r->refused says a hook or git refused, @r->how says stopped or timed out, @r->said has what it printed).
 *
 * What the user gets: their pre-commit, commit-msg and post-commit hooks run as they always do, on the
 * reviewed bytes, and whatever they write goes away with the copy.  Esc stops them.  A refusal still
 * yields the changed files, so the user can review fixes without taking the refused commit.
 */
static int ws_hook_run(FENSTER *f, ws_change *c, int n, WsStage *stage, const char *typed, int own, WsHookRun *r)
{
 char cmd[WS_GIT_TEMPLATE_MAX + 12 * WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, WS_HOOK_RESULT_MAX);
 WsRoomAnswer answers[HOOK_ANSWERS];
 WsGitRoom use;
 WsHookWait w;

 memset(r, 0, sizeof *r);
 if (ws_hook_command(cmd, sizeof cmd) != 0) {
  ws_say_failed(f, "run", "your hooks", WS_NAME_TOO_LONG);
  return -1;
 }
 ws_hook_room_use(&use, answers, &ask, stage);
 ws_identity_hand(ck_rdir, WS_IDENTITY_THIS_ONE);      /* a hook that signs the message off names the same person */
 if (ws_hook_wait_begin(&w, cmd, stage, &use, own) != 0) {
  if (wpe_ai_capture_start_errno() == ECANCELED) {
   r->how = WS_HOOKS_STOPPED;                 /* Esc ended the wait for the command the user stopped: said as a stop */
   r->said = ws_strdup("");
   return -1;
  }
  ws_say_failed(f, "run", "your hooks", "they could not be started");
  return -1;
 }
 r->how = ws_hook_wait_run(&w);
 ws_hook_wait_end(&w, r->how);
 r->said = w.run.result ? w.run.result : ws_strdup("");
 r->dropped = w.run.dropped;
 ws_hook_take_answers(r, answers);
 if (r->how != WS_HOOKS_ENDED) return -1;
 r->unanswered = ws_hook_room_changes(r) != 0;
 ws_hook_classify_end(r, w.run.status);
 if (r->commit_failed) return -1;
 return ws_hook_read_result(f, c, n, stage, r, typed);
}

/**
 * ws_say_text_line - Say one line of text a hook or a file holds, safe for the screen.
 * @f: any window of the editor; @p/@len: the line, without its newline.
 *
 * A control byte becomes a question mark, so what a hook printed or wrote can
 * never move the cursor or change the terminal.
 */
static void ws_say_text_line(FENSTER *f, const char *p, size_t len)
{
 char line[WS_COMMIT_LINE_MAX];
 size_t i;

 if (len >= sizeof line) len = sizeof line - 1;
 for (i = 0; i < len; i++) {
  unsigned char ch = (unsigned char)p[i];
  line[i] = (ch < 0x20 && ch != '\t') || ch == 0x7f ? '?' : (char)ch;
 }
 line[len] = '\0';
 wpe_ai_message(line, f);
}

/** ws_text_lines - How many lines that are not empty a text holds. */
static int ws_text_lines(const char *text)
{
 int n = 0;
 const char *p = text;

 while (p && *p) {
  size_t len = strcspn(p, "\n");

  if (len) n++;
  p += len;
  if (*p == '\n') p++;
 }
 return n;
}

/**
 * ws_say_text_block - Say the last lines of a text a hook printed, and how many came before them.
 * @f: any window of the editor; @text: the output; @max: the most lines.
 * Return: how many lines were said (the note of the lines above is not one).
 *
 * What the user gets: the end of a long output, where a hook says why it refused, and a line that says
 * the rest is above; the whole kept output is in the box.
 */
static int ws_say_text_block(FENSTER *f, const char *text, int max)
{
 int said = 0, total = ws_text_lines(text), skip = total > max ? total - max : 0, seen = 0;
 const char *p = text;
 char note[64];

 while (p && *p) {
  size_t len = strcspn(p, "\n");

  if (len && seen++ >= skip) { ws_say_text_line(f, p, len); said++; }
  p += len;
  if (*p == '\n') p++;
 }
 if (skip > 0) {
  WPE_FMT_SHOWN(note, "(%d lines above)", skip);
  wpe_ai_message(note, f);
 }
 return said;
}

/* ---- the files the hooks run that a run of the assistant changed ------------------------------------
   With g the user's hooks have his network and can read his home.  A hook the assistant has just written would
   have them too, so g is not offered while such a file waits for a commit of his: he reads it first.  The files
   are noted when a review marks them ("git runs", "git reads") and forgotten when the review took them back or
   his commit has them. */
static WpeContainList ws_hook_touched;
static int ws_hook_touched_lost;             /* one could not be noted: memory was refused */
/* What stands for the file when git could not say which files it runs, or there was no memory to keep its name. */
#define WS_HOOK_TOUCHED_UNKNOWN "a file that git could not be asked about"

/** ws_hook_touched_note - A run of the assistant changed @path, which git or a hook runs or reads. */
static void ws_hook_touched_note(const char *path)
{
 if (wpe_contain_list_add(&ws_hook_touched, path) != 0) ws_hook_touched_lost = 1;
}

/** ws_hook_touched_name - The first such file as the box names it, or NULL when none waits. */
static const char *ws_hook_touched_name(void)
{
 if (ws_hook_touched.n > 0) return ws_path_under_root(ws_hook_touched.v[0], ck_dir);
 return ws_hook_touched_lost ? WS_HOOK_TOUCHED_UNKNOWN : NULL;
}

/** ws_hook_touched_marks - Note the rows of a review that git or a hook runs. */
static void ws_hook_touched_marks(const ws_change *c, const char *const *marks, int n, int incomplete)
{
 int i;

 for (i = 0; i < n; i++)
  if (marks[i] && (!strcmp(marks[i], WPE_RUNMARK_GIT) || !strcmp(marks[i], WPE_RUNMARK_GITCFG)))
   ws_hook_touched_note(c[i].path);
 if (incomplete && n > 0) ws_hook_touched_note(WS_HOOK_TOUCHED_UNKNOWN);
}

/** ws_hook_touched_forget_rows - His r took every row of this review back: those files are his again. */
static void ws_hook_touched_forget_rows(const ws_change *c, int n)
{
 size_t k, kept;
 int i;

 for (i = 0; i < n; i++) {
  for (k = kept = 0; k < ws_hook_touched.n; k++)
   if (strcmp(ws_hook_touched.v[k], c[i].path) == 0) free(ws_hook_touched.v[k]);
   else ws_hook_touched.v[kept++] = ws_hook_touched.v[k];
  ws_hook_touched.n = kept;
 }
}

/** ws_hook_touched_forget - His commit has the changes: no file waits any more. */
static void ws_hook_touched_forget(void)
{
 wpe_contain_list_free(&ws_hook_touched);
 ws_hook_touched_lost = 0;
}

/* The hooks a commit runs, by git's names. */
static const char *const ws_commit_hooks[] = { "pre-commit", "prepare-commit-msg", "commit-msg", NULL };
/* The hook files of a commit here, "a, b", as git named their folder for the review that is up; "" when it did not. */
static char *ws_hook_files;

/** ws_hook_files_take - Keep the names of the hook files a commit runs, for the box that offers to run them again. */
static void ws_hook_files_take(const WpeGitFacts *facts)
{
 char path[WPE_PATH_SIZE];
 WpeFmtText t;
 size_t i;
 int k, said = 0;

 wpe_fmt_begin_heap(&t);
 for (i = 0; i < facts->n; i++)
  for (k = 0; facts->v[i].folder && facts->v[i].runs && ws_commit_hooks[k]; k++)
   if (wpe_path_join(path, sizeof path, facts->v[i].lex, ws_commit_hooks[k]) == 0 && access(path, X_OK) == 0)
    wpe_fmt_add(&t, "%s%s", said++ ? ", " : "", ws_path_under_root(path, ck_dir));
 free(ws_hook_files);
 ws_hook_files = wpe_fmt_end_heap(&t, NULL);
}

/** The note the box ends with: what they ran without, and the key that gives it to them once. */
#define WS_HOOK_REPORT_NOTE_FMT \
 "They%s%s%s ran without network and with an empty home. If that is why they failed, g runs them again with " \
 "your network and your home (to read, your logins hidden), for this commit only. The project stays a copy either way. " \
 "The hooks run the project with the assistant's changes in it."
/** The same when the assistant changed what they run: there is no g. */
#define WS_HOOK_REPORT_NOTE_TOUCHED_FMT \
 "They ran without network and with an empty home. The assistant changed %s, which your hooks run, since your last " \
 "commit here, so they are not given your network and home. Read it, and commit in your terminal if it is right."
/** The same box after that second run: there is nothing more to give them here. */
#define WS_HOOK_REPORT_NOTE_OWN \
 "They ran with your network and your home, but the places that keep your logins (~/.ssh, ~/.npmrc, ~/.netrc " \
 "and the like) stay hidden here. A hook that needs one of them fails: commit in your shell then."
#define WS_HOOK_REPORT_KEY_OWN 'G'

/**
 * ws_hook_report_note - The words the box ends with, and whether it offers g.
 * @own: the run had his network and home; @offer: receives 1 when g is offered.
 * Return: the malloc'd words, or NULL out of memory (then there is no box, and no g).
 */
static char *ws_hook_report_note(int own, int *offer)
{
 const char *touched = ws_hook_touched_name();

 *offer = 0;
 if (own) return strdup(WS_HOOK_REPORT_NOTE_OWN);
 if (touched) {
  wpe_ai_trace("changeset hooks no g: %s", touched);
  return wpe_fmt_dup(WS_HOOK_REPORT_NOTE_TOUCHED_FMT, touched);
 }
 *offer = 1;
 if (!ws_hook_files || !ws_hook_files[0]) return wpe_fmt_dup(WS_HOOK_REPORT_NOTE_FMT, "", "", "");
 return wpe_fmt_dup(WS_HOOK_REPORT_NOTE_FMT, " (", ws_hook_files, ")");
}

/* The one commit with the user's hooks, on his own files, where no private copy can be made: plain
   `git commit --only` of the reviewed files.  Git itself holds the
   index, the lock, the temporary index the hooks see, the head and the order of the hooks through every stop;
   the line adds only what `--only` does not do: the disk must still be what the review showed, the branch
   must be the review's, and a new file is made known to git with `add -N` first.  Nothing of the editor's is
   written in the git folder.  The line is nothing but this chain; what follows a stop is the editor's. */
/** The question where there is no private copy and the repository has hooks: what will happen, in words. */
#define WS_HOOKS_ASK_REAL \
 "This repository's hooks run at a commit, and here they run on your own files, not in a private copy. " \
 "The hooks run the project with the assistant's changes in it. Commit with them?"

#define WS_HOOKCMT_NEW_LEAF "new"      /* in the line's `out/`: the new files it made known to git, NUL separated */

#define WS_HOOKCMT_AFTER_LEAF "after"  /* in the line's `out/`: the index entries of the listed files at its end, NUL separated */
#define WS_HOOKCMT_OBJ_LEAF "note-obj" /* in the line's `out/`: the objects of the entries noted before the hooks run */

#define WS_HOOKCMT_FMT \
 "cd %s || exit 1; O=%s; Y=%s; T=$(" WS_GIT_WORD " rev-parse --show-toplevel) || exit 1; cd \"$T\" || exit 1; " \
 "( cd \"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_TREE "\" && find . -type f -exec sh -c " \
 "'for f; do cmp -s \"$f\" \"$0/$f\" || exit 1; done' \"$T\" {} + ) || " \
 "{ echo 'a listed file is not what the review showed: nothing was committed'; exit 95; }; " \
 "if [ \"$(" WS_GIT_WORD " rev-parse -q --verify HEAD)\" != \"$O\" ] || " \
 "[ \"$(" WS_GIT_WORD " symbolic-ref -q HEAD)\" != \"$Y\" ]; then " \
 "echo 'your branch moved while you were asked: nothing was committed'; exit 96; fi; " \
 /* the listed files git does not know: asked of git, never taken from the review's marks */ \
 "xargs -0 -n 1 sh -c '" WS_GIT_WORD " ls-files --error-unmatch -- \"$1\" >/dev/null 2>&1 || printf \"%%s\\0\" \"$1\"' sh < " \
 WS_STAGE_FILE(WS_STAGE_LIST_TOP) " > \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_NEW_LEAF "\"; " \
 /* the names are in the checkpoint's folder before git knows them, for ws_added_settle; a copy that fails stops no commit */ \
 "[ ! -s \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_NEW_LEAF "\" ] || { cat \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_NEW_LEAF "\" > %s; } 2>/dev/null; " \
 "{ [ ! -s \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_NEW_LEAF "\" ] || " WS_GIT_WORD " add -N -f --pathspec-from-file=\"$" \
 WS_ROOM_OUT_VAR "/" WS_HOOKCMT_NEW_LEAF "\" --pathspec-file-nul 2>&1; } && { " \
 /* what `commit --only` itself will leave for the listed files, noted before its hooks run */ \
 /* (a stop in a slow post-commit ends the line before the look below; a link stays as git leaves it) */ \
 /* in an index and an object folder of the line's own: git's own rules for line ends, filters, links and modes */ \
 "{ N=\"$" WS_ROOM_OUT_VAR "/note-index\"; I=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path index) && " \
 "A=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path objects) && { [ ! -e \"$I\" ] || cp \"$I\" \"$N\"; } && " \
 "( export GIT_INDEX_FILE=\"$N\" GIT_OBJECT_DIRECTORY=\"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_OBJ_LEAF "\" " \
 "GIT_ALTERNATE_OBJECT_DIRECTORIES=\"$A\"; " WS_GIT_WORD " -c core.splitIndex=false -c core.fsmonitor=false " \
 "update-index --add --remove --replace -z --stdin < " WS_STAGE_FILE(WS_STAGE_LIST_LEAF) " && " \
 "xargs -0 " WS_GIT_WORD " ls-files -s -z -- < " WS_STAGE_FILE(WS_STAGE_LIST_TOP) " ) " \
 "> \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_AFTER_LEAF "\"; } 2>/dev/null; " \
 WS_GIT_WORD " commit -q -F " WS_STAGE_FILE(WS_STAGE_MSG_LEAF) " --only --pathspec-from-file=" WS_STAGE_FILE(WS_STAGE_LIST_TOP) \
 " --pathspec-file-nul 2>&1; }; R=$?; " \
 /* what the index holds of the listed files when the line ends: the settle takes back only entries still so */ \
 "if [ $R -eq 0 ]; then xargs -0 " WS_GIT_WORD " ls-files -s -z -- < " WS_STAGE_FILE(WS_STAGE_LIST_TOP) \
 " > \"$" WS_ROOM_OUT_VAR "/" WS_HOOKCMT_AFTER_LEAF "\"; fi; exit $R"

static char *ws_git_answer(const char *dir, const char *git_args, int user_files, size_t *len);

/** Which of the stage's paths a list holds. */
enum { WS_LIST_ALL, WS_LIST_GONE, WS_LIST_PRESENT };
#define WS_STAGE_LITERAL_TOP  ":(top,literal)"   /* a path from the repository's top, whatever the folder git runs in */
#define WS_LITERAL_TOP        2                  /* ws_stage_write_list's @literal: write each with WS_STAGE_LITERAL_TOP */
static int ws_stage_listed(const WsStageEntry *e, int which);
static int ws_stage_replaced_by_folder(const WsStage *s, int i);

/**
 * ws_hookcmt_ask - One question to the repository's git about the commit with the hooks, waited for as a level.
 * @git_args: the words after `git`; @len: receives the answer's length.
 * Return: the malloc'd answer, or NULL when git did not answer or answered nothing.
 */
static char *ws_hookcmt_ask(const char *git_args, size_t *len)
{
 WpeAiWaitScope scope;
 char *answer;

 wpe_ai_wait_scope_enter(&scope, &ws_words_stage, 0);
 answer = ws_git_answer(ck_dir, git_args, 0, len);
 wpe_ai_wait_scope_leave(&scope);
 return answer;
}

/** ws_git_dir - The repository's git folder, absolute, malloc'd; NULL when git did not say. */
static char *ws_git_dir(void)
{
 size_t len;
 char *dir = ws_hookcmt_ask("rev-parse --absolute-git-dir", &len);

 if (dir) dir[strcspn(dir, "\n")] = '\0';
 return dir;
}

/** The listed paths from the repository's top, kept for after the line has ended (the stage may be gone then). */
typedef struct {
 char **listed;  int nlisted;       /* every listed path */
 char **extra;   int nextra;        /* a removed path that a listed path now lies below: reset with the rest, never committed */
} WsHookNames;

static void ws_hookcmt_names_free(WsHookNames *nm)
{
 int i;

 for (i = 0; i < nm->nlisted; i++) free(nm->listed[i]);
 for (i = 0; i < nm->nextra; i++) free(nm->extra[i]);
 free(nm->listed);
 free(nm->extra);
 memset(nm, 0, sizeof *nm);
}

/** ws_hookcmt_names_take - Copy the stage's listed paths out of it.  Return: 0, or -1 out of memory. */
static int ws_hookcmt_names_take(const WsStage *s, WsHookNames *nm)
{
 int i;

 memset(nm, 0, sizeof *nm);
 nm->listed = calloc((size_t)s->n + 1, sizeof *nm->listed);
 nm->extra = calloc((size_t)s->n + 1, sizeof *nm->extra);
 if (!nm->listed || !nm->extra) goto fail;
 for (i = 0; i < s->n; i++) {
  if (!ws_stage_listed(&s->e[i], WS_LIST_ALL)) continue;
  if (ws_stage_replaced_by_folder(s, i)) {
   if (!(nm->extra[nm->nextra] = strdup(s->e[i].top))) goto fail;
   nm->nextra++;
  }
  if (!(nm->listed[nm->nlisted] = strdup(s->e[i].top))) goto fail;
  nm->nlisted++;
 }
 return 0;
fail:
 ws_hookcmt_names_free(nm);
 return -1;
}

/**
 * ws_hookcmt_nul_list - One NUL separated list of paths for a git line to read from a file, with no size limit.
 * @names/@n: plain paths from the repository's top, each written as `:(top,literal)path`;
 * @carried/@carried_len: more names that already carry that prefix (the files the line made known to git).
 * @len: receives the length.  Return: the malloc'd list, or NULL when there is none or no room.
 */
static char *ws_hookcmt_nul_list(char *const *names, int n, const char *carried, size_t carried_len, size_t *len)
{
 const size_t prefix = strlen(WS_STAGE_LITERAL_TOP);
 size_t total = carried_len, off = 0;
 char *buf;
 int i;

 for (i = 0; i < n; i++) total += prefix + strlen(names[i]) + 1;
 *len = 0;
 if (total == 0 || !(buf = malloc(total))) return NULL;
 for (i = 0; i < n; i++) {
  size_t l = strlen(names[i]) + 1;

  memcpy(buf + off, WS_STAGE_LITERAL_TOP, prefix);
  memcpy(buf + off + prefix, names[i], l);
  off += prefix + l;
 }
 if (carried_len) memcpy(buf + off, carried, carried_len);
 *len = total;
 return buf;
}

static int ws_hookcmt_git(const char *folder, const char *tpl, const WsRoomInput *in, size_t nin, WsRoomAnswer *ans);

/**
 * ws_hookcmt_index_of - What the index holds of the listed files now, asked of them only.
 * @dir: the folder of the review; @listed/@n: the paths from the top; @len: receives the answer's length.
 * Return: git's `ls-files -s -z` of them, malloc'd, or NULL when git did not say or holds none.
 */
static char *ws_hookcmt_index_of(const char *dir, char *const *listed, int n, size_t *len)
{
 static const char of_listed[] =
  "cd %s && T=$(" WS_GIT_WORD " rev-parse --show-toplevel) && cd \"$T\" && "
  "xargs -0 " WS_GIT_WORD " ls-files -s -z -- < \"$" WS_ROOM_IN_VAR "/names\" > \"$" WS_ROOM_OUT_VAR "/entries\"";
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, WS_HOOK_RESULT_MAX);
 WsRoomAnswer answer;
 WsRoomInput in;
 char *names;

 *len = 0;
 names = ws_hookcmt_nul_list(listed, n, NULL, 0, &in.len);
 if (!names) return NULL;
 in.leaf = "names";
 in.bytes = names;
 memset(&answer, 0, sizeof answer);
 answer.leaf = "entries";
 answer.ask = &ask;
 if (ws_hookcmt_git(dir, of_listed, &in, 1, &answer) != 0) {
  free(answer.text);
  answer.text = NULL;
  answer.len = 0;
 }
 free(names);
 *len = answer.len;
 return answer.text;
}

/**
 * ws_hookcmt_untouched - The listed files whose entry in the index is still the one the commit line left.
 * @dir/@listed/@n: as ws_hookcmt_index_of; @after/@alen: what the line recorded of the listed files' entries at its
 * end; @len: receives the length.
 * Return: the malloc'd NUL separated list of `:(top,literal)path`, or NULL when there is none or git did not say.
 *
 * What the user gets: after our commit the editor puts back the entry a formatter hook's staging left, and only
 * that.  An entry with any other mode, blob or stage is his (he staged the file again, perhaps after editing it)
 * and stays staged.
 */
static char *ws_hookcmt_untouched(const char *dir, char *const *listed, int n, const char *after, size_t alen, size_t *len)
{
 size_t clen, at, ct, total = 0, off = 0;
 char *now, *list;
 const size_t prefix = strlen(WS_STAGE_LITERAL_TOP);

 *len = 0;
 if (!after || alen == 0) return NULL;
 now = ws_hookcmt_index_of(dir, listed, n, &clen);          /* named from the top, as the line recorded them */
 if (!now) return NULL;
 list = malloc(alen + prefix * (alen / 4 + 1) + 1);
 if (!list) { free(now); return NULL; }
 for (at = 0; at < alen; at += strlen(after + at) + 1) {
  const char *rec = after + at, *tab = strchr(rec, '\t');

  if (!tab) continue;
  for (ct = 0; ct < clen; ct += strlen(now + ct) + 1)
   if (strcmp(now + ct, rec) == 0) {
    size_t l = strlen(tab + 1) + 1;

    memcpy(list + off, WS_STAGE_LITERAL_TOP, prefix);
    memcpy(list + off + prefix, tab + 1, l);
    off += prefix + l;
    total = off;
    break;
   }
 }
 free(now);
 if (total == 0) { free(list); return NULL; }
 *len = total;
 return list;
}

/** What the editor keeps of one run of the commit line from its start to what is told after its end. */
typedef struct {
 WsHookNames     names;
 WpeContainRoom  room;            /* the line's start room: its `out/new` names the files it made known to git */
 WsGitRoom       use;
 WsRoomAnswer    answers[2];      /* `new` and `after` of the line's out/ */
 WpeReadAsk      ask;
 char            old_head[WS_OBJECT_ID_ROOM];
 int             leader;
 int             moved;           /* the branch is not at the review's head any more (set by ws_hookcmt_ours) */
 int             over;            /* nothing holds the stopped hooks' output any more (ws_hookcmt_gone) */
 char            review_dir[WPE_PATH_SIZE];   /* the folder of the review this run belongs to: it is settled only there */
 char            ck_leaf[WS_LEAF_MAX];   /* its checkpoint's folder, which holds `added` until the run is settled */
 const char     *why;            /* "stopped" or "out of time", for the look after a stop */
} WsHookCommit;

static void ws_hookcmt_use(WsHookCommit *a)
{
 static const char *const folders[] = { WS_HOOKCMT_OBJ_LEAF, NULL };

 memset(&a->use, 0, sizeof a->use);
 a->use.out_folders = folders;
 memset(a->answers, 0, sizeof a->answers);
 a->answers[0].leaf = WS_HOOKCMT_NEW_LEAF;
 a->answers[0].ask = &a->ask;
 a->answers[1].leaf = WS_HOOKCMT_AFTER_LEAF;
 a->answers[1].ask = &a->ask;
 a->use.ans = a->answers;
 a->use.nans = 2;
}

/**
 * ws_hookcmt_ours - Is a commit of the listed files, made on the head the review saw, in the branch now?
 * @a: the run.  Return: 1 when one is, 0 when none is, -1 when git did not say.
 *
 * Ours is the oldest first-parent commit after the review's head whose parent IS that head and which changes at
 * least one listed path: nothing about its message, which a hook may rewrite.  A commit of another git that
 * moved the head during the hooks is not ours.
 */
static int ws_hookcmt_ours(WsHookCommit *a)
{
 char args[WS_OBJECT_ID_ROOM + 96], commit_id[WS_OBJECT_ID_ROOM], *out, *names, *p;
 size_t len, at;
 int i, ours = 0;

 if (WPE_FMT_WHOLE(args, "rev-list --first-parent --reverse --parents %s%s", a->old_head[0] ? a->old_head : "", a->old_head[0] ? "..HEAD" : "HEAD") != WPE_FMT_OK)
  return -1;
 out = ws_hookcmt_ask("rev-parse -q --verify HEAD", &len);
 a->moved = out && strncmp(out, a->old_head, strlen(a->old_head)) != 0;
 free(out);
 /* An empty answer reads as no answer, so first ask how many commits there are: "0" is an answer. */
 if (WPE_FMT_WHOLE(commit_id, "rev-list --first-parent --count %s%s", a->old_head[0] ? a->old_head : "", a->old_head[0] ? "..HEAD" : "HEAD") != WPE_FMT_OK)
  return -1;
 out = ws_hookcmt_ask(commit_id, &len);
 if (!out) { wpe_ai_trace("changeset hooks count unknown"); return -1; }
 i = atoi(out);
 free(out);
 if (i == 0) return 0;
 out = ws_hookcmt_ask(args, &len);
 if (!out) { wpe_ai_trace("changeset hooks list unknown"); return -1; }
 WPE_FMT_SHOWN(commit_id, "%s", "");
 if (out[0]) {
  p = out + strcspn(out, " \n");
  if (a->old_head[0] ? (*p == ' ' && strncmp(p + 1, a->old_head, strlen(a->old_head)) == 0) : (*p != ' '))
   WPE_FMT_SHOWN(commit_id, "%.*s", (int)(p - out), out);
 }
 free(out);
 if (commit_id[0] && WPE_FMT_WHOLE(args, "diff-tree -r --name-only -z --no-commit-id --root %s", commit_id) == WPE_FMT_OK) {
  names = ws_hookcmt_ask(args, &len);
  if (!names) return -1;
  for (at = 0; at < len && !ours; at += strlen(names + at) + 1)
   for (i = 0; i < a->names.nlisted; i++)
    if (strcmp(names + at, a->names.listed[i]) == 0) { ours = 1; break; }
  free(names);
 }
 return ours;
}

/**
 * ws_hookcmt_git - Run one git line about the index (a reset, a question), in the way the commit line is run.
 * @folder: where; @tpl: the line, the folder its one word; @in/@nin: files for its room; @ans: one file of its
 * `out/` to read back, or NULL.  Return: the line's status, or -1 when it could not be run.
 */
static int ws_hookcmt_git(const char *folder, const char *tpl, const WsRoomInput *in, size_t nin, WsRoomAnswer *ans)
{
 char cmd[WS_GIT_TEMPLATE_MAX + 2 * WPE_PATH_SIZE], q[WS_QUOTED_PATH_SIZE];
 WsGitRoom use;
 WsHookWait w;
 int how, status;

 if (ws_quote_whole(q, sizeof q, folder) != 0 || ws_git_fmt(cmd, sizeof cmd, tpl, q) != WPE_FMT_OK)
  return -1;
 memset(&use, 0, sizeof use);
 use.in = in;
 use.nin = nin;
 use.ans = ans;
 use.nans = ans ? 1 : 0;
 wpe_contain_hooks_real_files(1);
 how = ws_hook_wait_begin(&w, cmd, NULL, &use, 0);
 wpe_contain_hooks_real_files(0);
 if (how != 0) return -1;
 how = ws_hook_wait_run(&w);
 ws_hook_wait_end(&w, how);
 status = how == WS_HOOKS_ENDED ? w.run.status : -1;
 free(w.run.result);
 return status;
}


static int ws_added_take_back(const char *dir, const char *names, size_t nlen, const char *gone, size_t glen);
static WsHookCommit *ws_hookcmt_pending_in(const char *dir);
#define WS_BEGUN_LEAF "commit"           /* the commit that is about to be made: see ws_commit_begun */
#define WS_BEGUN_ENTRIES_LEAF "commit-entries"   /* what the index held of its files: see ws_commit_begun_entries */

/**
 * ws_hookcmt_reset - Put the index right after the line: his own staged files stay, ours are as git left them.
 * @a: the run; @made: the commit is ours (reset the listed paths, so a formatter hook's `git add` does not leave
 * the index at the bytes before it) or it is not (take away the intent-to-add entries and the removals the line made).
 */
static void ws_hookcmt_reset(const WsHookCommit *a, int made)
{
 /* Our commit was made: a listed file changed both between the index and the work tree and
    between HEAD and the index is the staging a formatter hook left at the bytes before it; a file he staged
    whole since is the same in the index and the work tree, and stays staged.  The lists are read from files,
    so no length of names stops it. */
 static const char was_made[] =
  "cd %s && T=$(" WS_GIT_WORD " rev-parse --show-toplevel) && cd \"$T\" && "
  "if [ -s \"$" WS_ROOM_IN_VAR "/names\" ]; then " WS_GIT_WORD " reset -q --pathspec-from-file=\"$" WS_ROOM_IN_VAR
  "/names\" --pathspec-file-nul 2>&1; fi";
 WsRoomInput in;
 char *names, *gone;
 size_t nlen = 0, glen = 0;
 int rc = 0;

 if (made) {
  names = ws_hookcmt_untouched(a->review_dir, a->names.listed, a->names.nlisted, a->answers[1].text,
                               a->answers[1].len, &nlen);
  in.leaf = "names";
  in.bytes = names;
  in.len = nlen;
  if (names) rc = ws_hookcmt_git(a->review_dir, was_made, &in, 1, NULL);
  if (names) wpe_ai_trace("changeset hooks reset made=1 status=%d", rc);
  free(names);
  rc = 0;                               /* git knows the new files for good */
 } else {
  gone = ws_hookcmt_nul_list(a->names.extra, a->names.nextra, NULL, 0, &glen);
  rc = ws_added_take_back(a->review_dir, a->answers[0].text, a->answers[0].len, gone, glen);
  free(gone);
  wpe_write_own_remove(WPE_OWN_STATE, a->ck_leaf, WS_BEGUN_LEAF);
 }
 if (rc == 0) wpe_write_own_remove(WPE_OWN_STATE, a->ck_leaf, WS_ADDED_LEAF);      /* the next start has nothing to do */
}

/**
 * ws_added_take_back - No commit was made: take away what the commit line did and the user did not do since.
 * @dir: the folder of the review; @names/@nlen: the files the line made known to git, as it wrote them down;
 * @gone/@glen: the paths under a new folder whose removal it staged, or NULL.
 * Return: 0, or git's status when it could not (another git holds the index, git did not start).
 *
 * An entry that is still an intent to add shows as an added file in the work tree's own diff; one he staged since
 * (his own `git add`) does not, and stays.  A removal goes only while it is still a staged removal.  The lists are
 * read from files, so no length of names stops it.
 */
static int ws_added_take_back(const char *dir, const char *names, size_t nlen, const char *gone, size_t glen)
{
 /* A folder that is no repository any more has no index to mend.  In a repository a step that git fails ends the
    line with a failure, so the list of names is kept for the next time. */
 static const char not_made[] =
  "cd %s || exit 1; D=$PWD; while [ -n \"$D\" ] && [ ! -e \"$D/.git\" ]; do D=${D%%/*}; done; [ -n \"$D\" ] || exit 0; "
  "T=$(" WS_GIT_WORD " rev-parse --show-toplevel) && cd \"$T\" && : > \"$" WS_ROOM_OUT_VAR "/fix\" && "
  "{ if [ -s \"$" WS_ROOM_IN_VAR "/names\" ]; then xargs -0 " WS_GIT_WORD " diff-files -z --name-only --diff-filter=A -- "
  "< \"$" WS_ROOM_IN_VAR "/names\" >> \"$" WS_ROOM_OUT_VAR "/fix\" && "
  /* of a file he deleted diff-files says nothing: its entry is a mark when the index has nothing staged for it, and
     a file he staged, an empty one too, and then deleted has */
  "xargs -0 -n 1 sh -c 'P=${1#\":(top,literal)\"}; [ -e \"$P\" ] || [ -h \"$P\" ] || { "
  "L=$(" WS_GIT_WORD " --literal-pathspecs ls-files -- \"$P\") || exit 255; [ -z \"$L\" ] || { "
  WS_GIT_WORD " --literal-pathspecs diff --cached --quiet --ita-invisible-in-index -- \"$P\"; "
  "case $? in 0) printf \"%%s\\0\" \"$P\";; 1) ;; *) exit 255;; esac; }; }' sh < \"$" WS_ROOM_IN_VAR "/names\" "
  ">> \"$" WS_ROOM_OUT_VAR "/fix\"; fi; } && "
  "{ if [ -s \"$" WS_ROOM_IN_VAR "/gone\" ]; then xargs -0 " WS_GIT_WORD " diff-index -z --cached --name-only "
  "--diff-filter=D HEAD -- < \"$" WS_ROOM_IN_VAR "/gone\" >> \"$" WS_ROOM_OUT_VAR "/fix\"; fi; } && "
  "{ if [ -s \"$" WS_ROOM_OUT_VAR "/fix\" ]; then GIT_LITERAL_PATHSPECS=1 " WS_GIT_WORD " reset -q --pathspec-from-file=\"$"
  WS_ROOM_OUT_VAR "/fix\" --pathspec-file-nul 2>&1; fi; }";
 WsRoomInput in[2];
 size_t nin = 0;
 int rc;

 if (names && nlen) { in[nin].leaf = "names"; in[nin].bytes = names; in[nin].len = nlen; nin++; }
 if (gone && glen) { in[nin].leaf = "gone"; in[nin].bytes = gone; in[nin].len = glen; nin++; }
 if (nin == 0) return 0;
 rc = ws_hookcmt_git(dir, not_made, in, nin, NULL);
 wpe_ai_trace("changeset hooks reset made=0 status=%d", rc);
 return rc;
}

/**
 * ws_added_settle - A review of an earlier start is taken up: was that editor killed in the hooks of a commit?
 * @f: any window of the editor.
 *
 * What the user gets: the new files that commit had made known to git, and that were never committed, are unknown to
 * git again, so `git stash` works and his next commit does not name them.  It happens as soon as the review is found,
 * whether he ever opens it or not.  One he has staged himself since stays staged; one that was committed after all is
 * no intent to add any more.  While another git holds the index the names wait for the next time he opens the review.
 */
static void ws_added_settle(FENSTER *f)
{
 char path[WPE_PATH_SIZE], *names;
 WpeReadOutcome o;
 size_t len = 0;

 if (ck_mode != WS_CK_KEPT || ck_back_way || ws_open_path(WS_ADDED_LEAF, path, sizeof path) != 0 || access(path, F_OK) != 0) return;
 names = ws_read_before_image(path, &len, &o);
 if (!names) return;
 if (len == 0 || names[len - 1] != '\0' || ws_added_take_back(ck_dir, names, len, NULL, 0) != 0) {
  wpe_ai_pane_error(f, "an earlier editor ended while your hooks ran in a commit; its new files are still marked in your "
                       "index (git add -N): git did not take that back now, the next Alt-A O tries again");
 } else wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_ADDED_LEAF);
 free(names);
}

/* ---- a commit that was begun --------------------------------------------------------------------
   The branch moves in git and the review is settled in the checkpoint's folder: an editor that dies between
   the two leaves a commit that is made and a review that still asks.  So the folder says first what is about to
   be committed: the head, the message and the paths, each ended by a NUL.  The next start asks git whether
   that commit is there. */

/**
 * ws_commit_begun_entries - Write down what the index holds of the files of a commit that is about to be made.
 * @top/@n: the files, from the repository's top.
 *
 * What the user gets: after a kill in the middle, what they had staged of these files before the commit is told
 * from what they staged after it.  Not written: only the entries of the old head are brought along then.
 */
static void ws_commit_begun_entries(char *const *top, int n)
{
 size_t len = 0;
 char *entries = ws_hookcmt_index_of(ck_dir, top, n, &len);
 WpeWriteOutcome o;

 wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_BEGUN_ENTRIES_LEAF);      /* an earlier try's */
 if (entries && len && wpe_write_own_bytes(WPE_OWN_STATE, ck_leaf, WS_BEGUN_ENTRIES_LEAF, entries, len, &o) != 0)
  wpe_ai_trace("changeset commit begun entries not written");
 free(entries);
}

/**
 * ws_commit_begun - Write down the commit that is about to be made.
 * @s: the stage; @head: the head it is made on, "" when there is none; @msg: its message.
 *
 * What the user gets: a run whose commit was made is not offered again after the editor was killed.  One that
 * cannot be written stops no commit.  A file that is still owed its old text keeps the review, so nothing is written.
 */
static void ws_commit_begun(const WsStage *s, const char *head, const char *msg)
{
 size_t hlen = strlen(head) + 1, mlen = strlen(msg) + 1, plen = 0;
 char **top = calloc((size_t)(s->n ? s->n : 1), sizeof *top), *paths, *all;
 WpeWriteOutcome o;
 int i, n = 0;

 for (i = 0; top && i < s->n; i++)
  if (ws_stage_listed(&s->e[i], WS_LIST_ALL) && !ws_stage_replaced_by_folder(s, i)) top[n++] = s->e[i].top;
 paths = n > 0 && ws_review_unsettled(NULL) == 0 ? ws_hookcmt_nul_list(top, n, NULL, 0, &plen) : NULL;
 all = paths ? malloc(hlen + mlen + plen) : NULL;
 if (all) {
  ws_commit_begun_entries(top, n);
  memcpy(all, head, hlen);
  memcpy(all + hlen, msg, mlen);
  memcpy(all + hlen + mlen, paths, plen);
  if (wpe_write_own_bytes(WPE_OWN_STATE, ck_leaf, WS_BEGUN_LEAF, all, hlen + mlen + plen, &o) != 0)
   wpe_ai_trace("changeset commit begun not written");
 }
 free(all);
 free(paths);
 free(top);
}

/** ws_commit_not_begun - No commit was made: the review asks as before.  Hooks that still run keep the words. */
static void ws_commit_not_begun(void)
{
 if (!ws_hookcmt_pending_in(ck_dir)) wpe_write_own_remove(WPE_OWN_STATE, ck_leaf, WS_BEGUN_LEAF);
}

/* The oldest commit of the branch after the old head: its parent is that head, it has the message (a hook may
   have put words around it), and each listed path is changed by it, or is on the disk as it holds it. */
#define WS_BEGUN_FMT \
 "cd %s || exit 1; export GIT_OPTIONAL_LOCKS=0; O=%s; L=\"$" WS_ROOM_IN_VAR "/names\"; " \
 "if [ -n \"$O\" ]; then set -- $(" WS_GIT_WORD " rev-list --first-parent --parents \"$O\"..HEAD | tail -n 1); " \
 "[ \"$2\" = \"$O\" ] || exit 1; else set -- $(" WS_GIT_WORD " rev-list --first-parent HEAD | tail -n 1); [ -n \"$1\" ] || exit 1; fi; C=$1; " \
 "case \"$(" WS_GIT_WORD " log -1 --format=%%B \"$C\" | " WS_GIT_WORD " stripspace -s)\" in " \
 "*\"$(" WS_GIT_WORD " stripspace -s < \"$" WS_ROOM_IN_VAR "/msg\")\"*) ;; *) exit 1;; esac; " \
 "W=$(tr -cd '\\0' < \"$L\" | wc -c); H=$(xargs -0 " WS_GIT_WORD " diff-tree -r --root --no-commit-id --no-renames --name-only -z \"$C\" -- " \
 "< \"$L\" | tr -cd '\\0' | wc -c); " \
 "[ \"$H\" -ge \"$W\" ] || xargs -0 " WS_GIT_WORD " diff --quiet \"$C\" -- < \"$L\""

/* The line of ws_commit_begun_index.  The entries of before the commit are read back through an index of the
   start's own room ($X), never the user's. */
#define WS_BEGUN_INDEX_FMT \
 "cd %s && T=$(" WS_GIT_WORD " rev-parse --show-toplevel) && cd \"$T\" && O=$(cat \"$" WS_ROOM_IN_VAR "/head\") && " \
 "{ [ \"$(" WS_GIT_WORD " rev-parse -q --verify HEAD^)\" = \"$O\" ] || exit 0; } && " \
 "{ [ -n \"$O\" ] || O=$(" WS_GIT_WORD " hash-object -t tree /dev/null); } && " \
 "M=\"$" WS_ROOM_OUT_VAR "/made\" && B=\"$" WS_ROOM_OUT_VAR "/behind\" && N=\"$" WS_ROOM_OUT_VAR "/own\" && " \
 "E=\"$" WS_ROOM_IN_VAR "/entries\" && X=\"$" WS_ROOM_OUT_VAR "/began\" && export O E X && " \
 "xargs -0 " WS_GIT_WORD " diff-index --cached -z --no-renames --name-only HEAD -- < \"$" WS_ROOM_IN_VAR "/names\" > \"$M\" && " \
 "{ [ -s \"$M\" ] || exit 0; } && " \
 "xargs -0 " WS_GIT_WORD " --literal-pathspecs diff-index --cached -z --no-renames --name-only \"$O\" -- < \"$M\" > \"$N\" && " \
 "if [ -s \"$N\" ]; then " \
 "{ [ ! -s \"$E\" ] || GIT_INDEX_FILE=\"$X\" " WS_GIT_WORD " update-index -z --index-info < \"$E\"; } && " \
 "xargs -0 -n 1 sh -c '" WS_GIT_WORD " --literal-pathspecs diff-index --cached --quiet \"$O\" -- \"$1\"; " \
 "case $? in 0) printf \"%%s\\0\" \"$1\"; exit 0;; 1) ;; *) exit 255;; esac; [ -s \"$E\" ] || exit 0; " \
 WS_GIT_WORD " --literal-pathspecs ls-files -s -z -- \"$1\" > \"$X.now\" && " \
 "GIT_INDEX_FILE=\"$X\" " WS_GIT_WORD " --literal-pathspecs ls-files -s -z -- \"$1\" > \"$X.then\" || exit 255; " \
 "if cmp -s \"$X.now\" \"$X.then\"; then printf \"%%s\\0\" \"$1\"; fi' sh < \"$M\" > \"$B\"; " \
 "else cp \"$M\" \"$B\"; fi && { [ -s \"$B\" ] || exit 0; } && " \
 "GIT_LITERAL_PATHSPECS=1 " WS_GIT_WORD " reset -q --pathspec-from-file=\"$B\" --pathspec-file-nul 2>&1"

/**
 * ws_commit_begun_index - The commit is made: bring the index after it where the killed editor's git had not.
 * @head: the head before that commit; @paths/@len: what it committed, each ended by a NUL.
 *
 * What the user gets: a git that was killed after it moved the branch leaves an index of before the commit, which
 * reads as if he had staged the way back of all of it.  An entry goes on when it is still the old head's, or what it
 * was when c began (a commit that came to its end takes that one too), and only while that commit is the last one:
 * anything else he staged since.  The files are asked one by one only when one of them is not the old head's.
 */
static void ws_commit_begun_index(const char *head, const char *paths, size_t len)
{
 char cmd[WS_GIT_TEMPLATE_MAX + 2 * WPE_PATH_SIZE], q[WS_QUOTED_PATH_SIZE], began[WPE_PATH_SIZE], *entries = NULL;
 WpeReadOutcome o;
 WsRoomInput in[3];
 WsGitRoom use;
 int rc = -1;

 memset(in, 0, sizeof in);
 memset(&use, 0, sizeof use);
 use.in = in;
 use.nin = 3;
 if (ws_open_path(WS_BEGUN_ENTRIES_LEAF, began, sizeof began) == 0 && access(began, F_OK) == 0)
  entries = ws_read_before_image(began, &in[2].len, &o);
 in[2].leaf = "entries";
 in[2].bytes = entries ? entries : "";
 if (!entries) in[2].len = 0;                  /* not written down: the old head's entries alone go on */
 in[0].leaf = "head";
 in[0].bytes = head;
 in[0].len = strlen(head);
 in[1].leaf = "names";
 in[1].bytes = paths;
 in[1].len = len;
 /* The form of a commit: it writes git's own folder also where a hook's git would write into a copy. */
 if (ws_quote_whole(q, sizeof q, ck_dir) == 0 && ws_git_fmt(cmd, sizeof cmd, WS_BEGUN_INDEX_FMT, q) == WPE_FMT_OK)
  free(ws_git_run_with(WS_GITQ_MARKS, cmd, &rc, WS_GIT_KIND_COMMIT, WPE_CONTAIN_SIGN_NONE, &use));
 free(entries);
 wpe_ai_trace("changeset commit begun index status=%d", rc);
 if (ws_git_reply_of_done(rc) != WS_GIT_YES)
  wpe_ai_message("[AI] your index may still be the one of before that commit: git did not bring it along. "
                 "`git reset` does: it leaves your files as they are, and what you had staged is no longer staged",
                 WpeEditor->f[WpeEditor->mxedt]);
}

/**
 * ws_commit_begun_is_made - Did an earlier editor make the commit of this review before it was killed?
 * Return: 1 when the commit is in the branch; 0 when not, when none was begun or when git did not say.
 */
static int ws_commit_begun_is_made(void)
{
 char path[WPE_PATH_SIZE], cmd[WS_GIT_TEMPLATE_MAX + 2 * WPE_PATH_SIZE], q[WS_QUOTED_PATH_SIZE], qhead[WS_OBJECT_ID_ROOM + 8];
 char *text, *msg, *paths;
 WpeReadOutcome o;
 WsRoomInput in[2];
 WpeAiWaitScope scope;
 WsGitRoom use;
 size_t len = 0;
 int status = -1, made = 0;

 if (ws_open_path(WS_BEGUN_LEAF, path, sizeof path) != 0 || access(path, F_OK) != 0) return 0;
 text = ws_read_before_image(path, &len, &o);
 msg = text && len && text[len - 1] == '\0' ? text + strlen(text) + 1 : NULL;
 paths = msg && msg < text + len ? msg + strlen(msg) + 1 : NULL;
 if (paths && paths < text + len && ws_quote_whole(q, sizeof q, ck_dir) == 0 &&
     wpe_ai_shell_quote_whole(qhead, sizeof qhead, text) == 0 && ws_git_fmt(cmd, sizeof cmd, WS_BEGUN_FMT, q, qhead) == WPE_FMT_OK) {
  memset(&use, 0, sizeof use);
  memset(in, 0, sizeof in);
  in[0].leaf = "msg";
  in[0].bytes = msg;
  in[0].len = strlen(msg);
  in[1].leaf = "names";
  in[1].bytes = paths;
  in[1].len = (size_t)(text + len - paths);
  use.in = in;
  use.nin = 2;
  wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
  free(ws_git_run_with(WS_GITQ_WHERE, cmd, &status, WS_GIT_KIND_PLAIN, WPE_CONTAIN_SIGN_NONE, &use));
  made = wpe_ai_wait_scope_leave(&scope) == WPE_AI_WAIT_WHOLE && ws_git_reply_of_done(status) == WS_GIT_YES;      /* stopped: the review asks */
  wpe_ai_trace("changeset commit begun status=%d", status);
  if (made) {
   wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
   ws_commit_begun_index(text, paths, (size_t)(text + len - paths));
   (void)wpe_ai_wait_scope_leave(&scope);          /* stopped: the line above says what is left to do */
  }
 }
 free(text);
 return made;
}

static int ws_kept_list_read(const char *folder, WpeKeptList *l);

/** wpe_ai_changeset_run_unmark - See we_ai.h. */
int wpe_ai_changeset_run_unmark(FENSTER *f, const char *folder)
{
 char path[WPE_PATH_SIZE], *names;
 WpeKeptList list;
 WpeReadOutcome o;
 struct stat there;
 size_t len = 0;
 int rc = 0;

 (void)f;
 if (wpe_path_join(path, sizeof path, folder, WS_ADDED_LEAF) != 0 || access(path, F_OK) != 0) return 0;
 names = ws_read_before_image(path, &len, &o);
 if (!names) return 0;
 memset(&list, 0, sizeof list);
 /* A workspace that is gone has no index of ours left to mend; a list that is not whole names nothing to git. */
 if (len && names[len - 1] == '\0' && ws_kept_list_read(folder, &list) == 0 && stat(list.root, &there) == 0)
  rc = ws_added_take_back(list.root, names, len, NULL, 0) == 0 ? 0 : -1;
 wpe_kept_free(&list);
 free(names);
 return rc;
}

/** The words of the end of a run that did not end by itself: what the head says. */
static void ws_hookcmt_say_stop(FENSTER *f, const char *why, int ours, int moved)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 if (ours == 1)
  WPE_FMT_SHOWN(line, "[AI] your hooks were %s after the commit was made: it is in your branch, and your index is in step with it.", why);
 else if (ours == 0 && moved)
  WPE_FMT_SHOWN(line, "[AI] your hooks were %s; your branch moved while they ran (another git): nothing was committed by the editor.", why);
 else if (ours == 0)
  WPE_FMT_SHOWN(line, "[AI] your hooks were %s: nothing was committed by the editor.", why);
 else
  WPE_FMT_SHOWN(line, "[AI] your hooks were %s; whether the commit was made is not known: look at git log.", why);
 ws_say_notice(f, line);
}

/**
 * ws_hookcmt_settle - The line has ended (the children's owner says so): read what it left, put the index right, tell.
 * @f: any window of the editor; @a: the run; @how: how the wait ended; @status/@said: the line's status and words.
 * Return: 1 when the commit was made.
 */
static int ws_hookcmt_settle(FENSTER *f, WsHookCommit *a, int how, int status, const char *said)
{
 int ours, made;

 ws_git_room_finish(&a->room, &a->use, 1);                  /* reads `new`, drops the room */
 memset(&a->room, 0, sizeof a->room);                       /* the room is gone: nothing of it is dropped twice */
 ours = ws_hookcmt_ours(a);
 if (ours == 1) ws_hookcmt_reset(a, 1);
 else if (ours == 0) ws_hookcmt_reset(a, 0);
 wpe_ai_trace("changeset hooks end ours=%d status=%d", ours, status);
 made = ours == 1 && how == WS_HOOKS_ENDED;
 if (how != WS_HOOKS_ENDED) {
  ws_hookcmt_say_stop(f, a->why, ours, a->moved);
  return 0;
 }
 if (said && ws_say_text_block(f, said, WS_HOOK_SAID_LINES) == 0 && made)
  wpe_ai_message("[AI] your hooks ran", f);
 if (!made) {
  if (ours == 0 && a->moved)
   ws_say_failed(f, "commit", "the changeset", "your branch moved while the hooks ran (another git): nothing was committed by the editor");
  else
   ws_say_failed(f, "commit", "the changeset", "git or a hook refused it; your index was not changed, and what it said is in Messages");
  return 0;
 }
 wpe_ai_trace("changeset committed with hooks on the real files");
 wpe_ai_message("[AI] committed", f);
 return 1;
}

static void ws_hookcmt_free(WsHookCommit *a)
{
 if (a->room.path[0]) ws_git_room_finish(&a->room, NULL, 0);     /* a run that was never settled */
 free(a->answers[0].text);
 free(a->answers[1].text);
 ws_hookcmt_names_free(&a->names);
 free(a);
}

/** The stopped runs whose git part waits for the user's next act (Alt-A O, a commit), one for each review folder. */
#define WS_HOOK_PENDING_MAX 8
static WsHookCommit *ws_hook_pending[WS_HOOK_PENDING_MAX];

/** ws_hookcmt_pending_in - The stopped run of the review folder @dir, or NULL when it has none. */
static WsHookCommit *ws_hookcmt_pending_in(const char *dir)
{
 int i;

 for (i = 0; i < WS_HOOK_PENDING_MAX; i++)
  if (ws_hook_pending[i] && strcmp(ws_hook_pending[i]->review_dir, dir) == 0) return ws_hook_pending[i];
 return NULL;
}

/** ws_hookcmt_pending_has - Is @a still a stopped run of the table (it may have been settled since)? */
static int ws_hookcmt_pending_has(const WsHookCommit *a)
{
 int i;

 for (i = 0; a && i < WS_HOOK_PENDING_MAX; i++)
  if (ws_hook_pending[i] == a) return 1;
 return 0;
}

/** ws_hookcmt_pending_room - Is there a place in the table for one more stopped run? */
static int ws_hookcmt_pending_room(void)
{
 int i;

 for (i = 0; i < WS_HOOK_PENDING_MAX; i++)
  if (!ws_hook_pending[i]) return 1;
 return 0;
}

/** ws_hookcmt_pending_put - Keep @a as the stopped run of its folder.  Return: 0, or -1 when the table is full. */
static int ws_hookcmt_pending_put(WsHookCommit *a)
{
 int i;

 for (i = 0; i < WS_HOOK_PENDING_MAX; i++)
  if (!ws_hook_pending[i]) { ws_hook_pending[i] = a; return 0; }
 return -1;
}

/** ws_hookcmt_pending_drop - @a is settled: it is no longer in the table. */
static void ws_hookcmt_pending_drop(const WsHookCommit *a)
{
 int i;

 for (i = 0; i < WS_HOOK_PENDING_MAX; i++)
  if (ws_hook_pending[i] == a) ws_hook_pending[i] = NULL;
}

/**
 * ws_hookcmt_gone - Nothing holds the output of the stopped hooks any more: say so, ask nothing of git.
 *
 * What the user gets: after Esc the status row says, without a key of his, that the hooks have ended (or that a
 * program of theirs still runs), and which act shows what they left.  Called from the descriptors: it asks the
 * children's owner once and writes one line, and starts no git, waits for nothing and reads no key.
 */
static void ws_hookcmt_gone(void *run)
{
 WsHookCommit *a = run;
 char line[WPE_AI_REFUSAL_LINE_MAX];

 if (!ws_hookcmt_pending_has(a)) return;               /* it was settled meanwhile */
 a->over = 1;
 wpe_ai_trace("changeset hooks output gone rest_gone=%d", wpe_child_rest_gone(a->leader));
 if (wpe_child_rest_gone(a->leader))
  WPE_FMT_SHOWN(line, "%s", "[AI] your stopped hooks have ended; your next commit or the review settles what they left");
 else
  WPE_FMT_SHOWN(line, "%s", "[AI] your stopped hooks closed their output but a program of theirs still runs; the next commit or the review looks again");
 wpe_ai_trace("changeset hooks said %s", line);
 e_status_say_when_free(line);
}

/**
 * ws_hookcmt_settle_pending - At his next act: read what the stopped hooks left, put the index right, tell.
 * @f: any window of the editor.
 *
 * What the user gets: Alt-A O and a new commit first settle the run he stopped: what git did, the new files
 * made known to git taken away again when no commit was made, the listed files in step after one.  A program
 * of the hooks that still runs is said, and the run is kept for the next act.
 */
static int ws_hookcmt_settle_pending(FENSTER *f)
{
 WsHookCommit *a = ws_hookcmt_pending_in(ck_dir);         /* each folder has its own: this one's only */

 if (!a || !f) return 0;
 wpe_ai_trace("changeset hooks settle pending rest_gone=%d", wpe_child_rest_gone(a->leader));
 if (!wpe_child_rest_gone(a->leader)) {
  ws_say_notice(f, "[AI] a program of your stopped hooks still runs: whether the commit was made is not known yet.");
  return 1;
 }
 ws_hookcmt_pending_drop(a);
 (void)ws_hookcmt_settle(f, a, WS_HOOKS_STOPPED, -1, NULL);
 ws_hookcmt_free(a);
 return 0;
}

/** The git state files of a commit in progress that a partial commit cannot take or would forget. */
static const char *const ws_hookcmt_busy[] = { "MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD" };

/**
 * ws_hookcmt_busy_say - Is a merge, a cherry-pick or a revert in progress?  Say so and return 1.
 * What the user gets: said at once, before the question: git refuses a partial commit in a merge or a
 * cherry-pick, and in a revert it would commit and forget the revert with its conflict still open.
 */
static int ws_hookcmt_busy_say(FENSTER *f, const char *gitdir)
{
 char path[WPE_PATH_SIZE];
 size_t i;

 for (i = 0; gitdir && i < sizeof ws_hookcmt_busy / sizeof ws_hookcmt_busy[0]; i++)
  if (WPE_FMT_WHOLE(path, "%s/%s", gitdir, ws_hookcmt_busy[i]) == WPE_FMT_OK && access(path, F_OK) == 0) {
   ws_say_failed(f, "commit", "the changeset", "a merge, a cherry-pick or a revert is in progress: finish or abort it first");
   return 1;
  }
 return 0;
}

/**
 * ws_hookcmt_staged_other - Name a listed file of which the user has staged a version of his own.
 * @stage: the stage; @out/@n: receives the first such path ("" when none).  Return: 0, or -1 when git did not say.
 *
 * What the user gets: `--only` commits the disk's bytes of a listed file and his staged version of it is gone
 * (it stays when the hooks refuse), so the question says which file this is about.
 */
static int ws_hookcmt_staged_other(const WsStage *stage, char *staged_name, size_t n)
{
 WsHookNames nm;
 char *text;
 size_t len, at;
 int i, found = 0;

 (void)wpe_fmt_shown(staged_name, n, "%s", "");
 if (ws_hookcmt_names_take(stage, &nm) != 0) return -1;
 text = ws_hookcmt_ask("diff --cached --name-only -z", &len);       /* all he staged: no list of names to give git */
 for (at = 0; text && at < len; at += strlen(text + at) + 1)
  for (i = 0; i < nm.nlisted; i++)
   if (strcmp(text + at, nm.listed[i]) == 0) {
    if (!found) (void)wpe_fmt_shown(staged_name, n, "%s", text + at);
    found++;
    break;
   }
 free(text);
 ws_hookcmt_names_free(&nm);
 return found;
}

/**
 * ws_hookcmt_agreed - Refuse a commit that git cannot make partly, then ask the one question.
 * @f: any window of the editor; @stage: the stage.  Return: 1 when he said yes to run his hooks on his files.
 */
static int ws_hookcmt_agreed(FENSTER *f, WsStage *stage)
{
 char question[sizeof WS_HOOKS_ASK_REAL + 2 * WPE_PATH_SIZE + 80], staged[WPE_PATH_SIZE], *gitdir;
 int staged_count;

 if (ws_hookcmt_pending_in(ck_dir)) {          /* only a run pending in this folder shuts it out */
  ws_say_failed(f, "commit", "the changeset", "the hooks you stopped before are not settled yet: Alt-A O opens the review and settles them");
  return 0;
 }
 if (!ws_hookcmt_pending_room()) {
  ws_say_failed(f, "commit", "the changeset", "hooks you stopped in other folders are still not settled: settle them there first");
  return 0;
 }
 gitdir = ws_git_dir();
 if (ws_hookcmt_busy_say(f, gitdir)) {
  free(gitdir);
  return 0;
 }
 free(gitdir);
 staged_count = ws_hookcmt_staged_other(stage, staged, sizeof staged);
 if (staged_count == 1)
  WPE_FMT_SHOWN(question, "%s  Your staged version of %s is replaced by the reviewed file.", WS_HOOKS_ASK_REAL, staged);
 else if (staged_count > 1)
  WPE_FMT_SHOWN(question, "%s  Your staged versions of %s and %d more %s are replaced by the reviewed files.",
                WS_HOOKS_ASK_REAL, staged, staged_count - 1, staged_count == 2 ? "file" : "files");
 else
  WPE_FMT_SHOWN(question, "%s", WS_HOOKS_ASK_REAL);
 wpe_ai_trace("changeset hooks asked");
 if (e_message_default_no(question, f) != 'Y') {
  ws_say_notice(f, "[AI] not committed: you chose not to run the hooks on your files.");
  return 0;
 }
 return 1;
}

/**
 * ws_hookcmt_begin - Build the commit line and start it on the loop.
 * @f: any window; @stage/@where: the stage and the head; @w: receives the started wait.
 * Return: the record of the run (its room is the wait's), or NULL when nothing was started (said).
 */
static WsHookCommit *ws_hookcmt_begin(FENSTER *f, WsStage *stage, const WsCommitWhere *where, WsHookWait *w)
{
 char cmd[WS_GIT_TEMPLATE_MAX + 12 * WPE_PATH_SIZE], q[WS_QUOTED_PATH_SIZE], qh[WS_QUOTED_PATH_SIZE], qs[WS_QUOTED_PATH_SIZE];
 char added[WPE_PATH_SIZE] = "/dev/null", qa[WS_QUOTED_PATH_SIZE];
 WpeReadAsk readask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, WS_HOOK_RESULT_MAX);
 WsHookCommit *a;

 if (ws_open_path(WS_ADDED_LEAF, added, sizeof added) != 0) WPE_FMT_SHOWN(added, "%s", "/dev/null");      /* no folder: nothing is written down */
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_quote_whole(qh, sizeof qh, where->head) != 0 ||
     ws_quote_whole(qs, sizeof qs, where->sym) != 0 || ws_quote_whole(qa, sizeof qa, added) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_HOOKCMT_FMT, q, qh, qs, qa) != WPE_FMT_OK) {
  ws_say_failed(f, "run", "your hooks", WS_NAME_TOO_LONG);
  return NULL;
 }
 a = calloc(1, sizeof *a);
 if (!a || ws_hookcmt_names_take(stage, &a->names) != 0) {
  free(a);
  ws_say_failed(f, "run", "your hooks", "there is no memory for it");
  return NULL;
 }
 a->ask = readask;
 WPE_FMT_SHOWN(a->old_head, "%s", where->head);
 WPE_FMT_SHOWN(a->review_dir, "%s", ck_dir);
 WPE_FMT_SHOWN(a->ck_leaf, "%s", ck_leaf);
 ws_hookcmt_use(a);
 wpe_contain_hooks_real_files(1);
 if (ws_hook_wait_begin(w, cmd, stage, &a->use, 0) != 0) {
  wpe_contain_hooks_real_files(0);
  ws_hookcmt_free(a);
  ws_say_failed(f, "run", "your hooks", "they could not be started");
  return NULL;
 }
 wpe_contain_hooks_real_files(0);
 a->room = w->room;
 a->leader = w->leader;
 return a;
}

/**
 * ws_commit_with_hooks - Ask once, then make the one commit with the user's hooks on his own files.
 * @f: any window of the editor; @stage: the stage, published (its lists and its message); @where: the head seen.
 * Return: 1 when the commit was made.
 *
 * What the user gets: where the system cannot keep the hooks in a private copy (macOS), `c` still commits in a
 * repository that has husky or pre-commit: it says what will happen, and on yes makes one plain
 * `git commit --only` of the reviewed files with the hooks.  A hook or git that refuses leaves the index as it
 * was, and what it printed is in Messages.  After an Esc the words wait for the group to end and come from git.
 */
static int ws_commit_with_hooks(FENSTER *f, WsStage *stage, const WsCommitWhere *where)
{
 char q[WS_QUOTED_PATH_SIZE];
 WsHookCommit *a;
 WsHookWait w;
 int how, made;

 if (!ws_hookcmt_agreed(f, stage)) return 0;
 a = ws_hookcmt_begin(f, stage, where, &w);
 if (!a) return 0;
 (void)ws_hookcmt_pending_put(a);                      /* ws_hookcmt_agreed saw to it that there is a place */
 wpe_ai_capture_on_gone(w.run.cap, ws_hookcmt_gone, a);
 how = ws_hook_wait_run(&w);
 a->room = w.room;
 a->why = how == WS_HOOKS_STOPPED ? "stopped" : "out of time";
 if (how != WS_HOOKS_ENDED) {
  /* What git did is asked at his next act (ws_hookcmt_settle_pending): a question to git now would be
     refused inside the wait he stopped.  The end of the hooks is said by ws_hookcmt_gone, when it comes. */
  if (!a->over) {
   WPE_FMT_SHOWN(q, "[AI] your hooks were %s; a program of theirs still runs: this says when it has ended.", a->why);
   ws_say_notice(f, q);
  }
  free(w.run.result);
  return 0;                                           /* a stays in ws_hook_pending */
 }
 ws_hookcmt_pending_drop(a);
 made = ws_hookcmt_settle(f, a, how, w.run.status, w.run.result);
 free(w.run.result);
 ws_hookcmt_free(a);
 return made;
}

/**
 * ws_hook_report_output - Show everything the editor kept of what the hooks printed, in the one box.
 * @f: any window of the editor; @said: the kept tail of the output; @title: the box's caption;
 * @own: this was the run with the user's own network and home.
 *
 * What the user gets: Messages shows the last lines only; here the whole kept output is reachable (Home
 * shows its first line), opened on its end, with the note that says what the hooks ran without.  Esc closes it;
 * g, the one other key, runs them again with it.  g is an answer like any that acts: a key typed before the
 * box was there is dropped, and Enter answers nothing.
 * Return: 1 when the user asked for that second run.
 */
static int ws_hook_report_output(FENSTER *f, const char *said, const char *title, int own)
{
 WpeBoxRows *rows = wpe_box_rows_new();
 WpeBoxAsk ask = { "review-hook-output", " g run with your network and home  Esc closes ", NULL, "G", "G", 0, 1, WPE_BOX_ALL, 1 };
 int sec = rows ? wpe_box_section(rows, NULL) : -1, key = WPE_ESC, offer;
 char *note = ws_hook_report_note(own, &offer);
 const char *p = said;

 if (!offer) {
  ask.hint = " Esc closes ";
  ask.accept = ask.free_keys = "";
 }
 while (sec >= 0 && p && *p) {
  size_t len = strcspn(p, "\n");

  if (wpe_box_line(rows, sec, p, len, WPE_BOX_ATTR_DEFAULT) != 0) sec = -1;
  p += len;
  if (*p == '\n') p++;
 }
 if (sec >= 0) sec = note && wpe_box_line(rows, sec, note, strlen(note), f->fb->db.fb) == 0 ? sec : -1;
 if (sec >= 0) key = wpe_ai_box_ask(f, rows, title, &ask);
 wpe_box_rows_free(rows);
 free(note);
 return offer && key == WS_HOOK_REPORT_KEY_OWN;
}

/**
 * ws_last_line - The last line of a text that is not empty, for the pane.
 * @text: the output; @out/@sz: receive it.
 */
static void ws_last_line(const char *text, char *out, size_t sz)
{
 const char *p = text, *last = NULL;
 size_t llen = 0;

 while (p && *p) {
  size_t len = strcspn(p, "\n");

  if (len) { last = p; llen = len; }
  p += len;
  if (*p == '\n') p++;
 }
 if (!last) { (void)wpe_fmt_shown(out, sz, "the command failed"); return; }
 (void)wpe_fmt_shown(out, sz, "%.*s", (int)llen, last);
}

/**
 * ws_say_hooks_refused_words - Say in Messages that the hooks refused the commit, with their own words.
 * @f: any window of the editor; @r: the run, which a hook refused.
 *
 * What the user gets: a refusal is named as one whether or not the hooks also changed files, so a
 * hook that refuses and offers its fixes is never taken for a hook that accepted.
 */
static void ws_say_hooks_refused_words(FENSTER *f, const WsHookRun *r)
{
 wpe_ai_trace("changeset hooks refused");
 wpe_ai_message("[AI] your hooks refused the commit:", f);
 if (ws_say_text_block(f, r->said, WS_HOOK_SAID_LINES) == 0) wpe_ai_message("(it printed nothing)", f);
}

/**
 * ws_say_hooks_refused - Tell the user a hook refused the commit, with what it printed.
 * @f: any window of the editor; @r: the run; @own: as ws_hook_report_output.
 *
 * What the user gets: the end of the hook's own words in Messages and its last line in the pane, the
 * whole kept output in a box, and nothing staged, committed or changed in the real repository.
 * Return: 1 when the user asked to run them again with his own network and home.
 */
static int ws_say_hooks_refused(FENSTER *f, const WsHookRun *r, int own)
{
 char reason[600];

 ws_say_hooks_refused_words(f, r);
 ws_last_line(r->said, reason, sizeof reason);
 ws_say_failed(f, "commit", "the changeset", reason);
 return ws_hook_report_output(f, r->said, " Your hooks refused the commit ", own);
}

/**
 * ws_say_commit_failed - Say that the copy's commit failed for a reason no hook gave, in git's words.
 * @f: any window of the editor; @r: the run, whose @said holds what git printed.
 *
 * What the user gets: a locked branch or a missing identity is told as it is, with git's last line in
 * the pane (the first line, as every commit failure shows it) and "not committed" in the trace, instead of a box that claims their hooks refused.
 */
/**
 * ws_say_commit_reason - Say in the pane why the commit was not made, with the way out of a leftover index.lock.
 * @f: any window of the editor; @reason: git's first line.
 *
 * What the user gets: a commit refused for an index.lock names the file (git's own line does) and says that
 * the lock may be removed when no git runs, as git itself says, so the user can act on it.
 */
static void ws_say_commit_reason(FENSTER *f, const char *reason)
{
 char said[700];

 if (strstr(reason, "index.lock")) {
  WPE_FMT_SHOWN(said, "%s  If no git is running, that lock is a leftover (a git or a commit was killed): remove the file and commit again.",
                reason);
  reason = said;
 }
 ws_say_failed(f, "commit", "the changeset", reason);
}

/** ws_say_commit_failed - ws_say_commit_reason of what the copy's commit printed, and "not committed" in the trace. */
static void ws_say_commit_failed(FENSTER *f, const WsHookRun *r)
{
 char reason[600];

 wpe_ai_trace("changeset not committed");
 ws_output_reason(r->said, r->commit_failed, reason, sizeof reason);
 ws_say_commit_reason(f, reason);
}

/**
 * ws_say_hooks_outcome - Say why the hooks' run gave no commit: three outcomes, three sentences, three trace lines.
 * @f: any window of the editor; @r: the run, which ended in no accepted commit; @own: as ws_hook_report_output.
 *
 * What the user gets: a run they stopped, a run the limit stopped (with the option that sets a longer
 * one), and a refusal with the hook's own words are never taken for one another.
 * Return: 1 when the user asked to run the hooks again with his own network and home.
 */
static int ws_say_hooks_outcome(FENSTER *f, const WsHookRun *r, int own)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 if (r->how == WS_HOOKS_STOPPED) {
  wpe_ai_trace("changeset hooks stopped");
  wpe_ai_message("[AI] you stopped your hooks: not committed", f);
  return 0;
 }
 if (r->how == WS_HOOKS_TIMED_OUT) {
  wpe_ai_trace("changeset hooks timed out");
  WPE_FMT_SHOWN(line, "[AI] your hooks did not end in %d s and were stopped: not committed.", ws_hook_time_limit());
  wpe_ai_message(line, f);
  wpe_ai_message("Command limit in Options > AI > Advanced sets a longer one.", f);
  WPE_FMT_SHOWN(line, "[AI] your hooks did not end in %d s and were stopped: not committed. Command limit in Options > AI > Advanced sets a longer one.",
                ws_hook_time_limit());
  wpe_ai_pane_error(f, line);
  if (ws_text_lines(r->said) > 0) {
   (void)ws_say_text_block(f, r->said, WS_HOOK_SAID_LINES);
   return ws_hook_report_output(f, r->said, " Your hooks did not end in time ", own);
  }
  return 0;
 }
 if (r->refused)
  return ws_say_hooks_refused(f, r, own);
 if (r->commit_failed) {
  ws_say_commit_failed(f, r);
  return 0;
 }
 ws_say_failed(f, "check", "the commit in a copy", "your hooks' run could not be read back");
 return 0;
}

/* ---- the hooks' question: what the hooks changed, shown whole in the one box -----------------------
   A summary names every file with its counts, then each file's whole diff.  A key that writes is taken
   only after everything it covers was on the screen (the box's gate); an item too long to show is never
   applied.  Messages keeps the names and the outcomes, never a cut body. */

#define WS_ITEM_ROWS_MAX   400     /* the most wrapped rows of one item's diff the user is asked to read */
#define WS_ITEM_HEAD_ROWS  20      /* the rows of a too long item that are shown */
#define WS_PRESENT_TITLE   " apply the hook's changes ? "
#define WS_PRESENT_HINT    " a all  f each  w without  Esc no commit "
#define WS_PRESENT_FREE    " f each  w without  Esc no commit "
#define WS_PRESENT_NONE_HINT " w commit without  Esc no commit "
#define WS_PRESENT_NONE_FREE " w commit without  Esc no commit "
#define WS_PRESENT_ACCEPT  "AFW"
#define WS_PRESENT_FREE_KEYS "FW"
#define WS_PRESENT_NONE_KEYS "W"
#define WS_REFUSED_HINT    " a apply all  f each  Esc nothing "
#define WS_REFUSED_FREE    " f each  Esc nothing "
#define WS_REFUSED_ACCEPT  "AF"
#define WS_REFUSED_FREE_KEYS "F"
#define WS_REFUSED_NOT_APPLIED "[AI] the hooks' fixes were not applied"
#define WS_REFUSED_APPLIED "[AI] applied %d of the hooks' fixes. Not committed: press c again."
#define WS_EACH_TITLE      " apply this file's changes ? "
#define WS_EACH_HINT       " y apply  n skip  Esc stop "
#define WS_EACH_FREE       " n skip  Esc stop "
#define WS_WHY_TOO_LONG_SHOW "too long to show here"
#define WS_TOO_LONG_LINE   "too long to show here: not applied. Run the tool that made it yourself."
#define WS_NOT_COMMITTED_UNANSWERED "[AI] not committed: the hooks' changes were left unanswered"
#define WS_PRESENT_NO_MEMORY_LINE "[AI] the hooks' changes cannot be shown: no memory left"
/* Test-only seam ai-hook-box-no-rows (we_testseam.h): the rows of the hooks'
   question cannot be made, as when memory runs out. */

/** What the hooks' question can come to. */
typedef enum { WS_PRESENT_ACCEPTED, WS_PRESENT_REFUSED } WsPresentMode;
typedef enum { WS_ANSWER_COMMIT_WITH, WS_ANSWER_COMMIT_WITHOUT, WS_ANSWER_APPLY_ONLY, WS_ANSWER_NOTHING } WsHookAnswer;

/** The box's rows, and what is known of each item: its section, its counts, and whether it is too long to show. */
typedef struct {
 WpeBoxRows *rows;
 int        *section;      /* the section of item i */
 int        *plus, *minus; /* the lines its diff adds and removes */
 int        *too_long;     /* shown by its head only, never applied */
 int         n;
 int         msg_section;  /* the section of the message the hooks left, or -1 */
} WsPresent;

/** ws_present_free - Let go of the rows and the per-item notes. */
static void ws_present_free(WsPresent *p)
{
 wpe_box_rows_free(p->rows);
 free(p->section);
 free(p->plus);
 free(p->minus);
 free(p->too_long);
 memset(p, 0, sizeof *p);
}

/**
 * ws_present_diff - The diff of one item, from the bytes the hooks left and the bytes the review listed.
 * @ch: the change.  Return: the text wpe_ai_diff makes (space, - or + before each line), to free.
 */
static char *ws_present_diff(const WsHookChange *ch)
{
 return wpe_ai_diff(ch->old_text ? ch->old_text : "", ch->new_text ? ch->new_text : "");
}

/**
 * ws_present_count - Count the lines a diff adds and removes.
 * @d: the diff; @plus/@minus: receive the counts.
 */
static void ws_present_count(const char *d, int *plus, int *minus)
{
 const char *p = d;

 *plus = *minus = 0;
 while (p && *p) {
  size_t len = strcspn(p, "\n");

  if (len && p[0] == '+') (*plus)++;
  if (len && p[0] == '-') (*minus)++;
  p += len;
  if (*p == '\n') p++;
 }
}

/**
 * ws_present_attr - The colour a diff line is drawn in: green for an added line, red for a removed one.
 * @f: the window (its colours); @line: the diff line.
 */
static int ws_present_attr(const FENSTER *f, const char *line)
{
 if (line[0] == '+') return f->fb->dy.fb;
 if (line[0] == '-') return f->fb->db.fb;
 return WPE_BOX_ATTR_DEFAULT;
}

/**
 * ws_present_head_bytes - How many bytes of a line the head of a too long item shows.
 * @p/@len: the line; @room: the most bytes the head may spend on it.
 *
 * What the user gets: the head of an item is rows, not lines, so a single enormous line cannot make
 * the head as long as the item.  The cut falls between characters.
 */
static size_t ws_present_head_bytes(const char *p, size_t len, size_t room)
{
 size_t take = len < room ? len : room;

 while (take > 0 && take < len && ((unsigned char)p[take] & 0xC0) == 0x80) take--;
 return take;
}

/** The words a changed line that ends in blanks is followed by: a padded row shows no blank. */
#define WS_BLANKS_MARK " [trailing blanks]"

/**
 * ws_present_ends_in_blanks - Is this diff line an added or removed line that ends in a space or a tab?
 * @p/@len: the line, with its + or - first.
 */
static int ws_present_ends_in_blanks(const char *p, size_t len)
{
 if (len < 2 || (p[0] != '+' && p[0] != '-')) return 0;
 return p[len - 1] == ' ' || p[len - 1] == '\t';
}

/**
 * ws_present_line_add - Put one line of a diff in a section, marking trailing blanks.
 * @f: the window; @rows/@sec: where; @p/@len: the whole line; @take: how many of its bytes to put.
 * Return: 0, or -1 when memory is short.
 *
 * What the user gets: `-int x;` and `+int x; ` do not read the same, because the box pads every row and
 * a blank at the end of a changed line would be invisible; the changed line says so in words.
 */
static int ws_present_line_add(const FENSTER *f, WpeBoxRows *rows, int sec, const char *p, size_t len, size_t take)
{
 int attr = ws_present_attr(f, p), rc;
 char *marked;
 WpeFmtText t;

 if (take != len || !ws_present_ends_in_blanks(p, len)) return wpe_box_line(rows, sec, p, take, attr);
 /* The whole line, and the mark: the box wraps the text it is given. */
 wpe_fmt_begin_heap(&t);
 wpe_fmt_add_bytes(&t, p, len);
 wpe_fmt_add(&t, "%s", WS_BLANKS_MARK);
 marked = wpe_fmt_end_heap(&t, NULL);
 if (!marked) return -1;
 rc = wpe_box_line(rows, sec, marked, strlen(marked), attr);
 free(marked);
 return rc;
}

/**
 * ws_present_lines_add - Put the lines of a diff in a section.
 * @f: the window; @rows/@sec: where; @d: the diff; @max_rows: stop once the section has this many rows at
 * @width (0: no stop).
 * Return: 0, or -1 when memory is short.
 */
static int ws_present_lines_add(const FENSTER *f, WpeBoxRows *rows, int sec, const char *d, int max_rows, int width)
{
 const char *p = d;

 while (p && *p) {
  size_t len = strcspn(p, "\n"), take = len;

  if (max_rows > 0) take = ws_present_head_bytes(p, len, (size_t)max_rows * (size_t)width);
  if (len && ws_present_line_add(f, rows, sec, p, len, take) != 0) return -1;
  /* The rows of this item alone are counted: a layout of the whole box for each line made the question
     over many long items take the square of their number. */
  if (max_rows > 0 && wpe_box_section_rows_at(rows, sec, width) >= max_rows) return 0;
  p += len;
  if (*p == '\n') p++;
 }
 return 0;
}

/**
 * ws_present_rows_of - How many wrapped rows a diff takes at a width.
 * @f: the window; @d: the diff; @width: the columns of a row.
 */
static int ws_present_rows_of(const FENSTER *f, const char *d, int width)
{
 WpeBoxRows *scratch = wpe_box_rows_new();
 int sec, rows = 0;

 if (!scratch) return WS_ITEM_ROWS_MAX + 1;
 sec = wpe_box_section(scratch, NULL);
 if (sec >= 0 && ws_present_lines_add(f, scratch, sec, d, 0, width) == 0) {
  wpe_box_wrap(scratch, width);
  rows = wpe_box_section_rows(scratch, sec);
 } else {
  rows = WS_ITEM_ROWS_MAX + 1;
 }
 wpe_box_rows_free(scratch);
 return rows;
}

/**
 * ws_present_item_too_long - Is this item too long to be shown, and so never applied?
 * @f: the window; @ch: the change; @d: its diff; @width: the box's row width.
 *
 * What the user gets: what the editor cannot ask them to read, it does not write.  An item over
 * WS_HOOK_OUT_MAX bytes or over WS_ITEM_ROWS_MAX rows at the box's width is shown by its head only.
 */
static int ws_present_item_too_long(const FENSTER *f, const WsHookChange *ch, const char *d, int width)
{
 if (ch->new_len > WS_HOOK_OUT_MAX || ch->old_len > WS_HOOK_OUT_MAX) return 1;
 return ws_present_rows_of(f, d, width) > WS_ITEM_ROWS_MAX;
}

/**
 * ws_present_not_a_line_diff - Is this item's change too big for the diff maker to show line by line?
 * @ch: the change; @plus/@minus: receive the line counts of the new and the old text when it is.
 * Return: 1 when the diff maker gives up on it (it answers one summary line), 0 otherwise.
 *
 * What the user gets: a file of thousands of lines is counted by its lines and never offered as if the
 * one summary line were its whole diff, so nothing is written that the box did not show.
 */
static int ws_present_not_a_line_diff(const WsHookChange *ch, int *plus, int *minus)
{
 return wpe_ai_diff_is_large(ch->old_text ? ch->old_text : "", ch->new_text ? ch->new_text : "", minus, plus);
}

/**
 * ws_present_summary_line - Write the summary line of one item.
 * @out/@n: the buffer; @ch: the change; @plus/@minus: its counts; @too_long: it cannot be shown.
 *
 * `M t.c  +12 -40`, `A gen/new.c  +3`, and after the counts why it will not be applied.
 */
static void ws_present_summary_line(char *out, size_t n, const WsHookChange *ch, int plus, int minus, int too_long)
{
 WpeFmtText t;

 wpe_fmt_begin_shown(&t, out, n);
 wpe_fmt_add(&t, "%c %s  +%d", ch->status, ch->rel, plus);
 if (ch->status != 'A') wpe_fmt_add(&t, " -%d", minus);
 if (ch->why_not) wpe_fmt_add(&t, "  cannot be applied: %s", ch->why_not);
 else if (too_long) wpe_fmt_add(&t, "  too long to show: not applied");
 else if (ch->unlisted) wpe_fmt_add(&t, "  not in the review: only f applies it");
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED) out[0] = '\0';
}

/**
 * ws_say_whole - Say one line in Messages whole: Messages wraps it at its own width, nothing is cut.
 * @f: any window of the editor; @text: the line.
 *
 * A control byte becomes a question mark, so what a hook named or wrote can never move the cursor.
 */
static void ws_say_whole(FENSTER *f, const char *text)
{
 char *line = strdup(text);
 size_t i;

 if (!line) return;
 for (i = 0; line[i]; i++) {
  unsigned char ch = (unsigned char)line[i];

  if ((ch < ' ' && ch != '\t') || ch == 0x7f) line[i] = '?';
 }
 wpe_ai_message(line, f);
 free(line);
}

/**
 * ws_hook_chosen_count - How many files the user chose to apply.
 * @r: the run; @chosen: one flag per change.
 */
static int ws_hook_chosen_count(const WsHookRun *r, const int *chosen)
{
 int i, n = 0;

 for (i = 0; i < r->nch; i++)
  if (chosen[i]) n++;
 return n;
}

/**
 * ws_present_item_add - Make the section of one item: its heading and its diff, or its head when too long.
 * @f: the window; @P: the rows; @r/@i: the run and the item; @d: its diff; @width: the box's row width.
 * Return: 0, or -1 when memory is short.
 */
static int ws_present_item_add(const FENSTER *f, WsPresent *P, const WsHookRun *r, int i, const char *d, int width)
{
 const WsHookChange *ch = &r->ch[i];
 int sec = wpe_box_section(P->rows, ch->rel);

 if (sec < 0) return -1;
 P->section[i] = sec;
 if (ch->why_not) {
  char *why = wpe_fmt_dup("cannot be applied: %s", ch->why_not);
  if (!why) return -1;
  if (wpe_box_line(P->rows, sec, why, strlen(why), f->fb->db.fb) != 0) {
   free(why);
   return -1;
  }
  free(why);
 }
 if (!P->too_long[i]) return ws_present_lines_add(f, P->rows, sec, d, 0, width);
 if (ws_present_lines_add(f, P->rows, sec, d, WS_ITEM_HEAD_ROWS, width) != 0) return -1;
 return wpe_box_line(P->rows, sec, WS_TOO_LONG_LINE, strlen(WS_TOO_LONG_LINE), f->fb->db.fb);
}

/**
 * ws_present_item_note - Measure one item: its diff counts and whether it is too long, and add its summary line.
 * @f: the window; @P/@r/@i: the rows, the run and the item; @d: its diff; @width: the box's row width.
 * Return: 0, or -1 when memory is short.
 */
static int ws_present_item_note(const FENSTER *f, WsPresent *P, const WsHookRun *r, int i, const char *d, int width)
{
 char line[WPE_PATH_SIZE + 200];

 if (ws_present_not_a_line_diff(&r->ch[i], &P->plus[i], &P->minus[i])) {
  P->too_long[i] = 1;                   /* a diff that is a summary line shows nothing of the change */
 } else {
  ws_present_count(d, &P->plus[i], &P->minus[i]);
  P->too_long[i] = ws_present_item_too_long(f, &r->ch[i], d, width);
 }
 ws_present_summary_line(line, sizeof line, &r->ch[i], P->plus[i], P->minus[i], P->too_long[i]);
 char *dup = wpe_fmt_dup("%s", line);
 if (!dup) return -1;
 int rc = wpe_box_line(P->rows, 0, dup, strlen(dup), WPE_BOX_ATTR_DEFAULT);
 free(dup);
 return rc;
}

/**
 * ws_present_test_no_rows - Does the test hook ask for the rows of the question to fail?
 * Return: 1 only when a test run armed the seam; a user's session never has it.
 */
static int ws_present_test_no_rows(void)
{
 return wpe_test_fault_count(WPE_TEST_FAULT_AI_HOOK_BOX_NO_ROWS) != 0;
}

/**
 * ws_present_message_add - Add the message the hooks left, whole, as a section of the question.
 * @P: the rows; @text: the message; @into: the section to add the lines to, or -1 for a section of its own.
 * Return: 0, or -1 when memory is short.
 */
static int ws_present_message_add(WsPresent *P, const char *text, int into)
{
 int sec = into >= 0 ? into : wpe_box_section(P->rows, "the commit message your hooks left:");
 const char *p = text;

 if (sec < 0) return -1;
 P->msg_section = sec;
 while (p && *p) {
  size_t len = strcspn(p, "\n");

  if (wpe_box_line(P->rows, sec, p, len, WPE_BOX_ATTR_DEFAULT) != 0) return -1;
  p += len;
  if (*p == '\n') p++;
 }
 return 0;
}

/**
 * ws_present_output_add - Add what the hooks printed as the last section of the question.
 * @P: the rows; @said: the kept tail of the output.
 * Return: 0, or -1 when memory is short.
 */
static int ws_present_output_add(WsPresent *P, const char *said)
{
 int sec = wpe_box_section(P->rows, "what your hooks printed:");
 const char *p = said;

 while (sec >= 0 && p && *p) {
  size_t len = strcspn(p, "\n");

  if (len && wpe_box_line(P->rows, sec, p, len, WPE_BOX_ATTR_DEFAULT) != 0) return -1;
  p += len;
  if (*p == '\n') p++;
 }
 return sec >= 0 ? 0 : -1;
}

/**
 * ws_present_make - Build the rows of the hooks' question: the summary, then each item's diff.
 * @f: the window; @r: the run (every change judged); @mode: accepted or refused; @P: receives the rows.
 * Return: 0, or -1 when memory is short.
 *
 * What the user gets: the first screen names every file the hooks changed with its counts, however
 * many there are; below it each file's whole diff, in the order of the summary.  A refusal offers
 * only file fixes, never a commit message for a commit that is not going to be made.
 */
static int ws_present_make(const FENSTER *f, const WsHookRun *r, WsPresentMode mode, WsPresent *P)
{
 int i, width = wpe_ai_box_wrap_width(), rc = 0, room = r->nch ? r->nch : 1;
 int message_item = mode == WS_PRESENT_ACCEPTED && r->msg_differs;
 char **diff = calloc((size_t)room, sizeof *diff);

 memset(P, 0, sizeof *P);
 P->n = r->nch;
 P->msg_section = -1;
 P->rows = wpe_box_rows_new();
 P->section = calloc((size_t)room, sizeof *P->section);
 P->plus = calloc((size_t)room, sizeof *P->plus);
 P->minus = calloc((size_t)room, sizeof *P->minus);
 P->too_long = calloc((size_t)room, sizeof *P->too_long);
 if (!diff || !P->rows || !P->section || !P->plus || !P->minus || !P->too_long || ws_present_test_no_rows() ||
     wpe_box_section(P->rows, r->nch ? "your hooks changed these files:" : "your hooks left another commit message:") != 0)
  rc = -1;
 if (rc == 0 && message_item && ws_present_message_add(P, r->msg, r->nch ? -1 : 0) != 0) rc = -1;
 for (i = 0; rc == 0 && i < r->nch; i++) {
  diff[i] = ws_present_diff(&r->ch[i]);
  if (!diff[i] || ws_present_item_note(f, P, r, i, diff[i], width) != 0) rc = -1;
 }
 for (i = 0; rc == 0 && i < r->nch; i++)
  if (ws_present_item_add(f, P, r, i, diff[i], width) != 0) rc = -1;
 if (rc == 0 && ws_text_lines(r->said) > 0 && ws_present_output_add(P, r->said) != 0) rc = -1;
 for (i = 0; diff && i < r->nch; i++) free(diff[i]);
 free(diff);
 if (rc != 0) ws_present_free(P);
 return rc;
}

/**
 * ws_present_applicable - Can the editor apply this item if the user says yes?
 * @r: the run; @P: the rows and notes; @i: the item.
 */
static int ws_present_applicable(const WsHookRun *r, const WsPresent *P, int i)
{
 return r->ch[i].why_not == NULL && !P->too_long[i] && !r->ch[i].unlisted;
}

/**
 * ws_present_askable - Can the editor apply this item if the user says yes to it alone?
 * @r: the run; @P: the rows and notes; @i: the item.
 *
 * A tracked file the review did not list is askable in file by file only: `a` never writes it.
 */
static int ws_present_askable(const WsHookRun *r, const WsPresent *P, int i)
{
 return r->ch[i].why_not == NULL && !P->too_long[i];
}

/**
 * ws_present_count_applicable - How many items the user can say yes to (all at once or one by one).
 * @r: the run; @P: the rows and notes.
 */
static int ws_present_count_applicable(const WsHookRun *r, const WsPresent *P)
{
 int i, n = 0;

 for (i = 0; i < r->nch; i++)
  if (ws_present_askable(r, P, i)) n++;
 return n;
}

/* Test-only seam ai-hook-each-not-shown (we_testseam.h): the second file's box
   of the file by file question cannot be drawn. */
/* What Messages says when a box of the file by file question could not be put up. */
#define WS_EACH_NOT_SHOWN "[AI] a box could not be put up: the files not yet answered are not applied"
/* The place of the file by file question the test hook cuts: the box after the first. */
#define WS_TEST_EACH_CUT_AT 1

/**
 * ws_each_box_ask - Put up the box of one file of the file by file question and read the key.
 * @f: the window; @P: the rows; @ask: the box; @asked: how many files were asked before this one.
 * Return: the key, or WPE_AI_BOX_NOT_SHOWN when the box could not be drawn (under the test hook the
 * box after the first never is).
 */
static int ws_each_box_ask(FENSTER *f, WsPresent *P, const WpeBoxAsk *ask, int asked)
{
 if (asked == WS_TEST_EACH_CUT_AT && wpe_test_fault_count(WPE_TEST_FAULT_AI_HOOK_EACH_NOT_SHOWN) != 0) return WPE_AI_BOX_NOT_SHOWN;
 return wpe_ai_box_ask(f, P->rows, WS_EACH_TITLE, ask);
}

/**
 * ws_hook_ask_each - Ask about each file the editor can apply, one box each.
 * @f: the window; @r: the run; @P: the rows; @chosen: receives 1 for each file answered yes.
 *
 * What the user gets: for each file, its own diff at the top of the box and a y that works only once
 * that file was on the screen; n skips it; Esc stops asking and the files not yet answered are no.
 * A box that could not be put up stops the questions the same way and Messages says so, so a file is
 * never taken as refused by a key the user did not press.
 * Each file is a new question, so keys typed ahead answer none of them.
 */
static void ws_hook_ask_each(FENSTER *f, const WsHookRun *r, WsPresent *P, int *chosen)
{
 int i, asked = 0;

 for (i = 0; i < r->nch; i++) {
  WpeBoxAsk ask = { "review-hook-each", WS_EACH_HINT, WS_EACH_FREE, "YN", "N", 0, 0, 0, 1 };
  int key;

  if (!ws_present_askable(r, P, i)) continue;
  ask.section = P->section[i];
  key = ws_each_box_ask(f, P, &ask, asked++);
  if (key == WPE_AI_BOX_NOT_SHOWN) {
   wpe_ai_trace("changeset hook each box not shown");
   wpe_ai_message(WS_EACH_NOT_SHOWN, f);
   return;
  }
  if (key == WPE_ESC) return;
  chosen[i] = key == 'Y';
 }
}

/**
 * ws_present_say - Say in Messages what the hooks changed: every file, with its counts.
 * @f: the window; @r: the run; @P: the rows and notes.
 */
static void ws_present_say(FENSTER *f, const WsHookRun *r, const WsPresent *P)
{
 char line[WPE_PATH_SIZE + 200];
 int i;

 if (r->nch == 0)
  wpe_ai_message("[AI] your hooks left another commit message than the one you typed", f);
 else
  wpe_ai_message("[AI] your hooks changed the commit: it differs from the files the review listed", f);
 for (i = 0; i < r->nch; i++) {
  ws_present_summary_line(line, sizeof line, &r->ch[i], P->plus[i], P->minus[i], P->too_long[i]);
  ws_say_whole(f, line);
 }
}

#define WS_MSG_TITLE " use this commit message ? "
#define WS_MSG_HINT  " y use it  n keep mine  Esc stop "
#define WS_MSG_FREE  " n keep mine  Esc stop "

/**
 * ws_hook_ask_message - Ask whether the commit takes the message the hooks left.
 * @f: the window; @P: the rows, whose message section is shown whole.
 * Return: 1 when the user said yes.
 *
 * What the user gets: a trailer or a ticket number a hook added is shown whole and is never written into the
 * commit without a yes, since a line such as Signed-off-by is a statement in the user's name.
 */
static int ws_hook_ask_message(FENSTER *f, WsPresent *P)
{
 WpeBoxAsk ask = { "review-hook-message", WS_MSG_HINT, WS_MSG_FREE, "YN", "N", 0, 0, 0, 1 };

 ask.section = P->msg_section;
 return wpe_ai_box_ask(f, P->rows, WS_MSG_TITLE, &ask) == 'Y';
}

/**
 * ws_hook_present - Show what the hooks changed and ask what to do with it.
 * @f: the window; @r: the run, every change judged; @mode: accepted or refused;
 * @chosen: one flag per change, receives the files to apply.
 * Return: COMMIT_WITH or APPLY_ONLY when files were chosen, COMMIT_WITHOUT, or NOTHING.
 *
 * What the user gets: a summary of every file with its counts and then each whole diff, in one box
 * that cuts nothing.  a applies every file the editor can apply, and only after everything was shown;
 * f asks file by file.  An accepted run also offers w to commit without the changes; a refused run
 * offers only apply or nothing.  Esc writes nothing and goes back to the review.  Enter does nothing,
 * so a hasty key never writes a file or makes a commit.
 */
static WsHookAnswer ws_hook_present(FENSTER *f, WsHookRun *r, WsPresentMode mode, int *chosen)
{
 WsPresent P;
 WpeBoxAsk ask = { "review-hook-apply", WS_PRESENT_HINT, WS_PRESENT_FREE, WS_PRESENT_ACCEPT, WS_PRESENT_FREE_KEYS,
                   0, 0, WPE_BOX_ALL, 1 };
 WsHookAnswer answer = WS_ANSWER_NOTHING;
 int key, i, applicable, lines;
 int message_item = mode == WS_PRESENT_ACCEPTED && r->msg_differs;

 if (mode == WS_PRESENT_REFUSED) {
  ask.hint = WS_REFUSED_HINT;
  ask.free_hint = WS_REFUSED_FREE;
  ask.accept = WS_REFUSED_ACCEPT;
  ask.free_keys = WS_REFUSED_FREE_KEYS;
 }
 if (ws_present_make(f, r, mode, &P) != 0) {
  wpe_ai_message(WS_PRESENT_NO_MEMORY_LINE, f);
  wpe_ai_trace("changeset hook view has no memory");
  return WS_ANSWER_NOTHING;
 }
 ws_present_say(f, r, &P);
 applicable = ws_present_count_applicable(r, &P);
 if (message_item) applicable++;
 if (mode == WS_PRESENT_ACCEPTED && applicable == 0) {
  ask.hint = WS_PRESENT_NONE_HINT;
  ask.free_hint = WS_PRESENT_NONE_FREE;
  ask.accept = WS_PRESENT_NONE_KEYS;
  ask.free_keys = WS_PRESENT_NONE_KEYS;
 }
 lines = wpe_box_unshown(P.rows, WPE_BOX_ALL);
 key = wpe_ai_box_ask(f, P.rows, WS_PRESENT_TITLE, &ask);
 wpe_ai_trace("changeset hook view lines=%d shown=%d", lines, lines - wpe_box_unshown(P.rows, WPE_BOX_ALL));
 if (mode == WS_PRESENT_ACCEPTED && key == 'W') answer = WS_ANSWER_COMMIT_WITHOUT;
 if (key == 'A') {
  for (i = 0; i < r->nch; i++) chosen[i] = ws_present_applicable(r, &P, i);
  r->msg_chosen = message_item;
  if (mode == WS_PRESENT_REFUSED) answer = WS_ANSWER_APPLY_ONLY;
  else                            answer = WS_ANSWER_COMMIT_WITH;
 }
 if (key == 'F') {
  if (message_item) r->msg_chosen = ws_hook_ask_message(f, &P);
  ws_hook_ask_each(f, r, &P, chosen);
  if (mode == WS_PRESENT_REFUSED) answer = WS_ANSWER_APPLY_ONLY;
  else                            answer = WS_ANSWER_COMMIT_WITH;
 }
 wpe_ai_trace("changeset hook answer=%c applied=%d of=%d", key >= ' ' && key < 127 ? key : '-',
              ws_hook_chosen_count(r, chosen), r->nch);
 ws_present_free(&P);
 return answer;
}

/* ---- the apply plan: the hooks' changes the user accepted, written all or none -------------------
   Every path is judged before any byte is written (ws_hook_judge, again at the plan's making, since
   the question waited).  The old bytes of each file are held in memory and are on disk, in a journal
   of the editor's own with a side folder, before the first write, so a failure at any later step puts
   every file back (ws_apply_plan_put_back) and an editor that is killed in the middle is finished by
   the next one (wpe_ai_apply_replay).  The one place a hook's change is written to the project. */
#define WS_APPLY_PREFIX       "apply-"
#define WS_APPLY_HEAD          WPE_JOURNAL_MAGIC " " WS_APPLY_KIND " 1"
#define WS_APPLY_FOLDERS_MAX   64                 /* the most new folders one apply makes */
#define WS_APPLY_STATE_WRITING "writing"
#define WS_APPLY_STATE_DONE    "done"
#define WS_APPLY_LINE_MAX      (3 * WPE_PATH_SIZE + 200)
#define WS_APPLY_HOLD_ENV      "XWPE_TEST_APPLY_HOLD"        /* the test seam: wait after a write or a publication */
/* The test seam apply-write-fail:N (we_testseam.h) fails the write of the one-based item N. */
#define WS_APPLY_HOLD_FIRST    "1"
#define WS_APPLY_HOLD_PUBLISHED "published"
#define WS_APPLY_HOLD_DONE     "done"
#define WS_APPLY_WORDS_MAX     8

/** One file of the plan: where it is, what it held, and what it is to hold. */
typedef struct {
 const WsHookChange *ch;                  /* the change: the new bytes, the mode, the path below the workspace */
 char                full[WPE_PATH_SIZE];
 int                 existed;             /* a file was there (the change is a modification) */
 char               *old;                 /* its bytes now, held until the apply is over; NULL for a new file */
 size_t              old_len;
 char                old_sha[WPE_RUNHASH_HEX], new_sha[WPE_RUNHASH_HEX];
 char                real[WPE_PATH_RESOLVED_MAX];   /* where the name really is, as the plan's look found it */
 WpeWriteExpect      expect;              /* what the plan saw at the name: the write is held to it */
 WpeFileIdentity     wrote;               /* the file the write made or filled, so the put-back knows it again */
 int                 written;             /* the file holds the new bytes */
} WsApplyItem;

/** The plan: its files, the folders it makes, and the journal that lets another editor finish it. */
typedef struct {
 WsApplyItem *item;
 int          n;
 char       (*folders)[WPE_PATH_SIZE];    /* the folders the apply is about to make: the journal names them first */
 int          n_folders;
 char       (*made)[WPE_PATH_SIZE];       /* the folders it made, in the order made */
 int          n_made;
 char         journal[WPE_PATH_SIZE];     /* the record's path, "" while there is none */
 char         old_head[WS_OBJECT_ID_ROOM];/* the head the review saw ("" when there was none) */
 char         ref[WPE_PATH_SIZE];         /* the ref the commit moves */
 int          rootfd;                     /* the workspace's folder, open, for the folders and the files */
} WsApplyPlan;

/** What git says of the commit an apply was part of: the ref moved off the head the review saw, or did not. */
typedef enum {
 WS_PUBLISHED_UNKNOWN,   /* git was not started, or did not answer */
 WS_PUBLISHED_MOVED,     /* the commit was made */
 WS_PUBLISHED_NOT        /* the ref still names the old head */
} WsPublished;

static WsPublished ws_apply_published(const char *root, const char *ref, const char *old_head);
static void ws_apply_plan_done(WsApplyPlan *p);

/** ws_apply_plan_init - Make an empty plan, so ws_apply_plan_free is safe on it. */
static void ws_apply_plan_init(WsApplyPlan *p)
{
 memset(p, 0, sizeof *p);
 p->rootfd = -1;
}

/** ws_apply_plan_active - Has the plan got a journal on the disk (it is written and not yet done)? */
static int ws_apply_plan_active(const WsApplyPlan *p)
{
 return p->journal[0] != '\0';
}

/**
 * ws_apply_plan_free - Let go of what the plan holds in memory.
 * @p: the plan.  The journal on the disk is ws_apply_plan_done's.
 */
static void ws_apply_plan_free(WsApplyPlan *p)
{
 int i;

 for (i = 0; i < p->n; i++) free(p->item[i].old);
 free(p->item);
 free(p->folders);
 free(p->made);
 if (p->rootfd >= 0) close(p->rootfd);
 ws_apply_plan_init(p);
}

/**
 * ws_apply_hold - Wait forever at a named point, when a test asked for it.
 * @point: WS_APPLY_HOLD_FIRST, WS_APPLY_HOLD_DONE or WS_APPLY_HOLD_PUBLISHED.
 *
 * The test seam that lets a row kill the editor in the middle of an apply, after the last write of an
 * apply-only run, or just after its commit was published: the trace says where the editor waits, and a
 * signal that kills it is the only way out.
 * A normal editor has none of the environment word and goes on.
 */
static void ws_apply_hold(const char *point)
{
 const char *want = ws_test_value(WS_APPLY_HOLD_ENV);

 if (!want || strcmp(want, point) != 0) return;
 wpe_ai_trace("apply hold %s", point);
 for (;;) pause();
}

/**
 * ws_apply_say_refused - Say, in Messages and the pane, why nothing of the hooks' changes was applied.
 * @f: any window of the editor; @rel/@why: the file and the words.
 */
static void ws_apply_say_refused(FENSTER *f, const char *rel, const char *why)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 WPE_FMT_SHOWN(line, "[AI] nothing was applied: %s cannot be applied: %s.", rel, why);
 ws_say_notice(f, line);
}

/** ws_bytes_equal - Are two byte strings the same bytes (both there)? */
static int ws_bytes_equal(const char *a, size_t alen, const char *b, size_t blen)
{
 return a && b && alen == blen && memcmp(a, b, alen) == 0;
}

/* Is a file tracked and as HEAD holds it?  The editor's own git, asked for that one file, without trusting
   a bit of the user's index: 1 ls-files -v must tag it `H` (an untracked or ignored file has no tag, and a
   file the user hid with assume-unchanged or skip-worktree is `h` or `S`: hidden is never clean); 2 the
   index entry must equal HEAD's; 3 the bytes the file holds, hashed as `add` would store them, must be the
   blob HEAD names; 4 its status must print nothing.  Any step that fails or prints is "not clean".  The
   path is one shell word, P. */
#define WS_CLEAN_FMT \
 "cd %s || exit 3; P=%s; T=$(" WS_GIT_WORD " --literal-pathspecs ls-files -v -- \"$P\") || exit 3; " \
 "case \"$T\" in \"H \"*) ;; *) exit 1;; esac; " \
 WS_GIT_WORD " --literal-pathspecs diff-index --cached --quiet HEAD -- \"$P\"; R=$?; " \
 "[ $R -eq 0 ] || { [ $R -eq 1 ] && exit 1; exit 3; }; " \
 "A=$(" WS_GIT_WORD " hash-object -- \"$P\") || exit 3; B=$(" WS_GIT_WORD " rev-parse \"HEAD:./$P\") || exit 3; " \
 "[ \"$A\" = \"$B\" ] || exit 1; " \
 "S=$(" WS_GIT_WORD " --literal-pathspecs status --porcelain=v1 --untracked-files=no -- \"$P\") || exit 3; " \
 "[ -z \"$S\" ]"

/**
 * ws_file_is_as_head_has_it - Is a file tracked and does it hold what HEAD holds, by the editor's own git?
 * @rel: the file, below the workspace.
 * Return: YES when it does, NO when it differs, else the reply of a git that did not answer.
 *
 * What the user gets: an edit of theirs that was never committed is never overwritten by a change of a
 * hook, and the answer comes from the editor's own git, never from anything the hooks wrote.
 */
static WsGitReply ws_file_is_as_head_has_it(const char *rel)
{
 char q[WS_QUOTED_PATH_SIZE], qr[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)];

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_quote_whole(qr, sizeof qr, rel) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_CLEAN_FMT, q, qr) != WPE_FMT_OK)
  return WS_GIT_UNANSWERED;
 return ws_git_ask(WS_GITQ_CLEAN, cmd, WS_GIT_KIND_PLAIN);
}

/**
 * ws_apply_unlisted_unclean - Is a file the review did not list unfit to be overwritten by an apply?
 * @rel: the file, below the workspace; @why: receives the words when it is unfit.
 * Return: 1 with the words in @why when the file is not as HEAD has it, or git could not say; 0 when it is.
 *
 * What the user gets: "it has changes you have not committed" is said only when git answered that the
 * file differs; a sandbox that would not start, or a git that did not answer, is said as that, and
 * the file is not overwritten either way.
 */
static int ws_apply_unlisted_unclean(const char *rel, const char **why)
{
 WsGitReply reply = ws_file_is_as_head_has_it(rel);

 if (reply == WS_GIT_YES) return 0;
 *why = ws_git_reply_is_none(reply) ? ws_git_reply_words(reply) : "it has changes you have not committed";
 return 1;
}

/**
 * ws_apply_old_read - Read a file the plan is about to overwrite, whole, and say what it is.
 * @it: the item, whose path is set; @why: receives the words when it cannot be applied.
 * Return: 0 with the item's old bytes and digest (a new file has none, and must not be there), or -1 with
 * the words in @why.  A file that is no longer what the editor showed as its old side is refused, listed or
 * not, and so is a tracked file the review did not list that holds more than HEAD holds.
 */
static int ws_apply_old_read(WsApplyItem *it, const char **why)
{
 WpeReadOutcome ro;
 struct stat st;

 it->existed = it->ch->status == 'M';
 if (!it->existed) {
  if (lstat(it->full, &st) == 0) { *why = "a file of that name is already there"; return -1; }
  it->old_sha[0] = '\0';
  return 0;
 }
 it->old = ws_read_before_image(it->full, &it->old_len, &ro);
 if (!it->old) { *why = "the file it changes could not be read whole"; return -1; }
 if (!ws_bytes_equal(it->old, it->old_len, it->ch->old_text, it->ch->old_len)) {
  *why = "it changed after the hooks started";
  return -1;
 }
 if (it->ch->unlisted && ws_apply_unlisted_unclean(it->ch->rel, why)) return -1;
 wpe_runhash_sha256_hex(it->old, it->old_len, it->old_sha);
 return 0;
}

/**
 * ws_apply_item_dir - The folder a change's path goes into, below the workspace.
 * @rel: the path; @dir/@n: receive it ("" for the workspace itself).
 */
static void ws_apply_item_dir(const char *rel, char *dir, size_t n)
{
 const char *slash = strrchr(rel, '/');
 size_t len = slash ? (size_t)(slash - rel) : 0;

 if (len >= n) len = n - 1;
 memcpy(dir, rel, len);
 dir[len] = '\0';
}

/**
 * ws_apply_folder_listed - Is this folder already in the plan's list of folders to make?
 * @p: the plan; @dir: the folder, below the workspace.
 */
static int ws_apply_folder_listed(const WsApplyPlan *p, const char *dir)
{
 int i;

 for (i = 0; i < p->n_folders; i++)
  if (strcmp(p->folders[i], dir) == 0) return 1;
 return 0;
}

/**
 * ws_apply_folder_missing - Is there nothing at this place below the workspace's open folder?
 * @p: the plan; @dir: the folder, below the workspace.
 */
static int ws_apply_folder_missing(const WsApplyPlan *p, const char *dir)
{
 struct stat st;

 return fstatat(p->rootfd, dir, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
}

/**
 * ws_apply_folders_name - Add to the plan the folders of one path that are not there yet.
 * @p: the plan; @dir: the folder a new file goes into, below the workspace ("gen/new").
 * Return: 0, or -1 when a name is too long, there are too many folders, or there is no memory.
 */
static int ws_apply_folders_name(WsApplyPlan *p, const char *dir)
{
 char so_far[WPE_PATH_SIZE];
 const char *part = dir, *end;
 size_t have;

 so_far[0] = '\0';
 while (*part) {
  end = strchr(part, '/');
  if (!end) end = part + strlen(part);
  have = strlen(so_far);
  if (end == part || have + (have ? 1 : 0) + (size_t)(end - part) + 1 > sizeof so_far) return -1;
  if (have) so_far[have++] = '/';
  memcpy(so_far + have, part, (size_t)(end - part));
  so_far[have + (size_t)(end - part)] = '\0';
  if (ws_apply_folder_missing(p, so_far) && !ws_apply_folder_listed(p, so_far)) {
   if (p->n_folders >= WS_APPLY_FOLDERS_MAX || wpe_path_copy(p->folders[p->n_folders], WPE_PATH_SIZE, so_far) != 0) return -1;
   p->n_folders++;
  }
  part = *end ? end + 1 : end;
 }
 return 0;
}

/**
 * ws_apply_folders_plan - Say which folders the plan's new files need and are not there yet.
 * @p: the plan, its items read.
 * Return: 0, or -1 (nothing was made: this only looks).
 *
 * What the user gets: the journal can name every folder before the first one is made, so an editor that
 * dies in between leaves no folder in the project that no start would take away.
 */
static int ws_apply_folders_plan(WsApplyPlan *p)
{
 char dir[WPE_PATH_SIZE];
 int i;

 p->folders = calloc(WS_APPLY_FOLDERS_MAX, sizeof *p->folders);
 if (!p->folders) return -1;
 for (i = 0; i < p->n; i++) {
  ws_apply_item_dir(p->item[i].ch->rel, dir, sizeof dir);
  if (p->item[i].existed || dir[0] == '\0') continue;
  if (ws_apply_folders_name(p, dir) != 0) return -1;
 }
 return 0;
}

/**
 * ws_apply_folders_make - Make the folders the plan's new files go into, and remember which were new.
 * @p: the plan, its journal written.
 * Return: 0, or -1 with the folders made so far in the plan (the put-back removes them).
 *
 * Made beneath the workspace's open folder by the write owner, never through a link.
 */
static int ws_apply_folders_make(WsApplyPlan *p)
{
 char dir[WPE_PATH_SIZE];
 int i;

 for (i = 0; i < p->n; i++) {
  ws_apply_item_dir(p->item[i].ch->rel, dir, sizeof dir);
  if (p->item[i].existed || dir[0] == '\0') continue;
  if (!p->made) p->made = calloc(WS_APPLY_FOLDERS_MAX, sizeof *p->made);
  if (!p->made || wpe_write_folders_make(p->rootfd, dir, p->made, &p->n_made, WS_APPLY_FOLDERS_MAX) != 0) return -1;
 }
 return 0;
}

/**
 * ws_apply_text_add - Append one line of the journal.
 * @buf/@len/@cap: the text so far (grown); @line: the line, without its newline.
 * Return: 0, or -1 out of memory.
 */
static int ws_apply_text_add(char **buf, size_t *len, size_t *cap, const char *line)
{
 size_t ll = strlen(line) + 1;

 if (*len + ll + 1 > *cap) {
  size_t grown = (*cap ? *cap * 2 : 1024) + ll;
  char *bigger = realloc(*buf, grown);

  if (!bigger) return -1;
  *buf = bigger;
  *cap = grown;
 }
 memcpy(*buf + *len, line, ll - 1);
 (*buf)[*len + ll - 1] = '\n';
 *len += ll;
 return 0;
}

/**
 * ws_apply_word - Write a string as one word of a journal line.
 * @out/@n: the word; @s: the string.  Return: 0, or -1 when it does not fit.
 */
static int ws_apply_word(char *out, size_t n, const char *s)
{
 return wpe_journal_word_put(out, n, s, strlen(s)) == 0 ? -1 : 0;
}

/**
 * ws_apply_tagged_add - Append the journal line "<tag> <word>" for a string.
 * @buf/@len/@cap: the text so far; @tag: the line's tag; @value: the string, written as one word.
 * Return: 0, or -1 when it does not fit or there is no memory.
 */
static int ws_apply_tagged_add(char **buf, size_t *len, size_t *cap, const char *tag, const char *value)
{
 char word[3 * WPE_PATH_SIZE], line[WS_APPLY_LINE_MAX];

 if (ws_apply_word(word, sizeof word, value) != 0 || WPE_FMT_WHOLE(line, "%s %s", tag, word) != WPE_FMT_OK) return -1;
 return ws_apply_text_add(buf, len, cap, line);
}

/**
 * ws_apply_file_line - Make the journal line of one file of the plan.
 * @p: the plan; @k: the item's number; @line/@n: receive it.  Return: 0, or -1 when it does not fit.
 */
static int ws_apply_file_line(const WsApplyPlan *p, int k, char *line, size_t n)
{
 const WsApplyItem *it = &p->item[k];
 char rel[3 * WPE_PATH_SIZE], oldsha[WPE_RUNHASH_HEX + 4];

 if (ws_apply_word(rel, sizeof rel, it->ch->rel) != 0 || ws_apply_word(oldsha, sizeof oldsha, it->old_sha) != 0) return -1;
 return wpe_fmt_whole(line, n, "file %d %d %s %s %lu %s", k, it->existed, oldsha, it->new_sha, (unsigned long)it->old_len, rel) == WPE_FMT_OK ? 0 : -1;
}

/**
 * ws_apply_journal_text - Build the record of a plan: who writes it, where, which files, which folders.
 * @p: the plan; @state: the state line's word; @text/@len: receive the bytes, malloc'd.
 * Return: 0, or -1.
 */
static int ws_apply_journal_text(const WsApplyPlan *p, const char *state, char **text, size_t *len)
{
 char line[WS_APPLY_LINE_MAX], owner[WPE_JOURNAL_OWNER_MAX];
 size_t cap = 0, lines = 0;
 int i;

 *text = NULL;
 *len = 0;
 wpe_journal_owner_put(owner, sizeof owner);
 if (ws_apply_text_add(text, len, &cap, WS_APPLY_HEAD) != 0 || ws_apply_text_add(text, len, &cap, owner) != 0) goto fail;
 lines = 2;
 if (ws_apply_tagged_add(text, len, &cap, "state", state) != 0 || ws_apply_tagged_add(text, len, &cap, "root", ck_rdir) != 0 ||
     ws_apply_tagged_add(text, len, &cap, "head", p->old_head) != 0 || ws_apply_tagged_add(text, len, &cap, "ref", p->ref) != 0) goto fail;
 lines += 4;
 for (i = 0; i < p->n; i++, lines++)
  if (ws_apply_file_line(p, i, line, sizeof line) != 0 || ws_apply_text_add(text, len, &cap, line) != 0) goto fail;
 for (i = 0; i < p->n_folders; i++, lines++)
  if (ws_apply_tagged_add(text, len, &cap, "folder", p->folders[i]) != 0) goto fail;
 if (WPE_FMT_WHOLE(line, "END %lu", (unsigned long)lines) != WPE_FMT_OK || ws_apply_text_add(text, len, &cap, line) != 0) goto fail;
 return 0;
fail:
 free(*text);
 *text = NULL;
 *len = 0;
 return -1;
}

/**
 * ws_apply_journal_write - Put the plan's record, and the old bytes beside it, on the disk, whole.
 * @p: the plan, its old bytes read and its folders made.
 * Return: 0, or -1 (nothing is left on the disk then).
 *
 * What the user gets: before the first byte of a hook's change is written, an editor that dies has left
 * the means to put every file back.  The old bytes are files of the record's side folder, private to the user;
 * the record is written last, so a record that exists always has its bytes.
 */
static int ws_apply_journal_write(WsApplyPlan *p)
{
 char dir[WPE_PATH_SIZE], *text = NULL;
 size_t len = 0;
 int i, rc = -1;

 if (wpe_contain_journal_path(WS_APPLY_PREFIX, p->journal, sizeof p->journal) != 0) { p->journal[0] = '\0'; return -1; }
 if (wpe_journal_side_make(p->journal, dir, sizeof dir) != 0) goto fail;
 for (i = 0; i < p->n; i++)
  if (p->item[i].old_len > 0 && wpe_journal_side_put(p->journal, (unsigned long)i, p->item[i].old, p->item[i].old_len) != 0) goto fail;
 if (ws_apply_journal_text(p, WS_APPLY_STATE_WRITING, &text, &len) != 0) goto fail;
 rc = wpe_journal_write_whole(p->journal, text, len);
fail:
 free(text);
 if (rc != 0) {
  wpe_journal_remove(p->journal);
  p->journal[0] = '\0';
 }
 return rc;
}

/**
 * ws_apply_plan_state - Replace the plan's journal with the same record in another state.
 * @p: the plan, its journal on disk; @state: the state line's word.
 *
 * What the user gets: after the last file write of an apply-only run, a killed editor's next start sees
 * `done` and keeps the reviewed fixes instead of putting them back.
 */
static void ws_apply_plan_state(WsApplyPlan *p, const char *state)
{
 char *text = NULL;
 size_t len = 0;

 if (!ws_apply_plan_active(p)) return;
 if (ws_apply_journal_text(p, state, &text, &len) != 0) return;
 (void)wpe_journal_write_whole(p->journal, text, len);
 free(text);
}

/**
 * ws_apply_plan_items - Make an item of the plan for each change of the run, with its path and its digests.
 * @p: the plan; @r: the run, every change applicable.
 * Return: 0, or -1 (said).
 */
static int ws_apply_plan_items(FENSTER *f, WsApplyPlan *p, const WsHookRun *r, const int *chosen)
{
 const char *why = NULL;
 int i, k = 0;

 p->item = calloc((size_t)ws_hook_chosen_count(r, chosen), sizeof *p->item);
 if (!p->item) return -1;
 p->n = ws_hook_chosen_count(r, chosen);
 for (i = 0; i < r->nch; i++) {
  WsApplyItem *it = &p->item[k];

  if (!chosen[i]) continue;
  k++;
  it->ch = &r->ch[i];
  if (wpe_path_join(it->full, sizeof it->full, ck_dir, it->ch->rel) != 0) { ws_apply_say_refused(f, it->ch->rel, WS_WHY_TOO_LONG); return -1; }
  if (ws_apply_old_read(it, &why) != 0) { ws_apply_say_refused(f, it->ch->rel, why); return -1; }
  if (wpe_path_look_name(it->full, it->real, sizeof it->real, &it->expect) != 0) { ws_apply_say_refused(f, it->ch->rel, WS_WHY_LINK); return -1; }
  wpe_runhash_sha256_hex(it->ch->new_text, it->ch->new_len, it->new_sha);
 }
 return 0;
}

/**
 * ws_apply_plan_make - Judge every change, hold the old bytes, make the folders, and write the journal.
 * @f: any window of the editor; @p: receives the plan; @r: the run; @c/@n: the changeset on screen;
 * @where: the head the review saw.
 * Return: 0 with the plan ready to write (its journal on the disk), or -1 with nothing changed and the
 * reason said.
 *
 * What the user gets: either every change they accepted can be applied, or none is: one change that
 * cannot be (a path git would take for its own, a file open with unsaved changes, two names that fold
 * to one) stops the whole apply before any file is touched.
 */
static int ws_apply_plan_make(FENSTER *f, WsApplyPlan *p, WsHookRun *r, const int *chosen, ws_change *c, int n,
                              const WsCommitWhere *where)
{
 int i;

 ws_apply_plan_init(p);
 ws_hook_judge(f, c, n, r);
 for (i = 0; i < r->nch; i++)
  if (chosen[i] && r->ch[i].why_not) { ws_apply_say_refused(f, r->ch[i].rel, r->ch[i].why_not); return -1; }
 if (ws_hook_chosen_count(r, chosen) == 0 || !ws_root_unchanged()) return -1;
 p->rootfd = open(ck_rdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (p->rootfd < 0 || wpe_path_copy(p->old_head, sizeof p->old_head, where->head) != 0 ||
     wpe_path_copy(p->ref, sizeof p->ref, where->sym[0] ? where->sym : "HEAD") != 0) { ws_apply_plan_free(p); return -1; }
 if (ws_apply_plan_items(f, p, r, chosen) != 0) { ws_apply_plan_free(p); return -1; }
 if (ws_apply_folders_plan(p) != 0 || ws_apply_journal_write(p) != 0) {
  ws_say_notice(f, "[AI] nothing was applied: the hooks' changes could not be prepared.");
  ws_apply_plan_free(p);
  return -1;
 }
 if (ws_apply_folders_make(p) != 0) {
  (void)wpe_write_folders_remove(p->rootfd, p->made, p->n_made);
  ws_say_notice(f, "[AI] nothing was applied: the hooks' changes could not be prepared.");
  ws_apply_plan_done(p);
  return -1;
 }
 return 0;
}

/**
 * ws_apply_expect_at - Look at a name of an open folder now, as the write owner wants a look.
 * @dirfd: the folder, open; @leaf: the name in it; @x: receives what is there (a name with nothing under it
 * is a look too: judged 1, exists 0).
 */
static void ws_apply_expect_at(int dirfd, const char *leaf, WpeWriteExpect *x)
{
 memset(x, 0, sizeof *x);
 x->judged = 1;
 if (wpe_seen_look_at(dirfd, leaf, 0, &x->seen) != 0) return;
 x->exists = 1;
 x->nlink = wpe_seen_nlink(&x->seen);
 x->regular = wpe_seen_kind(&x->seen) == S_IFREG ? 1 : 0;
}

/** ws_apply_item_leaf - The name of an item's file in its folder. */
static const char *ws_apply_item_leaf(const WsApplyItem *it)
{
 const char *slash = strrchr(it->ch->rel, '/');

 return slash ? slash + 1 : it->ch->rel;
}

/**
 * ws_apply_item_folder - Open the folder an item's file is in, beneath the workspace's open folder.
 * @f: any window of the editor; @p: the plan; @it: the item.
 * Return: the descriptor, or -1 (said): a part of the way is a link or no folder now.
 *
 * What the user gets: every write and every removal of the plan goes through a folder this opened and
 * judged, so a folder the user swaps for a link meanwhile is never followed.
 */
static int ws_apply_item_folder(FENSTER *f, const WsApplyPlan *p, const WsApplyItem *it)
{
 char dir[WPE_PATH_SIZE];
 int fd;

 ws_apply_item_dir(it->ch->rel, dir, sizeof dir);
 fd = wpe_write_folder_open(p->rootfd, dir);
 if (fd < 0) (void)ws_revert_failed(f, "restore", it->full, WS_FOLDER_LINK);
 return fd;
}

/**
 * ws_apply_write_into - Put a text into an item's file, in the folder the plan opened, held to a look.
 * @f: any window of the editor; @it: the item; @dirfd: its folder, open; @text/@len: the bytes;
 * @expect: what was seen at the name; @wrote: receives the file the write made or filled, or NULL.
 * Return: 0 when the file holds the text, -1 (said) when the name is not what @expect saw or the write failed.
 *
 * The one place the apply writes a file.  An open window of the file keeps its identity (its next save
 * does not ask about a file the editor itself wrote), and a bit the system would not give back is named.
 */
static int ws_apply_write_into(FENSTER *f, const WsApplyItem *it, int dirfd, const char *text, size_t len,
                               const WpeWriteExpect *expect, WpeFileIdentity *wrote)
{
 char say[WS_REVERT_SENTENCE_MAX];
 WpeWriteOutcome o;
 FENSTER *w = ws_window_of_file(f, it->real, expect);

 if (wpe_write_restore_text_at(dirfd, ws_apply_item_leaf(it), text, len, ws_mode_recorded(it->real),
                               w ? &w->file_id : NULL, expect, &o) != 0) {
  wpe_write_sentence(say, sizeof say, &o, WPE_WRITE_THEN_PUT_BACK);
  return ws_revert_failed(f, "restore", it->full, say);
 }
 wpe_gitwatch_own_write(it->full, &o.written);
 if (w) wpe_write_window_wrote_file(w, &o.written, o.byte_sum);
 if (wrote) *wrote = o.written;
 if (wpe_write_sentence(say, sizeof say, &o, WPE_WRITE_THEN_NOTHING_MORE) > 0) wpe_ai_pane_error(f, say);
 return 0;
}

/**
 * ws_apply_item_write - Write one file of the plan and show it in its window.
 * @f: any window of the editor; @p: the plan; @it: the item.  Return: 0, or -1 (said).
 *
 * A file that is not there is made only if the name is still free as the plan saw it, so a file the user
 * made at that name since is refused and left alone.
 */
static int ws_apply_item_write(FENSTER *f, const WsApplyPlan *p, WsApplyItem *it)
{
 int fd = ws_apply_item_folder(f, p, it), rc;

 if (fd < 0) return -1;
 rc = ws_apply_write_into(f, it, fd, it->ch->new_text, it->ch->new_len, &it->expect, &it->wrote);
 close(fd);
 if (rc != 0) return -1;
 it->written = 1;
 ws_rest_refresh(it->full);              /* he took the hook's fix: the editor wrote it for him */
 ws_reload_window(f, it->full);
 return 0;
}

/**
 * ws_apply_plan_write - Write every file of the plan.
 * @f: any window of the editor; @p: the plan, made.
 * Return: 0 when every file holds what the hooks made of it, -1 at the first that could not be written
 * (the caller puts the written ones back).
 */
/**
 * ws_apply_write_test_fails - Answer whether a test asked this item's write to fail.
 * @item: zero-based position in the plan.
 *
 * The recovery tests can stop the apply at a later file without changing the project's permissions
 * or racing the editor, so the all-or-none put-back is exercised deterministically.
 */
static int ws_apply_write_test_fails(int item)
{
 return wpe_test_fault_count(WPE_TEST_FAULT_APPLY_WRITE_FAIL) == item + 1;
}

static int ws_apply_plan_write(FENSTER *f, WsApplyPlan *p)
{
 int i;

 ws_look_stale();                              /* he said yes to these writes: they are not "changed since" */
 for (i = 0; i < p->n; i++) {
  if (ws_apply_write_test_fails(i)) {
   wpe_ai_message("[AI] the apply write failed; the files were put back", f);
   return -1;
  }
  if (ws_apply_item_write(f, p, &p->item[i]) != 0) return -1;
  if (i == 0) ws_apply_hold(WS_APPLY_HOLD_FIRST);
 }
 return 0;
}

/**
 * ws_apply_old_bytes_back - Give a file the apply changed its old bytes again, in the folder the plan opened.
 * @f: any window of the editor; @it: the item; @dirfd: its folder, open.  Return: 0, or -1 (said).
 */
static int ws_apply_old_bytes_back(FENSTER *f, const WsApplyItem *it, int dirfd)
{
 WpeWriteExpect now;

 ws_apply_expect_at(dirfd, ws_apply_item_leaf(it), &now);
 return ws_apply_write_into(f, it, dirfd, it->old ? it->old : "", it->old_len, &now, NULL);
}

/**
 * ws_apply_made_file_remove - Take away a file the apply made, while it is still the file the apply wrote.
 * @f: any window of the editor; @it: the item; @dirfd: its folder, open.  Return: 0, or -1 (said).
 *
 * What the user gets: a file the user put at that name since (or changed since) is never removed with the
 * hooks' one; it is named and left as it is.
 */
static int ws_apply_made_file_remove(FENSTER *f, const WsApplyItem *it, int dirfd)
{
 const char *leaf = ws_apply_item_leaf(it);
 char line[WPE_AI_REFUSAL_LINE_MAX];
 WpeSeen now;

 if (wpe_seen_look_at(dirfd, leaf, 0, &now) != 0)
  return errno == ENOENT ? 0 : ws_revert_failed(f, "remove", it->full, strerror(errno));
 if (wpe_seen_judge(&it->wrote, &now) != WPE_SEEN_SAME) {
  if (WPE_FMT_SHOWN(line, "[AI] %s is not the file the apply made, so it was left as it is.", it->ch->rel) == WPE_FMT_OK) ws_say_notice(f, line);
  return 0;
 }
 if (wpe_write_unlink_at(dirfd, leaf) != 0) return ws_revert_failed(f, "remove", it->full, strerror(errno));
 return 0;
}

/**
 * ws_apply_item_put_back - Give one written file its old bytes back, or take away a file the apply made.
 * @f: any window of the editor; @p: the plan; @it: the item.  Return: 0, or -1 (said, in the error colour).
 */
static int ws_apply_item_put_back(FENSTER *f, const WsApplyPlan *p, WsApplyItem *it)
{
 int fd, rc;

 if (!it->written) return 0;
 fd = ws_apply_item_folder(f, p, it);
 if (fd < 0) return -1;
 if (it->existed) rc = ws_apply_old_bytes_back(f, it, fd);
 else             rc = ws_apply_made_file_remove(f, it, fd);
 close(fd);
 if (rc == 0) {
  it->written = 0;
  ws_rest_refresh(it->full);
  ws_reload_window(f, it->full);
 }
 return rc;
}

/**
 * ws_apply_plan_put_back - Undo what the plan wrote: every file gets its old bytes, every file and folder it made goes.
 * @f: any window of the editor; @p: the plan.
 * Return: how many files could not be put back (0 when the project is as it was).
 *
 * What the user gets: after a commit that was not made, the project is as it was before the apply, and a file
 * that could not be put back is named.  Done in reverse order; a folder that no longer is empty stays.
 */
static int ws_apply_plan_put_back(FENSTER *f, WsApplyPlan *p)
{
 int i, failed = 0;

 for (i = p->n - 1; i >= 0; i--)
  if (ws_apply_item_put_back(f, p, &p->item[i]) != 0) failed++;
 if (p->rootfd >= 0 && p->made) (void)wpe_write_folders_remove(p->rootfd, p->made, p->n_made);
 if (failed == 0) {
  ws_say_notice(f, "[AI] the hooks' changes you applied were put back: your files are as they were.");
 } else {
  ws_say_notice(f, "[AI] some of the hooks' changes could not be put back: the files named above keep them.");
  ws_say_notice(f, "[AI] the next start of the editor in this folder tries again.");
 }
 return failed;
}

/**
 * ws_apply_plan_done - The apply is over: take away its journal and let go of the plan.
 * @p: the plan.  Called after an apply-only run is done, after a commit is published, and after a put-back.
 */
static void ws_apply_plan_done(WsApplyPlan *p)
{
 if (ws_apply_plan_active(p)) wpe_journal_remove(p->journal);
 ws_apply_plan_free(p);
}

/**
 * ws_apply_plan_end - End the plan the way the commit ended: keep the files when it was made, put them back when not.
 * @f: any window of the editor; @p: the plan (made or not); @committed: the commit line said it was published.
 *
 * What the user gets: files are never undone under a commit that exists, even when the answer of the line
 * was lost (git is asked, as the next start would ask); and when a file could not be put back, its record
 * and the old bytes stay on the disk for the next start to finish.
 */
static void ws_apply_plan_end(FENSTER *f, WsApplyPlan *p, int committed)
{
 WsPublished published;

 if (p->n > 0 && !committed) {
  published = ws_apply_published(ck_rdir, p->ref, p->old_head);
  if (published == WS_PUBLISHED_UNKNOWN) {
   ws_say_notice(f, "[AI] git gave no answer, so the hooks' changes were left in your files. The next start of the editor in this folder looks again.");
   ws_apply_plan_free(p);
   return;
  }
  if (published == WS_PUBLISHED_MOVED) {
   ws_say_notice(f, "[AI] the commit was made, so the hooks' changes were left in your files.");
  } else if (ws_apply_plan_put_back(f, p) != 0) {
   ws_apply_plan_free(p);
   return;
  }
 }
 ws_apply_plan_done(p);
}

/* ---- the replay of an apply a dead editor left ------------------------------------------------ */

/** What git said of the ref the commit moves. */
typedef enum {
 WS_REF_UNANSWERED,      /* git was not started, or did not answer */
 WS_REF_MISSING,         /* the ref does not exist */
 WS_REF_NAMES            /* the ref names a commit */
} WsRefAnswer;

/** The workspace this editor was started in, resolved: the only root whose apply it can finish.  "" when not known. */
static char ws_replay_root[WPE_PATH_RESOLVED_MAX];

/** One record of an apply, read from its text. */
typedef struct {
 char *state, *root, *head, *ref;     /* decoded words, in the text */
 char *body;                          /* the first "file" or "folder" line */
} WsApplyRecord;

/**
 * wpe_ai_apply_replay_workspace - Tell the replay of an apply which folder this editor works in.
 * @f: any window of the editor.
 *
 * Called when the assistant's pane opens, before the records are looked at: the editor's git is shown only
 * this folder, so an apply that was made in another one can only be finished by the editor started there.
 */
void wpe_ai_apply_replay_workspace(FENSTER *f)
{
 char *root = ws_root(f);

 ws_replay_root[0] = '\0';
 if (root) {
  if (wpe_path_resolve(root, ws_replay_root, sizeof ws_replay_root) != WPE_PATH_RESOLVED) ws_replay_root[0] = '\0';
  free(root);
 }
}

/**
 * ws_apply_line_next - Take the next line of a text, cut at its newline.
 * @cursor: where the line starts, moved past it.  Return: the line, or NULL at the end.
 */
static char *ws_apply_line_next(char **cursor)
{
 char *line = *cursor, *nl;

 if (!*line) return NULL;
 nl = strchr(line, '\n');
 if (nl) { *nl = '\0'; *cursor = nl + 1; }
 else    { *cursor = line + strlen(line); }
 return line;
}

/**
 * ws_apply_word_of - The decoded value of a line "<tag> <word>".
 * @line: the line, changed in place; @tag: the tag it must have.  Return: the value, or NULL.
 */
static char *ws_apply_word_of(char *line, const char *tag)
{
 char *w[WS_APPLY_WORDS_MAX];

 if (!line || wpe_journal_split(line, w, WS_APPLY_WORDS_MAX) != 2 || strcmp(w[0], tag) != 0) return NULL;
 if (wpe_journal_word_decode(w[1]) == (size_t)-1) return NULL;
 return w[1];
}

/**
 * ws_apply_record_read - Read the first lines of an apply record: the head, who wrote it, state, root, head and ref.
 * @text: the record, changed in place; @rec: receives the words.
 * Return: 0, or -1 when it is not a record of this version.
 */
static int ws_apply_record_read(char *text, WsApplyRecord *rec)
{
 char *cursor = text, *line;

 memset(rec, 0, sizeof *rec);
 line = ws_apply_line_next(&cursor);
 if (!line || strcmp(line, WS_APPLY_HEAD) != 0 || !ws_apply_line_next(&cursor)) return -1;
 rec->state = ws_apply_word_of(ws_apply_line_next(&cursor), "state");
 rec->root = ws_apply_word_of(ws_apply_line_next(&cursor), "root");
 rec->head = ws_apply_word_of(ws_apply_line_next(&cursor), "head");
 rec->ref = ws_apply_word_of(ws_apply_line_next(&cursor), "ref");
 rec->body = cursor;
 return rec->state && rec->root && rec->head && rec->ref && rec->root[0] == '/' ? 0 : -1;
}

/**
 * ws_apply_say - Say one line through the replay's callback (the next command of the assistant shows it).
 * @say/@data: the callback, which may be NULL; @line: the words.
 */
static void ws_apply_say(WpeJournalSay say, void *data, const char *line)
{
 if (say) say(line, data);
}

/* The line of the question what a ref names: exit 0 and the id on a line `id=` when it names a commit, exit 1
   when the ref does not exist, 3 when git failed. */
#define WS_REF_LINE \
 "cd %s || exit 3; I=$(" WS_GIT_WORD " rev-parse -q --verify %s 2>/dev/null); R=$?; [ $R -le 1 ] || exit 3; " \
 "echo id=\"$I\"; exit $R"

/**
 * ws_apply_ref_ask - Ask git, in the folder of a record, what a ref names.
 * @root: the folder; @ref: the ref; @id/@n: receive the commit id.
 * Return: WS_REF_NAMES, WS_REF_MISSING, or WS_REF_UNANSWERED when git could not be started or did not
 * answer (a test arms that with the git-unanswered row of the question "ref").
 *
 * "Answered" means the start ran and the line exited 0 with one id, or exited 1 (the ref does not
 * exist): only then can the replay tell a commit that was published from one that was not.
 */
static WsRefAnswer ws_apply_ref_ask(const char *root, const char *ref, char *id, size_t n)
{
 char qr[WS_QUOTED_PATH_SIZE], qf[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(2)], *out;
 int status = 0, own_root = !ck_dir[0];
 WsGitReply reply;
 WsRefAnswer answer = WS_REF_UNANSWERED;

 id[0] = '\0';
 if (ws_quote_whole(qr, sizeof qr, root) != 0 || ws_quote_whole(qf, sizeof qf, ref) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_REF_LINE, qr, qf) != WPE_FMT_OK)
  return WS_REF_UNANSWERED;
 if (own_root) wpe_contain_root_set(root);
 out = ws_git_run(WS_GITQ_REF, cmd, &status, WS_GIT_KIND_PLAIN, WPE_CONTAIN_SIGN_NONE);
 if (own_root) wpe_contain_root_set(NULL);
 reply = ws_git_reply_of(status);
 if (reply == WS_GIT_NO) answer = WS_REF_MISSING;
 else if (reply == WS_GIT_YES && ws_line_value(out, "id=", id, n) == 0 && id[0]) answer = WS_REF_NAMES;
 free(out);
 return answer;
}

/**
 * ws_apply_published - Was the commit an apply was part of made?
 * @root: the folder; @ref: the ref the commit moves; @old_head: the head the review saw ("" when there was none).
 * Return: WS_PUBLISHED_MOVED when the ref names another commit than @old_head, WS_PUBLISHED_NOT when it still
 * names it, WS_PUBLISHED_UNKNOWN when git gave no answer.
 *
 * The one question both the live put-back and the replay ask before any file is undone, so neither can
 * undo files under a commit that exists.
 */
static WsPublished ws_apply_published(const char *root, const char *ref, const char *old_head)
{
 char id[WS_OBJECT_ID_ROOM];
 WsRefAnswer ans = ws_apply_ref_ask(root, ref, id, sizeof id);
 int moved;

 if (ans == WS_REF_UNANSWERED) return WS_PUBLISHED_UNKNOWN;
 moved = ans == WS_REF_NAMES ? strcmp(id, old_head) != 0 : old_head[0] != '\0';
 return moved ? WS_PUBLISHED_MOVED : WS_PUBLISHED_NOT;
}

/**
 * ws_apply_target - Resolve a journaled path below a root, and refuse one that leads anywhere else.
 * @root: the journaled folder; @rel: the path below it; @full/@real/@x: receive the path, where it really is, and the look.
 * Return: 0 when it is a name git would not take for its own and no link sits on the way, else -1.
 */
static int ws_apply_target(const char *root, const char *rel, char *full, size_t fn, char *real, size_t rn, WpeWriteExpect *x)
{
 char want[WPE_PATH_RESOLVED_MAX];

 if (!wpe_path_git_safe(rel, NULL) || wpe_path_join(full, fn, root, rel) != 0) return -1;
 if (wpe_path_look_name(full, real, rn, x) != 0) return -1;
 if (WPE_FMT_WHOLE(want, "%s%s%s", root, strcmp(root, "/") ? "/" : "", rel) != WPE_FMT_OK) return -1;
 return strcmp(real, want) == 0 ? 0 : -1;
}

/** What the replay did with one file. */
typedef enum { WS_REPLAY_PUT_BACK, WS_REPLAY_UNTOUCHED, WS_REPLAY_LEFT } WsReplayFile;

/**
 * ws_replay_old_bytes - The old bytes of a journaled file, checked against the digest the record holds.
 * @record: the record's path; @k/@oldlen/@oldsha: the item's number, size and digest; @bytes/@len: receive them.
 * Return: 0, or -1 when they are missing or are not the bytes the record names.
 */
static int ws_replay_old_bytes(const char *record, unsigned long k, unsigned long oldlen, const char *oldsha, char **bytes, size_t *len)
{
 char hex[WPE_RUNHASH_HEX];

 *bytes = NULL;
 *len = 0;
 if (oldlen == 0) {
  *bytes = malloc(1);
  if (!*bytes) return -1;
  (*bytes)[0] = '\0';
 } else if (wpe_journal_side_get(record, k, bytes, len) != 0 || *len != oldlen) {
  free(*bytes);
  *bytes = NULL;
  return -1;
 }
 wpe_runhash_sha256_hex(*bytes, *len, hex);
 if (strcmp(hex, oldsha) == 0) return 0;
 free(*bytes);
 *bytes = NULL;
 return -1;
}

/**
 * ws_replay_put_back - Give a file of a dead editor's apply its old bytes, or take it away when the apply made it.
 * @record/@k: the record and the item's number; @existed/@oldlen/@oldsha: what the record holds of the old file;
 * @dirfd/@leaf/@x: the file's folder, open, its name there and what the look found.
 * Return: WS_REPLAY_PUT_BACK, or WS_REPLAY_LEFT when it could not be.
 */
static WsReplayFile ws_replay_put_back(const char *record, unsigned long k, int existed, unsigned long oldlen, const char *oldsha,
                                       int dirfd, const char *leaf, const WpeWriteExpect *x)
{
 WpeWriteOutcome o;
 char *old;
 size_t len;
 int rc;

 if (!existed) return wpe_write_unlink_at(dirfd, leaf) == 0 ? WS_REPLAY_PUT_BACK : WS_REPLAY_LEFT;
 if (ws_replay_old_bytes(record, k, oldlen, oldsha, &old, &len) != 0) return WS_REPLAY_LEFT;
 rc = wpe_write_restore_text_at(dirfd, leaf, old, len, WPE_WRITE_NO_RECORDED_MODE, NULL, x, &o);
 free(old);
 return rc == 0 ? WS_REPLAY_PUT_BACK : WS_REPLAY_LEFT;
}

/**
 * ws_replay_folder_open - Open the folder of a journaled file, following no link, and see that the file is still the one.
 * @root: the journaled folder; @rel: the file below it; @x: the look taken before its bytes were read;
 * @leaf: receives its name in the folder.
 * Return: the folder's descriptor, or -1 when the way or the file is not the same any more.
 *
 * What the user gets: the file whose bytes were compared is the one that is changed or taken away, so a link that
 * takes a folder's name in between leads the replay to nothing of theirs.
 */
static int ws_replay_folder_open(const char *root, const char *rel, const WpeWriteExpect *x, const char **leaf)
{
 const char *slash = strrchr(rel, '/');
 char dir[WPE_PATH_SIZE];
 WpeWriteExpect now;
 int rootfd, dirfd;

 *leaf = slash ? slash + 1 : rel;
 if (WPE_FMT_WHOLE(dir, "%.*s", slash ? (int)(slash - rel) : 0, rel) != WPE_FMT_OK) return -1;
 rootfd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (rootfd < 0) return -1;
 dirfd = wpe_write_folder_open(rootfd, dir);
 close(rootfd);
 if (dirfd < 0) return -1;
 ws_apply_expect_at(dirfd, *leaf, &now);
 if (!now.exists || wpe_seen_judge_untouched(&x->seen, &now.seen) != WPE_SEEN_SAME) {
  close(dirfd);
  return -1;
 }
 wpe_ai_test_swap_at(WS_TEST_SWAP_AFTER_REVERT_CHECK);
 return dirfd;
}

/**
 * ws_replay_one_file - Finish one file of a dead editor's apply, by compare and swap.
 * @record: the record's path; @root: the journaled folder; @w: the words of the line "file ...".
 * @left: receives the path when the file was left.
 * Return: what was done.
 *
 * The file is given its old bytes only while its bytes are still the ones the apply wrote: a file that the user
 * changed since is left as it is.  A file that already holds its old bytes needs nothing.
 */
static WsReplayFile ws_replay_one_file(const char *record, const char *root, char **w, const char **left)
{
 char full[WPE_PATH_SIZE], real[WPE_PATH_RESOLVED_MAX], hex[WPE_RUNHASH_HEX], *now;
 unsigned long long k, existed, oldlen;
 WpeWriteExpect x;
 WpeReadOutcome ro;
 const char *leaf;
 size_t len;
 int dirfd;
 WsReplayFile did;

 *left = w[6];
 if (wpe_journal_u(w[1], &k) != 0 || wpe_journal_u(w[2], &existed) != 0 || wpe_journal_u(w[5], &oldlen) != 0 ||
     wpe_journal_word_decode(w[3]) == (size_t)-1 || wpe_journal_word_decode(w[4]) == (size_t)-1 || wpe_journal_word_decode(w[6]) == (size_t)-1 ||
     ws_apply_target(root, w[6], full, sizeof full, real, sizeof real, &x) != 0)
  return WS_REPLAY_LEFT;
 now = ws_read_before_image(real, &len, &ro);
 if (!now) return wpe_read_outcome_missing(&ro) && !existed ? WS_REPLAY_UNTOUCHED : WS_REPLAY_LEFT;
 wpe_runhash_sha256_hex(now, len, hex);
 free(now);
 if (strcmp(hex, w[4]) != 0) return existed && strcmp(hex, w[3]) == 0 ? WS_REPLAY_UNTOUCHED : WS_REPLAY_LEFT;
 dirfd = ws_replay_folder_open(root, w[6], &x, &leaf);
 if (dirfd < 0) return WS_REPLAY_LEFT;
 did = ws_replay_put_back(record, (unsigned long)k, (int)existed, (unsigned long)oldlen, w[3], dirfd, leaf, &x);
 close(dirfd);
 return did;
}

/**
 * ws_replay_folders_remove - Take away the folders a dead editor's apply made, deepest first, when they are empty.
 * @root: the journaled folder; @folders/@n: the folders the record names.
 */
static void ws_replay_folders_remove(const char *root, char (*folders)[WPE_PATH_SIZE], int n)
{
 int fd = n > 0 ? open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;

 if (fd < 0) return;
 (void)wpe_write_folders_remove(fd, folders, n);
 close(fd);
}

/**
 * ws_replay_say_count - Say how many files the replay put back, in the number's own words.
 * @say/@data: where the line goes; @root: the folder; @put_back: the count.
 */
static void ws_replay_say_count(WpeJournalSay say, void *data, const char *root, int put_back)
{
 char msg[WPE_AI_REFUSAL_LINE_MAX];

 if (put_back == 1) {
  if (WPE_FMT_SHOWN(msg, "[AI] the editor ended while it applied your hooks' changes in %s. 1 file was put back.", root) == WPE_FMT_OK)
   ws_apply_say(say, data, msg);
 } else {
  if (WPE_FMT_SHOWN(msg, "[AI] the editor ended while it applied your hooks' changes in %s. %d files were put back.", root, put_back) == WPE_FMT_OK)
   ws_apply_say(say, data, msg);
 }
}

/**
 * ws_replay_files - Put back the files of a dead editor's apply, and the folders it made.
 * @record: the record's path; @root: the folder; @body: the record's file and folder lines.
 * @say/@data: where the lines go.
 *
 * Two lines at the end say how many were put back, and that anything staged is from the commit that was not made.
 */
static void ws_replay_files(const char *record, const char *root, char *body, WpeJournalSay say, void *data)
{
 char *cursor = body, *line, *w[WS_APPLY_WORDS_MAX], (*folders)[WPE_PATH_SIZE], msg[WPE_AI_REFUSAL_LINE_MAX];
 const char *left = NULL;
 int put_back = 0, n_folders = 0;

 folders = calloc(WS_APPLY_FOLDERS_MAX, sizeof *folders);
 while (folders && (line = ws_apply_line_next(&cursor)) != NULL) {
  size_t nw = wpe_journal_split(line, w, WS_APPLY_WORDS_MAX);

  if (nw == 7 && strcmp(w[0], "file") == 0) {
   WsReplayFile did = ws_replay_one_file(record, root, w, &left);

   if (did == WS_REPLAY_PUT_BACK) put_back++;
   else if (did == WS_REPLAY_LEFT && WPE_FMT_SHOWN(msg, "[AI] %s was left as it is: it is not the file the apply wrote.", left) == WPE_FMT_OK) ws_apply_say(say, data, msg);
  } else if (nw == 2 && strcmp(w[0], "folder") == 0 && n_folders < WS_APPLY_FOLDERS_MAX && wpe_journal_word_decode(w[1]) != (size_t)-1 &&
             wpe_path_copy(folders[n_folders], WPE_PATH_SIZE, w[1]) == 0) {
   n_folders++;
  }
 }
 if (folders) ws_replay_folders_remove(root, folders, n_folders);
 free(folders);
 ws_replay_say_count(say, data, root, put_back);
 ws_apply_say(say, data, "[AI] if git shows the review's files as staged, that is from the commit that was not made.");
}

/**
 * ws_replay_say_root - Say a line of the replay that names the folder.
 * @say/@data: the callback; @fmt: the line's words with one %s for the folder; @root: the folder.
 */
static void ws_replay_say_root(WpeJournalSay say, void *data, const char *fmt, const char *root)
{
 char msg[WPE_AI_REFUSAL_LINE_MAX];

 if (WPE_FMT_WHOLE(msg, fmt, root) == WPE_FMT_OK) ws_apply_say(say, data, msg);
}

/**
 * ws_replay_decide - Decide what a dead editor's apply needs, in the order the design gives.
 * @rec: the record; @record: its path.
 * Return: WPE_JOURNAL_DONE or WPE_JOURNAL_KEEP.
 */
static int ws_replay_decide(WsApplyRecord *rec, const char *record, WpeJournalSay say, void *data)
{
 struct stat st;
 WsPublished published;

 if (strcmp(rec->state, "done") == 0) return WPE_JOURNAL_DONE;
 if (stat(rec->root, &st) != 0 && errno == ENOENT) {
  ws_replay_say_root(say, data, "[AI] the editor ended while it applied your hooks' changes in %s, which is gone.", rec->root);
  return WPE_JOURNAL_DONE;
 }
 if (!ws_replay_root[0] || strcmp(rec->root, ws_replay_root) != 0) {
  ws_replay_say_root(say, data, "[AI] the editor ended while it applied your hooks' changes in %s. Open the editor there to finish it.", rec->root);
  return WPE_JOURNAL_KEEP;
 }
 published = ws_apply_published(rec->root, rec->ref, rec->head);
 if (published == WS_PUBLISHED_UNKNOWN) {
  ws_replay_say_root(say, data, "[AI] the editor ended while it applied your hooks' changes in %s. git gave no answer, so nothing was changed. "
                                "It is looked at again at the next start.", rec->root);
  return WPE_JOURNAL_KEEP;
 }
 if (published == WS_PUBLISHED_MOVED) {
  ws_replay_say_root(say, data, "[AI] the editor ended while it committed your hooks' changes in %s. The files were left as they are: look at git log.", rec->root);
  return WPE_JOURNAL_DONE;
 }
 ws_replay_files(record, rec->root, rec->body, say, data);
 return WPE_JOURNAL_DONE;
}

/**
 * wpe_ai_apply_replay - The `apply` kind: finish an apply of the hooks' changes that an editor left in the middle.
 * @path: the record; @text/@len: its bytes; @say/@data: where its lines go.
 * Return: WPE_JOURNAL_DONE when the record is finished with, WPE_JOURNAL_KEEP when it must be looked at again
 * (git did not answer, or the apply was made in another folder).
 *
 * What the user gets: after a kill during the apply of a formatter's changes, the next editor started in that
 * folder puts the files back, and never undoes files under a commit that was published.  In this order: state
 * done; the folder gone; the folder not this editor's; git asked whether the commit was published; the files
 * compared and swapped.
 */
int wpe_ai_apply_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
 WsApplyRecord rec;

 WpeAiWaitScope scope;
 int rc;

 (void)len;
 if (ws_apply_record_read(text, &rec) != 0) {
  ws_apply_say(say, data, "[AI] a record of an apply of your hooks' changes could not be read and was removed.");
  return WPE_JOURNAL_DONE;
 }
 wpe_ai_wait_scope_enter(&scope, &ws_words_replay_apply, 0);
 rc = ws_replay_decide(&rec, path, say, data);
 wpe_ai_wait_scope_leave(&scope);
 return rc;
}

/* ---- the stage: the bytes the commit is made from -----------------------------------------
   At `c` the editor reads each listed file once, copies those bytes into a held room only the
   editor writes, and compares them with what the review recorded.  The commit is then made from
   the stage and never from the work tree, so what happens on the disk after that read cannot
   reach it.  Under the room's `in/`: `tree/<path>` for each file (a link made as a link, a
   checkout's modes), `list` and `gone` (the listed and the removed paths, NUL separated),
   `list.lit` and `gone.lit` (the same as literal pathspecs), and `msg`. */
#define WS_STAGE_LITERAL      ":(literal)"
#define WS_STAGE_MODE_FILE    0644       /* a checkout's modes: nobody else can read the stage either way */
#define WS_STAGE_MODE_EXEC    0755
#define WS_STAGE_FILE_MAX     ((size_t)64 << 20)    /* the most one file may hold for the review's commit */
#define WS_STAGE_TOTAL_MAX    ((size_t)512 << 20)   /* and all the files together */
/* The test seam stage-file-max:N (we_testseam.h) gives one file a smaller bound, N bytes. */
#define WS_IGNORE_LIST_LEAF   "ignore-list"

/** Why the stage could not be made: each is one sentence of `c`. */
typedef enum {
 WS_STAGE_OK,
 WS_STAGE_CHANGED,         /* a file is not the one the review showed */
 WS_STAGE_KEEPS_CHANGING,  /* the review could not read a file twice the same */
 WS_STAGE_NOT_A_FILE,      /* a row is neither a file, a link nor a removal */
 WS_STAGE_TOO_BIG,         /* over WS_STAGE_FILE_MAX or WS_STAGE_TOTAL_MAX */
 WS_STAGE_HEAD_MOVED,      /* the branch is not where the review saw it */
 WS_STAGE_SANDBOX_REFUSED, /* the sandbox that holds git would not start for a question of `c` */
 WS_STAGE_GIT_UNANSWERED,  /* git did not answer where the branch stands */
 WS_STAGE_FAILED           /* the stage could not be written, or git did not answer the ignore check */
} WsStageWhy;

/** ws_stage_file_max - The most one file may hold (the test seam may lower it). */
static size_t ws_stage_file_max(void)
{
 int v = wpe_test_fault_count(WPE_TEST_FAULT_STAGE_FILE_MAX);

 return v > 0 ? (size_t)v : WS_STAGE_FILE_MAX;
}

/** ws_stage_top - The path of @rel (below the workspace) below the repository's top. Return: 0, or -1 when it does not fit. */
static int ws_stage_top(const WsStage *s, const char *rel, char *top, size_t sz)
{
 return wpe_fmt_whole(top, sz, "%s%s", s->prefix, rel) == WPE_FMT_OK ? 0 : -1;
}

/** ws_stage_entry_add - Add one path to the stage.  Return: its entry, or NULL out of memory. */
static WsStageEntry *ws_stage_entry_add(WsStage *s, const char *rel, const char *full, const WsIdent *id)
{
 WsStageEntry *grown;
 WsStageEntry *e;
 char top[WPE_PATH_SIZE];

 if (ws_stage_top(s, rel, top, sizeof top) != 0) return NULL;
 grown = realloc(s->e, (size_t)(s->n + 1) * sizeof *grown);
 if (!grown) return NULL;
 s->e = grown;
 e = &s->e[s->n];
 memset(e, 0, sizeof *e);
 e->rel = ws_strdup(rel);
 e->top = ws_strdup(top);
 e->full = full ? ws_strdup(full) : NULL;
 e->id = id;
 if (!e->rel || !e->top || (full && !e->full)) {
  free(e->rel); free(e->top); free(e->full);
  return NULL;
 }
 s->n++;
 return e;
}

/** ws_stage_entry_of - The entry whose path below the repository's top is @top, or NULL. */
static WsStageEntry *ws_stage_entry_of(WsStage *s, const char *top)
{
 int i;

 for (i = 0; i < s->n; i++)
  if (strcmp(s->e[i].top, top) == 0) return &s->e[i];
 return NULL;
}

/** ws_stage_entry_of_rel - The entry whose path below the workspace is @rel, or NULL. */
static WsStageEntry *ws_stage_entry_of_rel(WsStage *s, const char *rel)
{
 char top[WPE_PATH_SIZE];

 return ws_stage_top(s, rel, top, sizeof top) == 0 ? ws_stage_entry_of(s, top) : NULL;
}

/**
 * ws_stage_drop - Let go of the stage: its room, which the owner removes, and its list.
 * @s: the stage, made or not.
 */
static void ws_stage_drop(WsStage *s)
{
 int i;

 for (i = 0; i < s->n; i++) {
  free(s->e[i].rel); free(s->e[i].top); free(s->e[i].full);
 }
 free(s->e);
 wpe_contain_room_drop(&s->room);
 memset(s, 0, sizeof *s);
}

/**
 * ws_row_is_of_a_file_before_the_run - Is this row about a file git did not track before the run?
 * @path: the row's file; @kind: the record's verdict for it.
 *
 * What the user gets: `c` commits what git tracked before the run and what the run made, never a
 * file of the user's that was untracked or ignored and that the run edited: those are the user's
 * to add.  The record knows them by what it holds: a copy of the file, or a verdict that the file
 * existed and was written or replaced (listed then, same or another object now).
 */
static int ws_row_is_of_a_file_before_the_run(const char *path, WpeCkVerdictKind kind)
{
 mode_t bits;
 int image;

 if (kind == WPE_CK_REPLACED || kind == WPE_CK_CHANGED_NO_COPY) return 1;
 if (kind == WPE_CK_BITS) return !ws_bits_tracked(path, &bits);
 return wpe_ckrec_link_then(ck_rec, path) || wpe_ckrec_may_restore(ck_rec, path, &image);
}

/** ws_git_keeps_no_modes - Has he told git not to look at whether a file runs (core.fileMode)? */
static int ws_git_keeps_no_modes(void)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(1)];

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, "cd %s && test \"$(" WS_GIT_WORD " config --type=bool --get core.fileMode)\" = false", q) != WPE_FMT_OK)
  return 0;
 return ws_git_ask(WS_GITQ_STAGE_IGNORED, cmd, WS_GIT_KIND_PLAIN) == WS_GIT_YES;
}

/**
 * ws_row_is_no_change_to_git - Is this row about bits a commit does not hold?
 * @c: the row; @no_modes: what ws_git_keeps_no_modes said, -1 before it was asked.
 *
 * git keeps only whether a file runs, and not that when he told it so.  A file that cannot be read is no part of a
 * commit either.
 */
static int ws_row_is_no_change_to_git(const ws_change *c, int *no_modes)
{
 const WsBitsRow *row = c->kind == WPE_CK_BITS ? ws_bits_row_of(c->path) : NULL;

 if (!row) return 0;
 if (row->folder || ((row->was ^ row->left) & S_IXUSR) == 0 || ws_bits_forbid_reading(c->path)) return 1;
 if (*no_modes < 0) *no_modes = ws_git_keeps_no_modes();
 return *no_modes;
}

/** ws_row_is_in_doubt - Does the review say of this row that the change may be his? */
static int ws_row_is_in_doubt(WpeCkVerdictKind kind)
{
 return ws_kind_says_all(kind) || kind == WPE_CK_BITS_DOUBT;
}

/** ws_stage_entry_leave_in_doubt - Keep this path out of the commit, as one that may be his. */
static void ws_stage_entry_leave_in_doubt(WsStageEntry *e)
{
 e->doubt = e->left_out = 1;
 e->added = 0;
}

/**
 * ws_stage_rows - Make an entry of each file the review listed, once each.
 * @s: the stage; @c/@n: the rows.
 * Return: the WS_STAGE_* reason a row cannot be committed, or WS_STAGE_OK.
 *
 * What the user gets: `c` never commits a text the review did not show as the run's.  A file it lists as
 * maybe his stays out, whatever is in it now.
 */
static WsStageWhy ws_stage_rows(WsStage *s, const ws_change *c, int n, char *bad, size_t badsz)
{
 int i, no_modes = -1;

 for (i = 0; i < n; i++) {
  const char *rel = ws_path_under_root(c[i].path, ck_dir);
  const WsIdent *id = ws_id_of(c[i].path);
  int half = ws_half_is(c[i].path), doubt = half || ws_row_is_in_doubt(c[i].kind);
  WsStageEntry *e;

  if (ws_row_is_no_change_to_git(&c[i], &no_modes)) {
   s->modes_out++;
   continue;
  }
  e = ws_stage_entry_of_rel(s, rel);
  if (e) {
   if (doubt) ws_stage_entry_leave_in_doubt(e);
   continue;
  }
  (void)wpe_fmt_shown(bad, badsz, "%s", rel);
  if (id && id->what == WS_ID_CHANGING) return WS_STAGE_KEEPS_CHANGING;
  if (!doubt && (!id || (id->what != WS_ID_FILE && id->what != WS_ID_LINK && id->what != WS_ID_GONE)))
   return WS_STAGE_NOT_A_FILE;
  e = ws_stage_entry_add(s, rel, c[i].path, id);
  if (!e) return WS_STAGE_FAILED;
  e->gone = id && id->what == WS_ID_GONE;
  e->before_run = !e->gone && ws_row_is_of_a_file_before_the_run(c[i].path, c[i].kind);
  e->left_out = e->before_run;
  e->added = c[i].kind != WPE_CK_STAYED && c[i].kind != WPE_CK_BITS && !e->gone && !e->left_out;
  e->half = half;
  if (doubt) ws_stage_entry_leave_in_doubt(e);
 }
 return WS_STAGE_OK;
}

/**
 * ws_stage_folder_of - The folder and the name of a path in the stage.
 * @top: the path below the repository's top; @folder/@sz: receive "tree" or "tree/<folders>";
 * @name: receives the last component.
 * Return: 0, or -1 when it does not fit.
 */
static int ws_stage_folder_of(const char *top, char *folder, size_t sz, const char **name)
{
 const char *slash = strrchr(top, '/');

 if (!slash) {
  *name = top;
  return wpe_path_copy(folder, sz, WS_STAGE_TREE);
 }
 *name = slash + 1;
 return wpe_fmt_whole(folder, sz, WS_STAGE_TREE "/%.*s", (int)(slash - top), top) == WPE_FMT_OK ? 0 : -1;
}

/** ws_stage_mode - The mode a staged file is made with. */
static mode_t ws_stage_mode(int exec)
{
 return exec ? WS_STAGE_MODE_EXEC : WS_STAGE_MODE_FILE;
}

/**
 * ws_stage_put_link - Make a listed link in the stage as a link.
 * @s: the stage; @e: the entry.  Return: a WS_STAGE_* reason.
 *
 * The target is read once and digested as read: a link retargeted since the review is a change.
 */
static WsStageWhy ws_stage_put_link(WsStage *s, const WsStageEntry *e)
{
 char target[WPE_PATH_SIZE], folder[WPE_PATH_SIZE], sha[WPE_RUNHASH_HEX];
 const char *name;
 WpeSeen st;
 ssize_t len;
 int dirfd, rc;

 if (wpe_seen_look_name(e->full, 0, &st) != 0 || !ws_ident_look_same(e->id, &st)) return WS_STAGE_CHANGED;
 len = readlink(e->full, target, sizeof target - 1);
 if (len < 0) return WS_STAGE_CHANGED;
 target[len] = '\0';
 wpe_runhash_sha256_hex(target, (size_t)len, sha);
 if (strcmp(sha, e->id->sha) != 0) return WS_STAGE_CHANGED;
 if (ws_stage_folder_of(e->top, folder, sizeof folder, &name) != 0 || wpe_contain_room_in_dir(&s->room, folder, &dirfd) != 0)
  return WS_STAGE_FAILED;
 rc = wpe_contain_room_in_link(&s->room, dirfd, name, target);
 close(dirfd);
 return rc == 0 ? WS_STAGE_OK : WS_STAGE_FAILED;
}

/**
 * ws_stage_copy_digest - Digest the stage's own copy of a file.
 * @s: the stage; @e: the entry; @id: receives what the copy is.
 */
static void ws_stage_copy_digest(const WsStage *s, const WsStageEntry *e, WsIdent *id)
{
 char in[WPE_PATH_SIZE], tree[WPE_PATH_SIZE], mine[WPE_PATH_SIZE];
 size_t size;

 memset(id, 0, sizeof *id);
 id->what = WS_ID_OTHER;
 if (wpe_contain_room_in(&s->room, "", in, sizeof in) != 0 || wpe_path_join(tree, sizeof tree, in, WS_STAGE_TREE) != 0 ||
     wpe_path_join(mine, sizeof mine, tree, e->top) != 0)
  return;
 ws_ident_take(mine, id, &size);
}

/**
 * ws_stage_put_file - Copy a listed file into the stage, from the one read of it.
 * @s: the stage; @e: the entry.  Return: a WS_STAGE_* reason.
 *
 * What the user gets: the commit holds the bytes this one read gave, which are compared, as
 * the stage holds them, with the bytes the review showed.
 */
static WsStageWhy ws_stage_put_file(WsStage *s, const WsStageEntry *e)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN_NOFOLLOW(WS_ID_READ_WHAT);
 WpeReadOutcome o;
 char folder[WPE_PATH_SIZE];
 const char *name;
 WsIdent copy;
 WpeSeen st;
 int fd, dirfd, rc, exec, stable;

 fd = wpe_read_open(e->full, &ask, &o);
 if (fd < 0) return WS_STAGE_CHANGED;
 if (wpe_seen_look_fd(fd, &st) != 0 || !ws_ident_look_same(e->id, &st)) {
  close(fd);
  return WS_STAGE_CHANGED;
 }
 exec = (o.mode & S_IXUSR) != 0;
 if ((size_t)o.size > ws_stage_file_max() || s->total + (size_t)o.size > WS_STAGE_TOTAL_MAX) {
  close(fd);
  return WS_STAGE_TOO_BIG;
 }
 if (exec != e->id->exec) {
  close(fd);
  return WS_STAGE_CHANGED;
 }
 if (ws_stage_folder_of(e->top, folder, sizeof folder, &name) != 0 || wpe_contain_room_in_dir(&s->room, folder, &dirfd) != 0) {
  close(fd);
  return WS_STAGE_FAILED;
 }
 rc = wpe_contain_room_in_copy(&s->room, dirfd, name, fd, ws_stage_mode(exec));
 stable = wpe_seen_look_fd(fd, &st) == 0 && ws_ident_look_same(e->id, &st);   /* not written while it was copied */
 close(dirfd);
 close(fd);
 if (rc != 0) return WS_STAGE_FAILED;
 if (!stable) return WS_STAGE_CHANGED;
 s->total += (size_t)o.size;
 ws_stage_copy_digest(s, e, &copy);
 return copy.what == WS_ID_FILE && strcmp(copy.sha, e->id->sha) == 0 ? WS_STAGE_OK : WS_STAGE_CHANGED;
}

/**
 * ws_stage_copy_entry - Bring one listed path into the stage as the review showed it.
 * @s: the stage; @e: the entry.  Return: a WS_STAGE_* reason.
 */
static WsStageWhy ws_stage_copy_entry(WsStage *s, const WsStageEntry *e)
{
 WsIdent now;
 size_t size;

 if (e->left_out) return WS_STAGE_OK;
 if (e->id->what == WS_ID_GONE) {
  ws_ident_take(e->full, &now, &size);
  return now.what == WS_ID_GONE ? WS_STAGE_OK : WS_STAGE_CHANGED;
 }
 if (e->id->what == WS_ID_LINK) return ws_stage_put_link(s, e);
 return ws_stage_put_file(s, e);
}

/** The line that asks which of the listed files the user's .gitignore ignores, and is not in HEAD. */
#define WS_IGNORE_RAW      "\"$" WS_ROOM_OUT_VAR "/raw\""
#define WS_IGNORE_FMT \
 "cd %s && GIT_OPTIONAL_LOCKS=0 " WS_GIT_WORD " check-ignore -z --stdin < \"$" WS_ROOM_IN_VAR "/" WS_IGNORE_LIST_LEAF \
 "\" > " WS_IGNORE_RAW "; R=$?; if [ $R -gt 1 ]; then exit $R; fi; " \
 "if [ -s " WS_IGNORE_RAW " ]; then xargs -0 -n 1 sh -c '" WS_GIT_WORD " cat-file -e \"HEAD:$1\" 2>/dev/null || printf \"%%s\\0\" \"$1\"' sh < " \
 WS_IGNORE_RAW " > " WS_OUT_ANSWER "; else : > " WS_OUT_ANSWER "; fi"

/** The line that asks which of the listed files the commit %s holds. */
#define WS_HELD_FMT \
 "cd %s && xargs -0 " WS_GIT_WORD " --literal-pathspecs ls-tree -r -z --name-only %s -- < \"$" WS_ROOM_IN_VAR "/" WS_IGNORE_LIST_LEAF \
 "\" > " WS_OUT_ANSWER

/** Which entries a question to git is about. */
typedef int (*WsStagePick)(const WsStageEntry *e);

/** ws_stage_is_added - A file git may refuse as ignored. */
static int ws_stage_is_added(const WsStageEntry *e) { return e->added; }

/** ws_stage_is_removal - A removal the commit is to hold. */
static int ws_stage_is_removal(const WsStageEntry *e) { return e->gone && !e->left_out; }

/**
 * ws_stage_names - The names of the entries @pick takes, NUL separated.
 * @s: the stage; @len: receives the byte count.  Return: the malloc'd list, or NULL when there is none.
 */
static char *ws_stage_names(const WsStage *s, WsStagePick pick, size_t *len)
{
 size_t total = 0, off = 0;
 char *buf;
 int i;

 for (i = 0; i < s->n; i++)
  if (pick(&s->e[i])) total += strlen(s->e[i].rel) + 1;
 *len = total;
 buf = total ? malloc(total) : NULL;
 for (i = 0; buf && i < s->n; i++) {
  size_t l;

  if (!pick(&s->e[i])) continue;
  l = strlen(s->e[i].rel) + 1;
  memcpy(buf + off, s->e[i].rel, l);
  off += l;
 }
 return buf;
}

/**
 * ws_stage_ask_names - Ask git about the names of some entries.
 * @s: the stage; @pick: which entries; @cmd: the line, which reads the names from the room and answers with some of them;
 * @named/@nnamed: receive the full paths git answered with.
 * Return: WS_STAGE_OK (also when no entry is picked), WS_STAGE_SANDBOX_REFUSED when the sandbox that holds git
 * would not start, or WS_STAGE_FAILED when git did not answer the question.
 */
static WsStageWhy ws_stage_ask_names(const WsStage *s, WsStagePick pick, const char *cmd, char ***named, int *nnamed)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, (size_t)WS_GIT_LIST_MAX);
 WsRoomInput input;
 WsRoomAnswer ans;
 WsGitRoom use;
 WsGitReply reply;
 size_t len = 0;
 char *list = ws_stage_names(s, pick, &len), *out;
 int status = 0;

 if (!list) return WS_STAGE_OK;
 ws_git_answer_use(&use, &ans, &ask);
 input.leaf = WS_IGNORE_LIST_LEAF;
 input.bytes = list;
 input.len = len;
 use.in = &input;
 use.nin = 1;
 out = ws_git_run_with(WS_GITQ_STAGE_IGNORED, cmd, &status, WS_GIT_KIND_PLAIN, WPE_CONTAIN_SIGN_NONE, &use);
 reply = ws_git_reply_of_done(status);
 if (reply != WS_GIT_YES) wpe_ai_trace("changeset ignore check status=%d said=%s", status, out ? out : "");
 free(out);
 free(list);
 if (reply != WS_GIT_YES) {
  free(ans.text);
  return reply == WS_GIT_REFUSED ? WS_STAGE_SANDBOX_REFUSED : WS_STAGE_FAILED;
 }
 if (ans.text) ws_parse_nul_list(ans.text, ans.len, named, nnamed);
 free(ans.text);
 return WS_STAGE_OK;
}

/**
 * ws_stage_mark_never_in - Leave out of the commit the removal of what the last commit does not hold.
 * @s: the stage; @head: the last commit, "" when there is none.
 * Return: as ws_stage_ask_names.
 *
 * What the user gets: a run that moved or removed a file git never had can be committed: such a removal is
 * nothing to git, and naming it would end the whole commit ("pathspec did not match any files").  When the
 * user had staged the file, it stays staged.
 */
static WsStageWhy ws_stage_mark_never_in(WsStage *s, const char *head)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_TEMPLATE_MAX + WPE_PATH_SIZE], **held = NULL;
 WsStageWhy why = WS_STAGE_OK;
 int i, nheld = 0;

 if (head[0]) {
  if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_git_fmt(cmd, sizeof cmd, WS_HELD_FMT, q, head) != WPE_FMT_OK)
   return WS_STAGE_FAILED;
  why = ws_stage_ask_names(s, ws_stage_is_removal, cmd, &held, &nheld);
  if (why != WS_STAGE_OK) return why;
 }
 for (i = 0; i < s->n; i++)
  if (ws_stage_is_removal(&s->e[i]) && !ws_list_has(held, nheld, s->e[i].full)) s->e[i].never_in = s->e[i].left_out = 1;
 wpe_ai_free_list(held, nheld);
 return WS_STAGE_OK;
}

/**
 * ws_stage_mark_ignored - Leave out of the commit what the user's .gitignore ignores.
 * @s: the stage.
 * Return: as ws_stage_ask_names.
 *
 * What the user gets: a build product the run made is not committed by accident, as
 * `git add` would not have staged it; a file the user staged by hand with `git add -f` is in
 * their own index, so it is not named here and is committed.
 */
static WsStageWhy ws_stage_mark_ignored(WsStage *s)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_TEMPLATE_MAX + WPE_PATH_SIZE], **named = NULL;
 WsStageWhy why;
 int i, nnamed = 0;

 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || ws_git_fmt(cmd, sizeof cmd, WS_IGNORE_FMT, q) != WPE_FMT_OK)
  return WS_STAGE_FAILED;
 why = ws_stage_ask_names(s, ws_stage_is_added, cmd, &named, &nnamed);
 if (why != WS_STAGE_OK) return why;
 for (i = 0; i < s->n; i++)
  if (s->e[i].added && ws_list_has(named, nnamed, s->e[i].full)) s->e[i].left_out = 1;
 wpe_ai_free_list(named, nnamed);
 return WS_STAGE_OK;
}

/**
 * ws_stage_make - Read every listed file once and make the stage from those bytes.
 * @s: receives the stage; @w: where HEAD stands now; @c/@n: the review's rows;
 * @bad/@badsz: receive the path a refusal is about.
 * Return: WS_STAGE_OK, or the reason `c` makes no commit (the stage is dropped then).
 *
 * What the user gets: `c` is refused, before any hook runs and with the file named, when a
 * file is not the one the review showed, and what the commit holds can no longer change under
 * it.  The only maker of the stage's room.
 */
static WsStageWhy ws_stage_make(WsStage *s, const WsCommitWhere *w, const ws_change *c, int n, char *bad, size_t badsz)
{
 WsStageWhy why;
 int i, tree_fd;

 memset(s, 0, sizeof *s);
 bad[0] = '\0';
 if (wpe_contain_room_make(&s->room, WPE_ROOM_HELD) != 0) return WS_STAGE_FAILED;
 if (wpe_path_copy(s->prefix, sizeof s->prefix, w->prefix) != 0 || wpe_contain_room_in_dir(&s->room, WS_STAGE_TREE, &tree_fd) != 0)
  why = WS_STAGE_FAILED;
 else {
  close(tree_fd);
  why = ws_stage_rows(s, c, n, bad, badsz);
 }
 if (why == WS_STAGE_OK) why = ws_stage_mark_ignored(s);
 if (why == WS_STAGE_OK) why = ws_stage_mark_never_in(s, w->head);
 for (i = 0; why == WS_STAGE_OK && i < s->n; i++) {
  why = ws_stage_copy_entry(s, &s->e[i]);
  if (why != WS_STAGE_OK) (void)wpe_fmt_shown(bad, badsz, "%s", s->e[i].rel);
 }
 if (why != WS_STAGE_OK) ws_stage_drop(s);
 return why;
}

/**
 * ws_stage_say_left_out_one - Say why one row is not in the commit.
 * @f: any window of the editor; @e: the entry that was left out.
 */
static void ws_stage_say_left_out_one(FENSTER *f, const WsStageEntry *e)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 if (e->doubt) {                 /* also in the pane: it is what he expects in the commit and does not get */
  WPE_FMT_SHOWN(line, "[AI] not committed, %s: %s", e->half ? "may be half written" : "changed by it or by you", e->rel);
  ws_say_notice(f, line);
  return;
 }
 if (e->never_in)
  WPE_FMT_SHOWN(line, "[AI] not in the commit: %s was removed, and your last commit does not have it.", e->rel);
 else if (e->before_run)
  WPE_FMT_SHOWN(line, "[AI] left out of the commit: %s was untracked or ignored by git before the run.", e->rel);
 else
  WPE_FMT_SHOWN(line, "[AI] left out of the commit: %s is ignored by your .gitignore.", e->rel);
 wpe_ai_message(line, f);
}

/**
 * ws_stage_say_left_out - Say each row the commit leaves out, and why.
 * @f: any window of the editor; @s: the stage.
 *
 * What the user gets: a row that is not in the commit is never silent: a build product the user's
 * .gitignore ignores, or a file of theirs that git did not track before the run, is named.
 */
static void ws_stage_say_left_out(FENSTER *f, const WsStage *s)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];
 int i;

 for (i = 0; i < s->n; i++)
  if (s->e[i].left_out) ws_stage_say_left_out_one(f, &s->e[i]);
 if (s->modes_out == 0) return;
 WPE_FMT_SHOWN(line, "[AI] not in the commit: the mode of %d file%s (git does not keep it).",
               s->modes_out, s->modes_out == 1 ? "" : "s");
 wpe_ai_message(line, f);
}

/** ws_stage_listed - Does a list of kind @which hold this entry?  An entry left out of the commit is in none. */
static int ws_stage_listed(const WsStageEntry *e, int which)
{
 if (e->left_out) return 0;
 if (which == WS_LIST_GONE) return e->gone;
 if (which == WS_LIST_PRESENT) return !e->gone;
 return 1;
}

/**
 * ws_stage_bytes - The bytes the stage holds of a listed file.
 * @s: the stage; @rel: the path below the workspace; @len: receives the count.
 * Return: the malloc'd bytes, NULL when the stage holds no such file (not listed, removed, or left out).
 *
 * What the user gets: the bytes the hooks started from, as the editor itself put them there, whatever
 * the hooks did to their own copy.
 */
static char *ws_stage_bytes(WsStage *s, const char *rel, size_t *len, int *exec)
{
 char in[WPE_PATH_SIZE], tree[WPE_PATH_SIZE], mine[WPE_PATH_SIZE];
 const WsStageEntry *e = ws_stage_entry_of_rel(s, rel);
 WpeReadOutcome ro;

 if (!e || !ws_stage_listed(e, WS_LIST_PRESENT)) return NULL;
 if (wpe_contain_room_in(&s->room, "", in, sizeof in) != 0 || wpe_path_join(tree, sizeof tree, in, WS_STAGE_TREE) != 0 ||
     wpe_path_join(mine, sizeof mine, tree, e->top) != 0)
  return NULL;
 *exec = e->id && e->id->exec;       /* what the review recorded of the file, not what any copy says */
 return ws_read_before_image(mine, len, &ro);
}

/** ws_stage_replaced_by_folder - Is entry @i a removed path that another listed path now lies below (a file that became a folder)? */
static int ws_stage_replaced_by_folder(const WsStage *s, int i)
{
 size_t len = strlen(s->e[i].top);
 int j;

 if (!s->e[i].gone || s->e[i].left_out) return 0;
 for (j = 0; j < s->n; j++)
  if (j != i && !s->e[j].left_out && !s->e[j].gone && strncmp(s->e[j].top, s->e[i].top, len) == 0 && s->e[j].top[len] == '/')
   return 1;
 return 0;
}

/**
 * ws_stage_write_list - Write one NUL separated list of the stage's paths.
 * @s: the stage; @leaf: the file of `in/`; @literal: 0, 1 (write each as a literal pathspec) or WS_LITERAL_TOP
 * (each as a literal pathspec from the repository's top, a removed path under a new folder left out);
 * @which: WS_LIST_ALL, WS_LIST_GONE (the removed paths only) or WS_LIST_PRESENT (all but the removed).
 * Return: 0, or -1.
 */
static int ws_stage_write_list(WsStage *s, const char *leaf, int literal, int which)
{
 const char *prefix = literal == WS_LITERAL_TOP ? WS_STAGE_LITERAL_TOP : WS_STAGE_LITERAL;
 size_t total = 0, off = 0, lit = literal ? strlen(prefix) : 0;
 char *buf;
 int i, rc;

 for (i = 0; i < s->n; i++)
  if (ws_stage_listed(&s->e[i], which) && !(literal == WS_LITERAL_TOP && ws_stage_replaced_by_folder(s, i)))
   total += lit + strlen(s->e[i].top) + 1;
 buf = malloc(total ? total : 1);
 if (!buf) return -1;
 for (i = 0; i < s->n; i++) {
  size_t l;

  if (!ws_stage_listed(&s->e[i], which) || (literal == WS_LITERAL_TOP && ws_stage_replaced_by_folder(s, i))) continue;
  l = strlen(s->e[i].top) + 1;
  memcpy(buf + off, prefix, lit);
  memcpy(buf + off + lit, s->e[i].top, l);
  off += lit + l;
 }
 rc = wpe_contain_room_write_in(&s->room, leaf, buf, total);
 free(buf);
 return rc;
}

/**
 * ws_stage_take_one - Put into the stage the text one applied change holds.
 * @s: the stage; @rel: the file below the workspace; @bytes/@len: its text; @exec: its executable bit.
 * Return: 0, or -1.
 *
 * The text replaces the staged file, and a file the hooks made is added to the commit.
 */
static int ws_stage_take_one(WsStage *s, const char *rel, const char *bytes, size_t len, int exec)
{
 char top[WPE_PATH_SIZE], folder[WPE_PATH_SIZE];
 const char *name;
 int dirfd, rc;

 if (ws_stage_top(s, rel, top, sizeof top) != 0 || ws_stage_folder_of(top, folder, sizeof folder, &name) != 0 ||
     wpe_contain_room_in_dir(&s->room, folder, &dirfd) != 0)
  return -1;
 rc = wpe_contain_room_in_put(&s->room, dirfd, name, bytes, len, ws_stage_mode(exec));
 close(dirfd);
 if (rc != 0) return -1;
 if (!ws_stage_entry_of(s, top) && !ws_stage_entry_add(s, rel, NULL, NULL)) return -1;
 return 0;
}

/**
 * ws_stage_take_applied - Hand the stage the files the apply plan wrote.
 * @s: the stage; @p: the plan, its files written.  Return: 0, or -1 when a text could not be staged.
 *
 * What the user gets: the commit holds the bytes that were applied to their files, from the plan the files were
 * written from, and nothing else of what the hooks did.
 */
static int ws_stage_take_applied(WsStage *s, const WsApplyPlan *p)
{
 int i;

 for (i = 0; i < p->n; i++) {
  const WsHookChange *ch = p->item[i].ch;

  if (ws_stage_take_one(s, ch->rel, ch->new_text ? ch->new_text : "", ch->new_len, ch->exec) != 0) return -1;
 }
 return 0;
}

/**
 * ws_stage_publish - Write the lists and the message the commit line reads.
 * @s: the stage; @msg: the commit message.  Return: 0, or -1.
 */
static int ws_stage_publish(WsStage *s, const char *msg)
{
 return ws_stage_write_list(s, WS_STAGE_LIST_LEAF, 0, WS_LIST_ALL) == 0 && ws_stage_write_list(s, WS_STAGE_GONE_LEAF, 0, WS_LIST_GONE) == 0 &&
        ws_stage_write_list(s, WS_STAGE_LIST_LIT, 1, WS_LIST_ALL) == 0 && ws_stage_write_list(s, WS_STAGE_GONE_LIT, 1, WS_LIST_GONE) == 0 &&
        ws_stage_write_list(s, WS_STAGE_ADD_LIT, 1, WS_LIST_PRESENT) == 0 &&
        ws_stage_write_list(s, WS_STAGE_LIST_TOP, WS_LITERAL_TOP, WS_LIST_ALL) == 0 &&
        wpe_contain_room_write_in(&s->room, WS_STAGE_MSG_LEAF, msg, strlen(msg)) == 0 ? 0 : -1;
}

/**
 * ws_stage_say_why - Say in Messages and the pane why `c` made no commit.
 * @f: any window of the editor; @why: the reason; @path: the file it is about.
 */
static void ws_stage_say_why(FENSTER *f, WsStageWhy why, const char *path)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 if (why == WS_STAGE_CHANGED)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s changed after the review showed it.", path);
 else if (why == WS_STAGE_KEEPS_CHANGING)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s keeps changing.", path);
 else if (why == WS_STAGE_NOT_A_FILE)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s is not a file, a link or a removal.", path);
 else if (why == WS_STAGE_TOO_BIG)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s is too large for the review's commit. Commit it with git yourself.", path);
 else if (why == WS_STAGE_HEAD_MOVED)
  WPE_FMT_SHOWN(line, "[AI] not committed: your branch moved since the review.");
 else if (why == WS_STAGE_SANDBOX_REFUSED)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s.", ws_git_reply_words(WS_GIT_REFUSED));
 else if (why == WS_STAGE_GIT_UNANSWERED)
  WPE_FMT_SHOWN(line, "[AI] not committed: %s.", ws_git_reply_words(WS_GIT_UNANSWERED));
 else
  WPE_FMT_SHOWN(line, "[AI] not committed: the files the review listed could not be prepared.");
 wpe_ai_trace("changeset refused: %s", line);
 ws_say_notice(f, line);
}

/* ---- the commit line: one start, from the stage -----------------------------------------------
   Hooks are off (the commit view says core.hooksPath=/dev/null), GIT_WORK_TREE is the stage's
   tree, and the index the tree is built in is a private one in the room's `out/`.  The steps:
   1 read the old head into it; 2 add the listed paths (the user's clean filters and line-end
   rules run here, once, on the reviewed bytes, and a clean filter that cannot run in the stage
   fails the line with git's own words); 3 write the tree, and end when it is the old one;
   4 clean the message and make the commit object, signed only when asked; 5 copy the commit's
   entries into the real index in one write; 6 move the branch, from the old head to the new
   commit or not at all; 7 when that failed, put the index back by compare and swap.  An
   id of the repository's own length is made for a removal from the commit's own id. */
#define WS_COMMIT_EXIT_NOLIST        90   /* the stage lists nothing */
#define WS_COMMIT_EXIT_NOTHING       91   /* the tree is the old head's tree: nothing to commit */
#define WS_COMMIT_EXIT_REF           20   /* the branch moved, or git refused the new commit: the index was never touched */
#define WS_COMMIT_EXIT_INDEX_LOST_LIT "93"
#define WS_COMMIT_EXIT_INDEX_LOST    93   /* the commit is made and the branch moved, but the new index could not be put in place */
/* The test seams commit-fail-ref, commit-fail-ref-index and commit-fail-info (we_testseam.h). */

/* Step 2's filter guard: every filter driver the user's configuration gives a non-empty clean or
   process command is required for step 2, so a filter that cannot run in the stage (a command given
   by a relative path is not found there) ends the line with git's own words instead of storing the
   unfiltered bytes.  A driver an attribute names and nobody configured, or whose command is empty
   (git's way to switch a filter off), is no filter for git and is left alone.  One `-c` per
   configured driver, whatever the number of listed paths, goes to the line's positional parameters
   as `-c filter.<driver>.required=true`.  A name with an `=` cannot be given to `-c` and is skipped. */
#define WS_COMMIT_FILTERS \
 "set --; " \
 WS_GIT_WORD " config --name-only --null --get-regexp '^filter[.].*[.](clean|process)$' | tr '\\0' '\\n' > \"$FD\"; " \
 "while IFS= read -r K; do " \
 "D=${K#filter.}; case \"$K\" in *.clean) D=${D%%.clean};; *) D=${D%%.process};; esac; " \
 "case \"$D\" in ''|*=*) continue;; esac; " \
 "V=$(" WS_GIT_WORD " config --get \"$K\"); [ -n \"$V\" ] || continue; " \
 "set -- \"$@\" -c \"filter.$D.required=true\"; " \
 "done < \"$FD\"; "

/* The commit line takes the user's index as git takes it (index.lock) and makes the new index in the room's
   out folder; it puts it in place (written into index.lock itself, the one file git names, then renamed) only
   once the branch has moved, as `git commit` does: a git or a shell that dies at any step before leaves the
   index as it was, never staged without a commit.  A git that died after it moved the branch has made the
   commit: HEAD says so, and the index goes on.  The copy keeps the index's own time (cp -p): git judges
   which entries are racily clean (same size, same clock tick as the index) by that time, and a copy dated
   now would let a file the user edited in the same tick read as unchanged. */
#define WS_COMMIT_FMT \
 "cd %s || exit 1; " \
 "SL=\"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_LIST_LEAF "\"; SG=\"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_GONE_LEAF "\"; " \
 "SM=\"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_MSG_LEAF "\"; " \
 "T=\"$" WS_ROOM_OUT_VAR "/T\"; M=\"$" WS_ROOM_OUT_VAR "/msg\"; INF=\"$" WS_ROOM_OUT_VAR "/info\"; " \
 "FD=\"$" WS_ROOM_OUT_VAR "/drivers\"; AO=\"$" WS_ROOM_OUT_VAR "/add.out\"; " \
 "if [ ! -s \"$SL\" ]; then echo 'nothing is listed'; exit 90; fi; " \
 "G=$(" WS_GIT_WORD " rev-parse --absolute-git-dir) || exit 1; " \
 "I=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path index) || exit 1; " \
 "W=$(" WS_GIT_WORD " rev-parse --show-toplevel) || exit 1; " \
 "O=%s; " \
 "export GIT_DIR=\"$G\" GIT_WORK_TREE=\"$" WS_ROOM_STAGE_VAR "/" WS_STAGE_TREE "\"; cd \"$GIT_WORK_TREE\" || exit 1; " \
 "if [ -n \"$O\" ]; then RT=\"$O\"; else RT=--empty; fi; " \
 "GIT_INDEX_FILE=\"$T\" " WS_GIT_WORD " read-tree $RT || exit 11; " \
 WS_COMMIT_FILTERS \
 "if ! GIT_INDEX_FILE=\"$T\" " WS_GIT_WORD " \"$@\" --literal-pathspecs add -f --pathspec-from-file=\"$SL\" " \
 "--pathspec-file-nul > \"$AO\" 2>&1; then " \
 "if [ $# -gt 0 ]; then printf 'the editor asked git to require your clean filters: '; fi; cat \"$AO\"; exit 12; fi; " \
 "TR=$(GIT_INDEX_FILE=\"$T\" " WS_GIT_WORD " write-tree) || exit 13; " \
 "if [ -n \"$O\" ]; then BT=$(" WS_GIT_WORD " rev-parse \"$O^{tree}\"); else BT=$(" WS_GIT_WORD " hash-object -t tree /dev/null); fi; " \
 "if [ \"$TR\" = \"$BT\" ]; then echo 'nothing to commit'; exit 91; fi; " \
 "C=$(" WS_GIT_WORD " config --get commit.cleanup); " \
 "case \"$C\" in verbatim) cat \"$SM\" > \"$M\";; " \
 "strip) " WS_GIT_WORD " stripspace -s < \"$SM\" > \"$M\";; " \
 "*) " WS_GIT_WORD " stripspace < \"$SM\" > \"$M\";; esac || exit 14; " \
 "[ -s \"$M\" ] || { echo 'the message is empty'; exit 15; }; " \
 "if [ -n \"$O\" ]; then PA=\"-p $O\"; else PA=; fi; " \
 "N=$(" WS_GIT_WORD " commit-tree %s \"$TR\" $PA -F \"$M\") || exit 16; " \
 "xargs -0 env GIT_INDEX_FILE=\"$T\" " WS_GIT_WORD " --literal-pathspecs ls-files -s -z -- < \"$SL\" > \"$INF\" || exit 18; " \
 "Z=$(printf %%s \"$N\" | tr 0-9a-f 0); " \
 "if [ -s \"$SG\" ]; then xargs -0 -n 1 printf '0 '\"$Z\"'\\t%%s\\0' < \"$SG\" " \
 ">> \"$INF\" || exit 18; fi; " \
 "IFS= read -r S < \"$M\"; if [ -n \"$O\" ]; then K=commit; else K='commit (initial)'; fi; " \
 "if ! ( set -C; : > \"$I.lock\" ) 2>/dev/null; then echo \"your index is locked: $I.lock exists. Another git is using it; if no git is running, remove that file and commit again.\"; exit 94; fi; " \
 "NX=\"$" WS_ROOM_OUT_VAR "/index.new\"; rm -f \"$NX\"; " \
 "if [ -e \"$I\" ]; then cp -p \"$I\" \"$NX\" || { echo 'your index could not be copied'; rm -f \"$I.lock\"; exit 93; }; fi; " \
 "%s" \
 "( cd \"$W\" && GIT_INDEX_FILE=\"$NX\" GIT_WORK_TREE=\"$W\" " WS_GIT_WORD " update-index -z --index-info < \"$INF\" ) || { rm -f \"$I.lock\"; exit 19; }; " \
 "%s" \
 "if ! " WS_GIT_WORD " update-ref -m \"$K: $S\" HEAD \"$N\" \"$O\"; then " \
 "H=$(" WS_GIT_WORD " rev-parse -q --verify HEAD); if [ \"$H\" != \"$N\" ]; then rm -f \"$I.lock\"; exit 20; fi; fi; " \
 "%s" \
 "if ! { cat \"$NX\" > \"$I.lock\" && mv \"$I.lock\" \"$I\"; }; then echo tree=$TR; echo commit=$N; rm -f \"$I.lock\"; exit " WS_COMMIT_EXIT_INDEX_LOST_LIT "; fi; " \
 "echo tree=$TR; echo commit=$N"

/* What the test seam runs inside the commit line: one more malformed entry for the index, a second
   commit made by "another git" at the branch, and a second git's entry in the index. */
#define WS_SEAM_INFO       "printf 'malformed\\n' >> \"$INF\"; "
#define WS_SEAM_MOVE_REF   "X=$(" WS_GIT_WORD " commit-tree \"$TR\" $PA -m other) && " WS_GIT_WORD " update-ref HEAD \"$X\"; "
#define WS_SEAM_OTHER_GIT  "B=$(echo x | " WS_GIT_WORD " hash-object -w --stdin) && " WS_GIT_WORD \
                           " update-index --add --cacheinfo 100644,$B,other-git.txt; "
#define WS_SEAM_WAIT       "read -r HX < \"$G/xwpe-test-held\"; "
#define WS_SEAM_ROOM       (WS_GIT_TEMPLATE_MAX)

/**
 * ws_commit_seam - The shell the commit line runs at a named point, when a test asked for a failure or a wait there.
 * @point: "info" (the index is held, and not written), "ref" (before the branch is moved) or "moved" (the branch has
 * moved, the index has not);
 * @buf/@sz: receive the words.
 * Return: @buf, "" when no test asked for them: a normal editor runs nothing extra.
 */
static const char *ws_commit_seam(const char *point, char *buf, size_t sz)
{
 const char *text = "";
 int at_info = strcmp(point, "info") == 0;
 int at_ref = strcmp(point, "ref") == 0;
 int at_moved = strcmp(point, "moved") == 0;

 if (at_info && wpe_test_fault_count(WPE_TEST_FAULT_COMMIT_WAIT_HELD) != 0) text = WS_SEAM_WAIT;
 else if (at_moved && wpe_test_fault_count(WPE_TEST_FAULT_COMMIT_WAIT_MOVED) != 0) text = WS_SEAM_WAIT;
 else if (at_info && wpe_test_fault_count(WPE_TEST_FAULT_COMMIT_FAIL_INFO) != 0) text = WS_SEAM_INFO;
 else if (at_ref && wpe_test_fault_count(WPE_TEST_FAULT_COMMIT_FAIL_REF) != 0) text = WS_SEAM_MOVE_REF;
 else if (at_ref && wpe_test_fault_count(WPE_TEST_FAULT_COMMIT_FAIL_REF_INDEX) != 0) text = WS_SEAM_MOVE_REF WS_SEAM_OTHER_GIT;
 if (ws_git_expand(buf, sz, text) != 0) buf[0] = '\0';
 return buf;
}

/** The what a commit line answered: the tree it made and the commit, and how it ended. */
typedef struct {
 int  status;
 int  index_lost;       /* the commit is made, but the index could not be replaced after it */
 char tree[WS_OBJECT_ID_ROOM];
 char commit[WS_OBJECT_ID_ROOM];
 char reason[600];
} WsCommitMade;

/**
 * ws_commit_build - Make the commit from the stage in one start, and move the branch to it.
 * @s: the stage, published; @w: the head the review saw; @made: receives the answer.
 * Return: 0 when the branch moved to the new commit, -1 when no commit was made.
 *
 * What the user gets: the commit holds the reviewed bytes, and the branch and the index either
 * both move or both stay as they were; the one case where something stays staged is said.
 */
static int ws_commit_build(WsStage *s, const WsCommitWhere *w, WsCommitMade *made)
{
 char q[WS_QUOTED_PATH_SIZE], qold[WS_OBJECT_ID_ROOM + 8], cmd[WS_GIT_TEMPLATE_MAX + 2 * WPE_PATH_SIZE], *out;
 char seam_info[WS_SEAM_ROOM], seam_ref[WS_SEAM_ROOM], seam_moved[WS_SEAM_ROOM];
 WsGitRoom use;
 int signing;

 memset(made, 0, sizeof *made);
 if (ws_quote_whole(q, sizeof q, ck_dir) != 0 || wpe_ai_shell_quote_whole(qold, sizeof qold, w->head) != 0) return -1;
 signing = ws_commit_signing(q);
 if (ws_git_fmt(cmd, sizeof cmd, WS_COMMIT_FMT, q, qold, signing == WPE_CONTAIN_SIGN_NONE ? "" : "-S",
                ws_commit_seam("info", seam_info, sizeof seam_info), ws_commit_seam("ref", seam_ref, sizeof seam_ref),
                ws_commit_seam("moved", seam_moved, sizeof seam_moved)) != WPE_FMT_OK)
  return -1;
 memset(&use, 0, sizeof use);
 use.held = &s->room;
 ws_identity_hand(ck_rdir, WS_IDENTITY_THIS_ONE);      /* after the last question to git: the next start takes it */
 out = ws_git_run_with(WS_GITQ_COMMIT, cmd, &made->status, WS_GIT_KIND_COMMIT, signing, &use);
 ws_output_reason(out, made->status, made->reason, sizeof made->reason);
 if (ws_git_reply_of_done(made->status) == WS_GIT_REFUSED)
  WPE_FMT_SHOWN(made->reason, "%s", ws_git_reply_words(WS_GIT_REFUSED));
 if (ws_git_last_silent) WPE_FMT_SHOWN(made->reason, "%s", ws_git_silent_words());
 made->index_lost = made->status == WS_COMMIT_EXIT_INDEX_LOST;
 if ((made->index_lost || ws_git_reply_of_done(made->status) == WS_GIT_YES) &&
     ws_line_value(out, "tree=", made->tree, sizeof made->tree) == 0 &&
     ws_line_value(out, "commit=", made->commit, sizeof made->commit) == 0) {
  free(out);
  return 0;
 }
 free(out);
 return -1;
}

/**
 * ws_say_start_notes - Say what the containment layer set aside about the start that just failed.
 * @f: any window of the editor.
 *
 * What the user gets: when the check of the index before the commit line was stopped or ran out of time, the
 * layer's sentence ("not started: the check of the index before the command did not answer in time") is in the
 * pane beside "not committed", and not carried to a later command's result.
 */
static void ws_say_start_notes(FENSTER *f)
{
 char *notes = wpe_contain_notes_take(), *line, *save = NULL;

 if (!notes) return;
 for (line = strtok_r(notes, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
  ws_say_notice(f, line);
 free(notes);
}

/**
 * ws_commit_say_failure - Say why the commit line made no commit, and what it left staged.
 * @f: any window of the editor; @made: the answer.
 *
 * The files of the hooks' changes the user applied are put back by the apply plan, which says so.
 */
static void ws_commit_say_failure(FENSTER *f, const WsCommitMade *made)
{
 if (made->status == WS_COMMIT_EXIT_NOTHING) {
  ws_say_notice(f, "[AI] nothing to commit: the listed files hold what HEAD holds.");
  return;
 }
 ws_say_start_notes(f);
 ws_say_commit_reason(f, made->reason);
}

/* The review's first key row: it says the review owns the keys, so the user
   who typed ahead sees why nothing they typed counted. */
#define WS_REVIEW_KEYS_FIRST_ROW "   answer the review first:"

/**
 * ws_say_commit_not_verified - Say that the new commit could not be checked, and why.
 * @f: any window of the editor; @reply: the reply of the question about where HEAD stands.
 *
 * What the user gets: when the sandbox that holds git could not be started, or git did not answer, after
 * the commit was made, the pane says that cause and that the commit was not checked, instead of blaming
 * a filter of the user's.
 */
static void ws_say_commit_not_verified(FENSTER *f, WsGitReply reply)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];

 WPE_FMT_SHOWN(line, "[AI] the commit was made but could not be checked: %s.", ws_git_reply_words(reply));
 ws_say_notice(f, line);
}

/**
 * ws_commit_verify - Say so when the commit is not the one the commit line made.
 * @f: any window of the editor; @made: what the line answered; @old: where HEAD stood before it.
 *
 * HEAD must be the commit, its tree the tree the line printed, and its one parent the old head.
 * A question that got no answer is said as that, never as other bytes.
 */
static void ws_commit_verify(FENSTER *f, const WsCommitMade *made, const WsCommitWhere *old)
{
 WsCommitWhere now;
 WsGitReply where = ws_commit_where(&now);

 if (where == WS_GIT_YES && strcmp(now.head, made->commit) == 0 && strcmp(now.tree, made->tree) == 0 &&
     strcmp(now.parent, old->head) == 0) {
  wpe_ai_trace("changeset commit verify same");
  return;
 }
 wpe_ai_trace("changeset commit verify differs");
 if (where == WS_GIT_REFUSED || where == WS_GIT_UNANSWERED)
  ws_say_commit_not_verified(f, where);
 else
  ws_say_notice(f, "[AI] the commit holds other bytes than the files the review listed (a filter of yours?)");
}

/**
 * ws_hook_say_outcomes - Say in Messages what became of each file the hooks changed.
 * @f: any window of the editor; @r: the run; @chosen: the files chosen; @applied: they were written.
 *
 * One line per file, `applied`, `not applied` or `cannot be applied: <why>`, so a sixty file change
 * is named whole in Messages and nothing of it is cut.
 */
static void ws_hook_say_outcomes(FENSTER *f, const WsHookRun *r, const int *chosen, int applied)
{
 char line[WPE_PATH_SIZE + 200];
 int i;

 for (i = 0; i < r->nch; i++) {
  const char *outcome = chosen[i] && applied ? "applied" : "not applied";

  if (r->ch[i].why_not) WPE_FMT_SHOWN(line, "%s: cannot be applied: %s", r->ch[i].rel, r->ch[i].why_not);
  else                  WPE_FMT_SHOWN(line, "%s: %s", r->ch[i].rel, outcome);
  ws_say_whole(f, line);
 }
}

/**
 * ws_commit_apply_steps - Write the files the user chose, all or none.
 * @f: any window of the editor; @r/@chosen: the run and the files chosen; @c/@n/@where: the rows and the head;
 * @plan: receives the way back for an accepted run; a refused run's completed plan is released here.
 * Return: 1 when the files are written, -1 when nothing is committed (whatever was written is put back).
 */
static int ws_commit_apply_steps(FENSTER *f, WsHookRun *r, const int *chosen, ws_change *c, int n,
                                 const WsCommitWhere *where, WsApplyPlan *plan)
{
 if (ws_apply_plan_make(f, plan, r, chosen, c, n, where) != 0) return -1;
 if (ws_apply_plan_write(f, plan) != 0) {
  if (r->refused) {
   if (ws_apply_plan_put_back(f, plan) != 0) ws_apply_plan_free(plan);
   else                                      ws_apply_plan_done(plan);
  } else {
   ws_apply_plan_end(f, plan, 0);
  }
  return -1;
 }
 if (r->refused) {
  ws_apply_plan_state(plan, WS_APPLY_STATE_DONE);
  ws_apply_hold(WS_APPLY_HOLD_DONE);
  ws_apply_plan_done(plan);
 }
 wpe_ai_trace("changeset commit applied hook changes n=%d", ws_hook_chosen_count(r, chosen));
 return 1;
}

/**
 * ws_commit_apply_chosen - Write the files the user chose, all or none, with Esc held off.
 * @f: any window of the editor; the rest as ws_commit_apply_steps.
 * Return: as ws_commit_apply_steps.
 *
 * What the user gets: once the user chose to apply the hooks' changes, a key cannot leave half of them
 * written: the box says Esc is held until this is done.  The time limit and the editor's end still end it,
 * and the plan's journal puts the files back.
 */
static int ws_commit_apply_chosen(FENSTER *f, WsHookRun *r, const int *chosen, ws_change *c, int n,
                                  const WsCommitWhere *where, WsApplyPlan *plan)
{
 WpeAiWaitScope scope;
 int rc;

 wpe_ai_wait_scope_enter(&scope, &ws_words_apply, WPE_AI_WAIT_HOLD_STOP);
 rc = ws_commit_apply_steps(f, r, chosen, c, n, where, plan);
 wpe_ai_wait_scope_leave(&scope);
 return rc;
}

/**
 * ws_commit_decide_asked - Ask the hooks' question and act on the answer.
 * @f: any window of the editor; @r: the run, its changes read; @c/@n/@where/@plan: as ws_commit_decide;
 * @chosen: room for one flag per change.
 * Return: as ws_commit_decide.
 */
static int ws_commit_decide_asked(FENSTER *f, WsHookRun *r, ws_change *c, int n, const WsCommitWhere *where,
                                  WsApplyPlan *plan, int *chosen)
{
 WsPresentMode mode;
 WsHookAnswer answer;
 char line[WPE_AI_REFUSAL_LINE_MAX];
 int rc;

 mode = WS_PRESENT_ACCEPTED;
 if (r->refused) {
  mode = WS_PRESENT_REFUSED;
  ws_say_hooks_refused_words(f, r);
 }
 answer = ws_hook_present(f, r, mode, chosen);
 if (answer == WS_ANSWER_NOTHING) {
  if (r->refused) ws_say_notice(f, WS_REFUSED_NOT_APPLIED);
  else            ws_say_notice(f, WS_NOT_COMMITTED_UNANSWERED);
  return -1;
 }
 if (answer == WS_ANSWER_COMMIT_WITHOUT) r->msg_chosen = 0;
 if (answer == WS_ANSWER_COMMIT_WITHOUT || ws_hook_chosen_count(r, chosen) == 0) {
  wpe_ai_trace("changeset commit without hook changes");
  ws_hook_say_outcomes(f, r, chosen, 0);
  if (r->refused) {
   ws_say_notice(f, WS_REFUSED_NOT_APPLIED);
   return -1;
  }
  return 0;
 }
 rc = ws_commit_apply_chosen(f, r, chosen, c, n, where, plan);
 if (rc > 0) {
  ws_hook_say_outcomes(f, r, chosen, 1);
  if (answer == WS_ANSWER_APPLY_ONLY) {
   WPE_FMT_SHOWN(line, WS_REFUSED_APPLIED, ws_hook_chosen_count(r, chosen));
   ws_say_notice(f, line);
  }
 }
 return rc;
}

/**
 * ws_commit_decide - Decide what the real commit is made from after the hooks' run.
 * @f: any window of the editor; @r: the hooks' run; @c/@n: the rows; @where: the head the
 * review saw; @plan: receives the apply plan when an accepted run's changes are applied.
 * Return: 1 when the user chose to apply the hooks' changes and they are written, 0 to commit the reviewed
 * bytes alone, -1 when nothing is committed.  A refused run always returns -1 after applying or declining;
 * its completed plan is already released, and a failed write is put back before this returns.
 */
static int ws_commit_decide(FENSTER *f, WsHookRun *r, ws_change *c, int n, const WsCommitWhere *where, WsApplyPlan *plan)
{
 int *chosen, rc;

 if (!r->changed && !r->msg_differs) {
  wpe_ai_trace("changeset commit check same");
  return 0;
 }
 wpe_ai_trace("changeset commit check differs");
 if (r->changed && (r->unread || r->nch == 0)) {
  wpe_ai_message("[AI] your hooks changed the commit: it differs from the files the review listed", f);
  wpe_ai_message(WS_COMMIT_DIFF_NONE, f);
  return 0;
 }
 chosen = calloc((size_t)(r->nch ? r->nch : 1), sizeof *chosen);
 if (!chosen) return -1;
 rc = ws_commit_decide_asked(f, r, c, n, where, plan, chosen);
 free(chosen);
 return rc;
}

/** ws_say_answers - A row of Messages that is all answers.  @letters: the letters among them, upper case. */
static void ws_say_answers(FENSTER *f, char *row, const char *letters)
{
 wpe_ai_message_answers(row, row + strspn(row, " "), letters, f);
}

/**
 * ws_say_file_question - The row that asks about one file.
 * @f: any window of the editor; @line: the row, whose last question mark is the editor's.
 *
 * What the user gets: the answers behind the name can be clicked.  The name is not the editor's: one that reads
 * like an answer is only a name.
 */
static void ws_say_file_question(FENSTER *f, char *line)
{
 const char *mark = strrchr(line, '?'), *answers = mark ? mark + 1 : line + strlen(line);

 answers += strspn(answers, " ");
 wpe_asktext_begin();
 wpe_ai_message_answers(line, answers, "YN", f);
}

/** ws_say_kept_file - The row about a file that r leaves alone, @line, which ends in WPE_CKREC_KEPT_ANSWER. */
static void ws_say_kept_file(FENSTER *f, char *line)
{
 size_t len = strlen(line), answer = strlen(WPE_CKREC_KEPT_ANSWER);

 wpe_asktext_begin();
 wpe_ai_message_answers(line, line + (len > answer ? len - answer : 0), "", f);
}

/**
 * ws_show_review_keys - Print the keys the changeset review answers to.
 * @f: any window of the editor.
 *
 * A first row says the review is waiting for its answer, then two Messages
 * rows, so each is whole in the 38-column Messages window the docked pane
 * leaves at 80 columns; one row of them was cut before the commit key.  In a
 * narrower one each answer has a row (wpe_ai_message_answers).  The
 * commit key is printed only in a git workspace, where it does something: a
 * key that does nothing is not offered.
 */
static void ws_show_review_keys(FENSTER *f)
{
 wpe_ai_message(WS_REVIEW_KEYS_FIRST_ROW, f);
 wpe_asktext_begin();
 ws_say_answers(f, "   a = keep all   r = REVERT all", "AR");
 if (ck_mode == WS_CK_GIT) ws_say_answers(f, "   f = file by file   c = commit", "FC");
 else                      ws_say_answers(f, "   f = file by file", "F");
 ws_say_answers(f, "   Esc = later", "");
}

/* What `c` came to: a commit, or no commit (the review is then shown again). */
#define WS_COMMIT_MADE      1
#define WS_COMMIT_NOT_MADE  0

/** The head the review saw, taken when its rows were built; `c` commits on that head or not at all. */
static WsCommitWhere ws_review_where;
static int ws_review_where_known;
static WsGitReply ws_review_where_reply;     /* what git answered when the review asked, kept to say why a head was never read */

/**
 * ws_commit_head_check - Is the branch where the review saw it, as far as git can say?
 * @f: any window of the editor; @where: receives the head now.
 * Return: 0 when HEAD is the one the review saw, -1 after saying why `c` makes no commit.
 *
 * What the user gets: a `c` that cannot ask git where the branch stands says whether the sandbox
 * that holds git would not start or git did not answer, and never says the branch moved when it
 * did not.  The words "your branch moved" come only when the head was read and is another one.
 */
static int ws_commit_head_check(FENSTER *f, WsCommitWhere *where)
{
 WsGitReply now = ws_commit_where(where);

 if (ws_git_reply_is_none(now)) {
  ws_stage_say_why(f, now == WS_GIT_REFUSED ? WS_STAGE_SANDBOX_REFUSED : WS_STAGE_GIT_UNANSWERED, "");
  if (now == WS_GIT_UNANSWERED) ws_say_start_notes(f);
  return -1;
 }
 if (!ws_review_where_known && ws_git_reply_is_none(ws_review_where_reply)) {
  ws_stage_say_why(f, ws_review_where_reply == WS_GIT_REFUSED ? WS_STAGE_SANDBOX_REFUSED : WS_STAGE_GIT_UNANSWERED, "");
  return -1;
 }
 if (!ws_review_where_known || strcmp(where->head, ws_review_where.head) != 0) {
  ws_stage_say_why(f, WS_STAGE_HEAD_MOVED, "");
  return -1;
 }
 return 0;
}

/**
 * ws_review_note_where - Ask git where the branch stands, as the review starts, and keep the answer.
 *
 * What the user gets: `c` commits on the head the review saw or not at all, and when that head could
 * not be read `c` says why (see ws_commit_head_check).  Asked before any row is shown.
 */
static void ws_review_note_where(void)
{
 ws_review_where_reply = ws_commit_where(&ws_review_where);
 ws_review_where_known = ws_review_where_reply == WS_GIT_YES;
}

/**
 * ws_commit_stage_make - Check what `c` needs and make the stage from the files as they are now.
 * @f: any window of the editor; @c/@n: the rows; @stage: receives the stage; @where: receives the head.
 * Return: 0 when the stage is made, -1 when `c` makes no commit (said in Messages and the pane).
 *
 * What the user gets: before any hook runs, `c` is refused, with the file named, when the branch
 * moved, the run changed how git stores files, or a listed file is no longer what the review showed.
 */
static int ws_commit_stage_make(FENSTER *f, ws_change *c, int n, WsStage *stage, WsCommitWhere *where)
{
 char bad[WPE_PATH_SIZE];
 WsStageWhy why;
 int i;

 if (ws_commit_head_check(f, where) != 0) return -1;
 if (wpe_contain_git_attrs_ignored()) {
  ws_say_commit_refused_attrs(f);
  return -1;
 }
 why = ws_stage_make(stage, where, c, n, bad, sizeof bad);
 if (why != WS_STAGE_OK) {
  ws_stage_say_why(f, why, bad);
  return -1;
 }
 ws_stage_say_left_out(f, stage);
 for (i = 0; i < stage->n; i++) if (!stage->e[i].left_out) return 0;
 ws_say_notice(f, "[AI] nothing is left to commit.");      /* git would only say where the branch stands */
 ws_stage_drop(stage);
 return -1;
}

/**
 * ws_commit_stage_open - Check what `c` needs and make the stage, as one family the user waits for.
 * @f: any window of the editor; @c/@n: the rows; @stage: receives the stage; @where: receives the head.
 * Return: 0 when the stage is made, -1 when `c` makes no commit (said in Messages and the pane).
 *
 * What the user gets: a slow git shows its box after a second and Esc stops the preparation, so nothing
 * is committed.  The box is gone before the hooks' question, so it never counts the user's thinking.
 */
static int ws_commit_stage_open(FENSTER *f, ws_change *c, int n, WsStage *stage, WsCommitWhere *where)
{
 WpeAiWaitScope scope;
 int rc;

 wpe_ai_wait_scope_enter(&scope, &ws_words_stage, 0);
 rc = ws_commit_stage_make(f, c, n, stage, where);
 if (wpe_ai_wait_scope_leave(&scope) != WPE_AI_WAIT_WHOLE && rc == 0) {
  ws_stage_drop(stage);                 /* stopped after the last git: nothing was committed */
  rc = -1;
 }
 return rc;
}

/**
 * ws_commit_finish_steps - The commit's last steps, after the user has decided: stage what was applied, publish the
 * message, build the commit, check it.
 * @f: any window of the editor; @stage/@where/@run/@msg/@chose/@plan: as ws_commit_from_stage.
 * Return: 1 when the commit was made.
 */
static int ws_commit_finish_steps(FENSTER *f, WsStage *stage, const WsCommitWhere *where, const WsHookRun *run,
                                  const char *msg, int chose, WsApplyPlan *plan)
{
 const char *said = run->msg_chosen && run->msg ? run->msg : msg;      /* the message the user took, never one they did not */
 WsCommitMade made;

 if (chose > 0 && ws_stage_take_applied(stage, plan) != 0) {
  ws_say_failed(f, "stage", "the hooks' changes", "they could not be copied");
  return 0;
 }
 if (ws_stage_publish(stage, said) != 0) {
  ws_say_failed(f, "stage", "the commit message", "it could not be written");
  return 0;
 }
 ws_commit_begun(stage, where->head, said);
 if (ws_commit_build(stage, where, &made) != 0) {
  ws_commit_not_begun();
  ws_commit_say_failure(f, &made);
  return 0;
 }
 ws_commit_verify(f, &made, where);
 if (made.index_lost)
  ws_say_notice(f, "[AI] committed, but your index could not be brought up to date: the commit is in your branch. Bring the index to it in your shell (the mixed reset).");
 wpe_ai_message("[AI] committed", f);
 ws_hook_touched_forget();
 ws_apply_hold(WS_APPLY_HOLD_PUBLISHED);
 return 1;
}

/**
 * ws_commit_finish_held - Make the commit and end the apply plan, with Esc held off.
 * @f: any window of the editor; the rest as ws_commit_finish_steps.
 * Return: 1 when the commit was made.
 *
 * What the user gets: from the moment the user has decided, a key cannot cut the commit line in the middle
 * (a ref may have moved) or the plan's end: the box says Esc is held until it is done.  The time limit and
 * the editor's end still end it, and the journal covers both.  The plan's files stay when the commit was
 * published, else they go back.
 */
static int ws_commit_finish_held(FENSTER *f, WsStage *stage, const WsCommitWhere *where, const WsHookRun *run,
                                 const char *msg, int chose, WsApplyPlan *plan)
{
 WpeAiWaitScope scope;
 int ok;

 wpe_ai_wait_scope_enter(&scope, &ws_words_finish, WPE_AI_WAIT_HOLD_STOP);
 ok = ws_commit_finish_steps(f, stage, where, run, msg, chose, plan);
 ws_apply_plan_end(f, plan, ok);
 wpe_ai_wait_scope_leave(&scope);
 return ok;
}

/** What ws_hooks_present found out. */
enum { WS_HOOKS_NONE, WS_HOOKS_THERE, WS_HOOKS_UNTOLD, WS_HOOKS_ASK_STOPPED };

static int ws_hooks_present(char **dir_out);
static int ws_run_changed_a_hook(ws_change *c, int n, const char *hooks);
static int ws_hooks_no_copy_say(FENSTER *f, ws_change *c, int n);

/** What the pane says when git did not say where the hooks are (stopped, or no answer): nothing is run. */
#define WS_HOOKS_UNKNOWN_REASON \
 "git did not say where your commit hooks are (it was stopped, or gave no answer), and this system cannot run hooks in a private copy.  Nothing was committed"

/** What the pane says when the review changed a hook and this system has no private copy to run it in. */
#define WS_HOOKS_NO_COPY_REASON \
 "the run changed a commit hook of your repository, and this system cannot run hooks in a private copy: it would run it on your own files.  Commit in your shell"
/** What the pane says when git did not say whether there is one. */
#define WS_HOOKS_UNTOLD_REASON \
 "git did not say whether your repository has a commit hook, and this system cannot run one in a private copy.  Commit in your shell"

/**
 * ws_hooks_no_copy_say - Where no private copy can be made, look for a hook and say why the commit is not made.
 * @f: any window of the editor.
 * @c/@n: the rows of the review.
 * Return: 1 when the commit must not be made (git did not say, he stopped the question, or the run changed a hook),
 * 0 when the repository has no hook and the commit may go on as it is, 2 when it has hooks that the run did not
 * change: the commit goes on with a question about them.
 */
static int ws_hooks_no_copy_say(FENSTER *f, ws_change *c, int n)
{
 char *hooks = NULL;
 int found = ws_hooks_present(&hooks);

 switch (found) {
 case WS_HOOKS_NONE: return 0;
 case WS_HOOKS_ASK_STOPPED:
  wpe_ai_message("[AI] commit stopped, nothing was committed", f);
  wpe_ai_pane_note(f, "commit stopped, nothing was committed");
  return 1;
 case WS_HOOKS_UNTOLD: ws_say_failed(f, "commit", "the changeset", WS_HOOKS_UNTOLD_REASON); return 1;
 default: break;
 }
 if (!hooks || ws_run_changed_a_hook(c, n, hooks)) {
  ws_say_failed(f, "commit", "the changeset", WS_HOOKS_NO_COPY_REASON);
  free(hooks);
  return 1;
 }
 free(hooks);
 return 2;
}

/**
 * ws_commit_from_stage - Run the hooks, ask about their changes, and make the commit from the stage.
 * @f: any window of the editor; @c/@n: the rows; @msg: the commit message; @stage/@where: the stage and the head.
 * Return: 1 when the commit was made, 0 when it was not.
 *
 * What the user gets: hooks that fail for want of the network or of a file of his home do not leave him stuck.
 * The box that shows their words offers to run them once more with both; the project is a copy in that run too,
 * what they changed is asked about as always, and the next commit starts closed again.
 */
static int ws_commit_from_stage(FENSTER *f, ws_change *c, int n, const char *msg, WsStage *stage, const WsCommitWhere *where)
{
 WsHookRun run;
 WsApplyPlan plan;
 int chose, ok = 0, own, failed;

 if (ws_hookcmt_settle_pending(f)) return 0;      /* what the hooks he stopped left comes first; none starts while one runs */
 ws_apply_plan_init(&plan);
 memset(&run, 0, sizeof run);
 if (ws_stage_publish(stage, msg) != 0) {          /* the hooks start from the stage: its lists and the message first */
  ws_say_failed(f, "stage", "the commit message", "it could not be written");
  goto end;
 }
 if (!wpe_contain_hooks_copy_held()) {
  /* No private copy to run them in: the hooks, the staging and the commit would be done on the user's own
     files and index.  A repository with no hook needs no copy; one with a hook is not committed to. */
  int hooks_way = ws_hooks_no_copy_say(f, c, n);

  if (hooks_way == 1) goto end;
  if (hooks_way == 2) {
   ws_commit_begun(stage, where->head, msg);
   ok = ws_commit_with_hooks(f, stage, where);     /* one question, then one commit with the hooks, on the real files */
   if (!ok) ws_commit_not_begun();
   ws_hook_run_free(&run);
   ws_apply_plan_end(f, &plan, 0);
   return ok;
  }
  ok = ws_commit_finish_held(f, stage, where, &run, msg, 0, &plan);
  ws_hook_run_free(&run);
  return ok;
 }
 for (own = 0; ; own = 1) {
  failed = ws_hook_run(f, c, n, stage, msg, own, &run) != 0 ||
           (run.refused && (!run.changed || run.unread || run.nch == 0));
  if (!failed)
   break;
  if (!ws_say_hooks_outcome(f, &run, own))
   goto end;
  wpe_ai_trace("changeset hooks again own=1");
  ws_hook_run_free(&run);
 }
 if (ws_say_text_block(f, run.said, WS_HOOK_SAID_LINES) == 0) wpe_ai_message("[AI] your hooks ran", f);
 chose = ws_commit_decide(f, &run, c, n, where, &plan);
 if (chose < 0 || run.refused) goto end;
 ok = ws_commit_finish_held(f, stage, where, &run, msg, chose, &plan);
 ws_hook_run_free(&run);
 return ok;
end:
 ws_apply_plan_end(f, &plan, 0);           /* no commit: the files go back (no plan is active before the decision, so no git runs) */
 ws_hook_run_free(&run);
 return 0;
}

/**
 * ws_commit_changeset - Commit the files the review listed, and nothing else.
 * @f: any window of the editor; @c/@n: the changeset on screen; @msg: the
 * commit message the user gave.
 * Return: WS_COMMIT_MADE, or WS_COMMIT_NOT_MADE for a `c` that made no commit
 * (the review is shown again).
 *
 * What the user gains: the commit `c` makes is the change the review just
 * listed, so an edit they made before the run stays where they left it,
 * unstaged or staged, and `git show` on the commit reads as one run's work.
 * The user's own hooks run first, in a private copy of the workspace and of
 * the git folder that is dropped afterwards, so nothing they write (the
 * index, refs, the stash, state files) reaches the real repository.  A hook
 * that refuses stops the commit, with its words in Messages.  When the hooks
 * changed files (a formatter) the diff is shown and the user applies the
 * changes to the project and commits them, or commits without them.  The
 * commit itself is then made on the real repository with hooks off: the
 * reviewed bytes, plus the changes the user applied.  Messages shows what
 * the hooks printed or "[AI] committed"; when a step was refused the pane
 * has said why and Messages says no commit was made.
 */
static int ws_commit_folder_silent(FENSTER *f);
static int ws_git_new_enough(FENSTER *f);
static char *ws_git_answer(const char *dir, const char *git_args, int user_files, size_t *len);
static int ws_commit_changeset(FENSTER *f, ws_change *c, int n, const char *msg)
{
 WsStage stage;
 WsCommitWhere where;
 int made = 0;

 wpe_ai_trace("changeset hooks run=1");
 if (!ws_commit_folder_silent(f) && ws_git_new_enough(f) && ws_commit_stage_open(f, c, n, &stage, &where) == 0) {
  made = ws_commit_from_stage(f, c, n, msg, &stage, &where);
  ws_stage_drop(&stage);
 }
 if (!made) {
  wpe_ai_message("[AI] not committed (the pane says why)", f);
  wpe_ai_trace("changeset not committed");
 }
 wpe_ai_trace("changeset commit end");
 return made ? WS_COMMIT_MADE : WS_COMMIT_NOT_MADE;
}

/**
 * ws_commit_folder_silent - Would git sleep in a dead mount of the repository over the commit?  Then it is said.
 * @f: any window of the editor.
 *
 * What the user gets: c with a network folder that has died names the folder before a hook or a git starts.
 */
static int ws_commit_folder_silent(FENSTER *f)
{
 char line[WPE_AI_REFUSAL_LINE_MAX + WPE_PATH_SIZE];

 if (!ws_git_would_sleep(WS_GITQ_COMMIT)) return 0;
 WPE_FMT_SHOWN(line, "[AI] not committed: %s.", ws_git_silent_words());
 ws_say_notice(f, line);
 return 1;
}

/* The git the commit needs: the commit line and the hooks' copy ask absolute paths of rev-parse (--path-format,
   git 2.31) and take their paths from files (--pathspec-from-file, git 2.25). */
#define WS_GIT_MAJOR_MIN   2
#define WS_GIT_MINOR_MIN   31
#define WS_GIT_VERSION_ROOM 48

static int ws_git_is_old = -1;            /* 1: older than 2.31; -1: git has not said its version yet */

/**
 * ws_git_version_note - Read git's answer to "--version" and keep whether it is older than 2.31.
 * @out: the answer, or NULL; @major/@minor: receive the version.
 * Return: 1 when the version was read.
 */
static int ws_git_version_note(const char *out, int *major, int *minor)
{
 if (!out || sscanf(out, "git version %d.%d", major, minor) != 2) return 0;
 ws_git_is_old = *major < WS_GIT_MAJOR_MIN || (*major == WS_GIT_MAJOR_MIN && *minor < WS_GIT_MINOR_MIN);
 return 1;
}

/**
 * ws_git_new_enough - Is the git that would commit one the commit line can use?  Says so when it is not.
 * @f: any window of the editor.
 * Return: 0 when git answered with a version older than 2.31, else 1 (an answer that cannot be read, or none,
 * is the commit's own failure to say).
 *
 * What the user gets: a git too old for the commit line is named, with its version and what to do, before the
 * hooks run or anything is staged: the changes are in the files, and the user commits them in a shell.
 */
static int ws_git_new_enough(FENSTER *f)
{
 char version[WS_GIT_VERSION_ROOM], line[WPE_AI_REFUSAL_LINE_MAX], *out, *end;
 size_t len;
 int major = 0, minor = 0;

 WpeAiWaitScope scope;

 if (!ck_dir[0]) return 1;
 wpe_ai_wait_scope_enter(&scope, &ws_words_git_version, 0);
 out = ws_git_answer(ck_dir, "--version", 0, &len);
 if (wpe_ai_wait_scope_leave(&scope) != WPE_AI_WAIT_WHOLE) {
  free(out);
  return 0;                     /* stopped by the user: nothing is committed */
 }
 if (!out) return 1;
 if (!ws_git_version_note(out, &major, &minor) || !ws_git_is_old) {
  free(out);
  return 1;
 }
 end = out + strlen("git version ");
 WPE_FMT_SHOWN(version, "%.*s", (int)strcspn(end, " \r\n"), end);
 free(out);
 WPE_FMT_SHOWN(line, "git %s is too old to commit from here (%d.%d is needed); your changes are in your files: commit them in your shell",
               version, WS_GIT_MAJOR_MIN, WS_GIT_MINOR_MIN);
 wpe_ai_trace("changeset git too old %s", version);
 wpe_ai_pane_error(f, line);
 return 0;
}

/**
 * ws_say_review_header - The first Messages line of a review.
 * @f: any window of the editor; @n: the rows; @unseen: the places not seen.
 */
static void ws_say_review_header(FENSTER *f, int n, int unseen)
{
 char line[WPE_CK_SENTENCE_MAX];
 wpe_ckrec_header(line, sizeof line, n, unseen);
 wpe_ai_message(line, f);
}

/* How much of a file the review reads to see whether it starts with "#!". */
#define WS_SHEBANG_LEN 2

/**
 * ws_file_run_facts - Is the file executable now, and does it start with "#!"?
 * @path: the file as the run left it; @exec/@shebang: receive 1 or 0.
 * Not through a link, and only a regular file is read.
 */
static void ws_file_run_facts(const char *path, int *exec, int *shebang)
{
 struct stat st;
 char head[WS_SHEBANG_LEN];
 int fd;
 *exec = 0; *shebang = 0;
 fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
 if (fd < 0) return;
 if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
  *exec = (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
  if (read(fd, head, sizeof head) == (ssize_t)sizeof head) *shebang = head[0] == '#' && head[1] == '!';
 }
 close(fd);
}

/* What git's own answers about what it reads and runs may hold at most: a
   config with more is not a config a person wrote. */
#define WS_GIT_FACTS_MAX 4000000L
/* The question to git about the user's own config files, asked outside any
   repository: GIT_DIR names a folder that is not one, so nothing local is read. */
#define WS_GIT_FACTS_USER_ARGS "config --list --show-origin -z --includes"
#define WS_GIT_FACTS_REPO_CONFIG "config --list --show-origin -z --includes"
#define WS_GIT_FACTS_REPO_HOOKS "rev-parse --path-format=absolute --git-path hooks " WPE_GITFACTS_STATE_PATHS
/* The same in words a git older than 2.31 knows: it answers relative to the folder it is asked in. */
#define WS_GIT_FACTS_REPO_HOOKS_OLD "rev-parse --git-path hooks " WPE_GITFACTS_STATE_PATHS
#define WS_GIT_FACTS_NO_REPO ".no-repository"
/* The line the review and the pane say when git's answer could not be had. */
#define WS_GIT_FACTS_FAILED "[AI] the files your git runs could not be listed: files git runs may be unmarked below"

static int ws_git_answer_refused;         /* the last ws_git_answer got git's own refusal, not an answer that was lost */
static int ws_git_answer_usage;           /* the last ws_git_answer asked in words this git does not have */
static WsGitReply ck_hash_unread;         /* defined with the record of hashes, below */
#define WS_GIT_EXIT_USAGE 129             /* git's status for words it does not know */

/**
 * ws_git_answer - Ask git a question and take its whole answer.
 * @dir: where it is asked ("" when @user_files); @git_args: the words after
 * "git"; @user_files: 1 for the question about the user's own files, asked
 * outside any repository; @len: receives the answer's length.
 * Return: the malloc'd answer, or NULL when git failed, was late or said more than a config holds.
 *
 * The answer goes through a file of its own in the start's room, like
 * every answer of the checkpoint's git: a captured text is cut short.  The
 * question has a time limit (a config can include a pipe that never answers),
 * and its failure is the caller's to say.
 */
static char *ws_git_answer(const char *dir, const char *git_args, int user_files, size_t *len)
{
 char qd[WS_QUOTED_PATH_SIZE], cmd[WS_TWO_PATHS_COMMAND_SIZE + WPE_PATH_SIZE], *out;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(WS_READ_WHAT, WS_GIT_FACTS_MAX);
 WsGitRoom use;
 WsRoomAnswer ans;
 int status = 0, framed;

 *len = 0;
 ws_git_answer_refused = 0;
 if (user_files)
  framed = ws_git_fmt(cmd, sizeof cmd, "cd \"$" WS_ROOM_OUT_VAR "\" && GIT_DIR=\"$" WS_ROOM_OUT_VAR "/" WS_GIT_FACTS_NO_REPO
                      "\" GIT_CEILING_DIRECTORIES=/ " WS_GIT_HOST_WORD " %s > " WS_OUT_ANSWER " 2>/dev/null", git_args) == WPE_FMT_OK;
 else
  framed = ws_quote_whole(qd, sizeof qd, dir) == 0 &&
           ws_git_fmt(cmd, sizeof cmd, "cd %s && " WS_GIT_WORD " %s > " WS_OUT_ANSWER " 2>/dev/null", qd, git_args) == WPE_FMT_OK;
 if (!framed) return NULL;
 ws_git_answer_use(&use, &ans, &ask);
 out = ws_git_run_with(WS_GITQ_FACTS, cmd, &status, user_files ? WS_GIT_KIND_FACTS_USER : WS_GIT_KIND_FACTS_REPO, WPE_CONTAIN_SIGN_NONE, &use);
 free(out);
 ws_git_answer_refused = ws_git_said_fatal(status);
 ws_git_answer_usage = status == WS_GIT_EXIT_USAGE;
 if (ws_git_reply_of_done(status) != WS_GIT_YES) {
  ws_hash_keep_unread(ws_git_reply_of_done(status));
  free(ans.text);
  return NULL;
 }
 *len = ans.len;
 return ans.text;
}

/**
 * ws_hooks_answer_is_path - Is this git's answer to the question where the hooks are a path?
 * @answer: the answer, or NULL.
 * Return: 1 when it starts with "/", else 0.
 *
 * The question asks for an absolute path.  An empty answer, or the word an older git prints back because it does not
 * know the flag, is no answer: taking it for "no hooks" would pass the user's hook over without a word.
 */
static int ws_hooks_answer_is_path(const char *answer)
{
 return answer && answer[0] == '/';
}

/** The hooks a `git commit` runs (reference-transaction and post-index-change run at every commit). */
static const char *const ws_commit_hook_names[] = { "pre-commit", "prepare-commit-msg", "commit-msg", "post-commit",
                                                    "reference-transaction", "post-index-change" };

/**
 * ws_hooks_present - Does the repository hold a hook that its commit runs?
 * Return: WS_HOOKS_THERE when one is there (or its folder's name is too long to look in), WS_HOOKS_NONE when none is,
 * WS_HOOKS_ASK_STOPPED when he stopped the question to git with Esc, WS_HOOKS_UNTOLD when git gave no answer.
 *
 * What the user gets: where the hooks cannot run in a private copy, a repository with none is committed to
 * as it is, and one with a hook is not committed to by the editor, which would run it on his own files.  An Esc in
 * the question stops the commit and says so; git that does not answer is said as that, never as a hook that is there.
 */
static int ws_hooks_present(char **dir_out)
{
 WpeAiWaitScope scope;
 size_t len, i;
 char *dir, path[WPE_PATH_SIZE];
 int found = 0, outcome;

 if (dir_out) *dir_out = NULL;
 wpe_ai_wait_scope_enter(&scope, &ws_words_stage, 0);      /* a git is waited for inside a scope, as every wait is */
 dir = ws_git_answer(ck_dir, WS_GIT_FACTS_REPO_HOOKS, 0, &len);
 outcome = wpe_ai_wait_scope_leave(&scope);
 if (outcome == WPE_AI_WAIT_STOPPED) {         /* Esc is his answer, also when git's came in the same moment */
  free(dir);
  return WS_HOOKS_ASK_STOPPED;
 }
 if (!dir) return WS_HOOKS_UNTOLD;
 dir[strcspn(dir, "\n")] = '\0';
 if (!ws_hooks_answer_is_path(dir)) {
  free(dir);
  return WS_HOOKS_UNTOLD;
 }
 for (i = 0; i < sizeof ws_commit_hook_names / sizeof ws_commit_hook_names[0] && !found; i++)
  found = WPE_FMT_WHOLE(path, "%s/%s", dir, ws_commit_hook_names[i]) != WPE_FMT_OK || access(path, X_OK) == 0;
 if (dir_out) *dir_out = dir;
 else free(dir);
 return found ? WS_HOOKS_THERE : WS_HOOKS_NONE;
}

/**
 * ws_run_changed_a_hook - Is a file of the review a file in the folder the hooks are run from?
 * @c/@n: the rows; @hooks: that folder, absolute.
 * Return: 1 when one is, which a question about the hooks alone must not run.
 *
 * What the user gets: a hook the assistant wrote or changed is code the assistant chose to run at his
 * commit; "run my hooks" does not cover it.
 */
static int ws_run_changed_a_hook(ws_change *c, int n, const char *hooks)
{
 const char *last = strrchr(hooks, '/');
 size_t len = strlen(hooks), above = last && strcmp(last + 1, "_") == 0 ? (size_t)(last - hooks) : 0;
 int i;

 /* husky 9 runs the hooks from `.husky/_`, whose files call the ones one level above: both folders count */
 for (i = 0; i < n; i++) {
  if (!c[i].path) continue;
  if (strncmp(c[i].path, hooks, len) == 0 && c[i].path[len] == '/') return 1;
  if (above && strncmp(c[i].path, hooks, above) == 0 && c[i].path[above] == '/') return 1;
 }
 return 0;
}

/* The questions the watch asks about an index it cannot read itself (a split
   index, a SHA-256 repository).  The listing runs as the facts form (the git
   folder read-only), a clearing as the commit form (git's data writable, the
   work tree read-only) over an empty work tree.  `update-index` honours only
   the first of two --no-... flags of one call, so each flag has its call; all
   three go in one shell line, which is one run of the commit form (a second
   run would find the lease still held by the first's end).  The last flag is
   one an older git may not know, so its refusal is no failure. */
#define WS_MARKS_LIST_ARGS   "--git-dir=%s ls-files -v -f -z"
#define WS_MARKS_EMPTY_TREE  "empty"        /* the empty work tree: a folder of the start's `in/` */
#define WS_MARKS_PATHS_LEAF  "paths"        /* the NUL-separated paths: a file of the start's `in/` */
#define WS_IN_MARKS_EMPTY    "\"$" WS_ROOM_IN_VAR "/" WS_MARKS_EMPTY_TREE "\""
#define WS_IN_MARKS_PATHS    "\"$" WS_ROOM_IN_VAR "/" WS_MARKS_PATHS_LEAF "\""
#define WS_MARKS_CLEAR_FMT \
 "cd %s && export GIT_DIR=%s GIT_WORK_TREE=" WS_IN_MARKS_EMPTY " && " \
 WS_GIT_WORD " update-index --no-assume-unchanged -z --stdin < " WS_IN_MARKS_PATHS " 2>&1 && " \
 WS_GIT_WORD " update-index --no-skip-worktree -z --stdin < " WS_IN_MARKS_PATHS " 2>&1 && " \
 "{ " WS_GIT_WORD " update-index --no-fsmonitor-valid -z --stdin < " WS_IN_MARKS_PATHS " 2>&1 || true; }"

/**
 * ws_marks_parent - The folder a git folder's work tree is: the one that holds its ".git".
 * @gitdir: the git folder; @out/@sz: the folder.  Return: 0, or -1 when it does not fit.
 */
static int ws_marks_parent(const char *gitdir, char *out, size_t sz)
{
 char *slash;

 if (wpe_path_copy(out, sz, gitdir) != 0) return -1;
 slash = strrchr(out, '/');
 if (slash && slash != out) *slash = '\0';
 else if (slash) slash[1] = '\0';
 return 0;
}

/**
 * ws_marks_list - Ask git for the marks of the index of a git folder.
 * @gitdir: the git folder; @out/@outlen: receive git's whole answer.
 * Return: 0 when git answered, -1 when not.
 *
 * What the user gets: the marks of a split index or a SHA-256 repository are
 * read by the git that wrote them, in the read form, never by guessing.
 */
static int ws_marks_list(const char *gitdir, char **out, size_t *outlen)
{
 char parent[WPE_PATH_SIZE], q[WS_QUOTED_PATH_SIZE], args[WS_QUOTED_PATH_SIZE + 64];

 if (ws_marks_parent(gitdir, parent, sizeof parent) != 0 || ws_quote_whole(q, sizeof q, gitdir) != 0 ||
     WPE_FMT_WHOLE(args, WS_MARKS_LIST_ARGS, q) != WPE_FMT_OK)
  return -1;
 *out = ws_git_answer(parent, args, 0, outlen);
 return *out ? 0 : -1;
}

/**
 * ws_marks_clear - Clear the marks of a list of paths with the editor's git, one flag per git call.
 * @gitdir: the git folder; @paths/@len: the paths, NUL-separated.
 * Return: 0 when git accepted, -1 when not.
 *
 * What the user gets: a mark the command added to the index is taken out by
 * git itself, which writes every index format, with the work tree empty so
 * no file is read, and no filter or hook runs.  The paths go to git through a
 * file of the start's room, never a shell.
 */
static int ws_marks_clear(const char *gitdir, const char *paths, size_t len)
{
 static const char *const folders[] = { WS_MARKS_EMPTY_TREE, NULL };
 char parent[WPE_PATH_SIZE], qp[WS_QUOTED_PATH_SIZE], qg[WS_QUOTED_PATH_SIZE];
 char cmd[WS_TWO_PATHS_COMMAND_SIZE + WPE_PATH_SIZE], *out;
 WsRoomInput input = { WS_MARKS_PATHS_LEAF, paths, len };
 WsGitRoom use;
 int status = 1, ok;

 ok = ws_marks_parent(gitdir, parent, sizeof parent) == 0 && ws_quote_whole(qp, sizeof qp, parent) == 0 &&
      ws_quote_whole(qg, sizeof qg, gitdir) == 0 &&
      ws_git_fmt(cmd, sizeof cmd, WS_MARKS_CLEAR_FMT, qp, qg) == WPE_FMT_OK;
 if (ok) {
  memset(&use, 0, sizeof use);
  use.in = &input;
  use.nin = 1;
  use.in_folders = folders;
  out = ws_git_run_with(WS_GITQ_MARKS, cmd, &status, WS_GIT_KIND_COMMIT, WPE_CONTAIN_SIGN_NONE, &use);
  free(out);
 }
 return ok && ws_git_reply_of_done(status) == WS_GIT_YES ? 0 : -1;
}

/**
 * ws_marks_run - The watch's one way to ask the editor's git about an index.
 * @op, @gitdir, @paths, @len, @out, @outlen: see WpeGitIndexFn in we_gitwatch.h.
 *
 * Each question is traced, so a test and a user can tell an index git read
 * from one the editor's own reader walked (which is never traced).  A listing that got no answer because
 * Esc, the limit or the editor's end cut the check it belongs to is WPE_GITINDEX_CUT: the check is kept for
 * the next start, so the watch does not say the index "could not be read" as if the check had run and failed.
 */
static int ws_marks_run(int op, const char *gitdir, const char *paths, size_t len, char **out, size_t *outlen)
{
 int rc;

 wpe_ai_trace("gitwatch index by git op=%d dir=%s", op, gitdir);
 if (op != WPE_GITINDEX_LIST) return ws_marks_clear(gitdir, paths, len);
 rc = ws_marks_list(gitdir, out, outlen);
 if (rc != 0 && wpe_ai_wait_scope_over()) return WPE_GITINDEX_CUT;
 return rc;
}

/** What git said once about the user's own config files, for every repository asked after it. */
typedef struct {
 char             *text;
 size_t            len;
 int               refused;
 WpeGitFactsBefore before;   /* those files, as they were before the question */
} WsUserAnswer;

/* How often git is asked again when a config changed under the question.  After the last, what it runs is not known. */
#define WS_FACTS_ASKS 3

/** ws_user_answer_free - Give back what git said about the user's own files. */
static void ws_user_answer_free(WsUserAnswer *user)
{
 free(user->text);
 wpe_gitfacts_before_free(&user->before);
 memset(user, 0, sizeof *user);
}

/**
 * ws_git_path_of - Ask git what a path word of a config stands for.
 * @key: the made-up setting the word is handed over in; @word: "%(prefix)/" or "~name/".
 * Return: the malloc'd path with no slash at its end, "" when git refuses the question, NULL when it gave no
 * answer (late, stopped, or not startable).
 */
static char *ws_git_path_of(const char *key, const char *word)
{
 char set[WPE_PATH_SIZE], quoted[WS_QUOTED_PATH_SIZE], args[WS_QUOTED_PATH_SIZE + WPE_PATH_SIZE], *out;
 WsGitReply unread = ck_hash_unread;
 size_t n;

 if (WPE_FMT_WHOLE(set, "%s=%s", key, word) != WPE_FMT_OK || ws_quote_whole(quoted, sizeof quoted, set) != 0 ||
     WPE_FMT_WHOLE(args, "-c %s config --type=path --get %s", quoted, key) != WPE_FMT_OK)
  return NULL;
 out = ws_git_answer("", args, 1, &n);
 if (!out) {
  if (!ws_git_answer_refused && !ws_git_answer_usage) return NULL;
  ck_hash_unread = unread;                       /* "there is none" is an answer: nothing was left unread */
  return strdup("");
 }
 for (n = strcspn(out, "\r\n"); n > 1 && out[n - 1] == '/'; n--) {}
 out[n] = '\0';
 return out;
}

/* The names of one question to git share one limit: what they have taken of it, whether it ran out, and whether
   git gave no answer about one. */
static long ws_homes_spent_ms;
static int ws_homes_late, ws_homes_unanswered;

/* A question given up because git failed, its wait whole: beside the wait's outcomes, which are not negative. */
#define WS_GIVEN_UP_UNANSWERED (-1)

/** ws_homes_round_begin - A new question to git begins: its names have the whole limit. */
static void ws_homes_round_begin(void)
{
 ws_homes_spent_ms = 0;
 ws_homes_late = ws_homes_unanswered = 0;
}

/** ws_homes_round_how - How a question ended, @how by its wait: late, too, when its names used up the limit, and
 *  unanswered when git said nothing about one. */
static int ws_homes_round_how(int how)
{
 if (how != WPE_AI_WAIT_WHOLE) return how;
 if (ws_homes_late) return WPE_AI_WAIT_LATE;
 return ws_homes_unanswered ? WS_GIVEN_UP_UNANSWERED : how;
}

/**
 * ws_git_home_learn - Ask git for the home of "~@name" and keep what it says.
 * Return: 0, or -1 with no answer, or with no time left for the question's names: a slow user database costs
 * the limit once, not once for each name.
 */
static int ws_git_home_learn(const char *name)
{
 char word[WPE_PATH_SIZE], *home;
 long began;

 if (ws_homes_spent_ms >= WPE_AI_FACTS_TIMEOUT_S * WS_MS_PER_SECOND) ws_homes_late = 1;
 if (ws_homes_late) return -1;
 began = ws_now_ms();
 home = WPE_FMT_WHOLE(word, "~%s/", name) == WPE_FMT_OK ? ws_git_path_of("xwpe.home", word) : NULL;
 ws_homes_spent_ms += ws_now_ms() - began;
 if (!home) {
  ws_homes_unanswered = 1;
  return -1;
 }
 wpe_gitfacts_home_set(name, home[0] == '/' ? home : "");
 free(home);
 return 0;
}

/**
 * ws_git_paths_learn - Ask git for what a listing's path words stand for, when it has not said: where it is
 * installed ("%(prefix)/"), and whose home a "~name" is.
 * @listing: git's listing of a config, or NULL.
 *
 * What the user gets: a hooks folder or an include written so is asked about like any other, and a slow user
 * database makes him wait in git's box, which Esc stops, once for each name.  A config with no such path costs
 * no start of git.
 */
static void ws_git_paths_learn(const char *listing, size_t len)
{
 char name[WPE_PATH_SIZE], *prefix;

 if (!listing) return;
 while (wpe_gitfacts_needs_home(listing, len, name, sizeof name))
  if (ws_git_home_learn(name) != 0) return;
 if (!wpe_gitfacts_needs_prefix(listing, len)) return;
 prefix = ws_git_path_of("xwpe.prefix", "%(prefix)/");
 if (!prefix) return;
 wpe_gitfacts_prefix_set(prefix[0] == '/' ? prefix : "");
 free(prefix);
}

/** ws_facts_give_user_files - Read the listing of the user's own files into @facts; @dir: as ws_facts_take_user_files. */
static void ws_facts_give_user_files(WpeGitFacts *facts, const WsUserAnswer *user, const char *dir)
{
 ws_git_paths_learn(user->text, user->len);
 if (user->refused) wpe_gitfacts_refuse(facts);
 else if (!user->text || wpe_gitfacts_take_config(facts, user->text, user->len, dir) != 0 ||
          wpe_gitfacts_user_files_done(facts) != 0)
  wpe_gitfacts_fail(facts);
}

/**
 * ws_user_ask_until_still - Ask git about the user's own files until they stood still while it was asked.
 * @user: receives the answer, and the files as they were before it; without its text when they never did.
 *
 * What the user gets: a config he saves in this very moment is read whole, before or after his change.
 */
static void ws_user_ask_until_still(WsUserAnswer *user, const char *dir)
{
 WpeGitFacts got;
 int asks, still = 0;

 memset(user, 0, sizeof *user);
 wpe_gitfacts_init(&got);
 for (asks = 0; !still && asks < WS_FACTS_ASKS && !wpe_ai_wait_scope_over(); asks++) {
  ws_user_answer_free(user);
  wpe_gitfacts_before_user(&user->before);
  wpe_gitfacts_before_answer(&user->before, &got);        /* what the answer before this one named */
  user->text = ws_git_answer("", WS_GIT_FACTS_USER_ARGS, 1, &user->len);
  user->refused = ws_git_answer_refused;
  wpe_gitfacts_free(&got);
  ws_facts_give_user_files(&got, user, dir);
  if (got.failed && !got.refused) break;                  /* no answer: asking again is the next write's */
  still = wpe_gitfacts_stood_still(&got, &user->before, NULL);
 }
 wpe_gitfacts_free(&got);
 if (still) return;
 wpe_ai_trace("gitfacts of the user's own files: no answer that stood still");
 free(user->text);
 user->text = NULL;
 user->refused = 0;
}

/**
 * ws_facts_take_user_files - Ask git which of the user's own config files it reads.
 * @facts: receives their places; @dir: the workspace a relative origin is read against;
 * @user: receives the answer itself, the caller's to free.
 *
 * Asked first, outside any repository and with the editor's own GIT_CONFIG_*
 * variables, so the files ~/.gitconfig, the config folder's file, the system
 * file and everything they include are known.  The files are then shown
 * read-only to the question asked inside each repository: the sandbox's own
 * empty home hides them from it otherwise.
 */
static void ws_facts_take_user_files(WpeGitFacts *facts, const char *dir, WsUserAnswer *user)
{
 size_t i, n = 0;
 const char **files;

 ws_homes_round_begin();                       /* every question to git starts here */
 ws_user_ask_until_still(user, dir);
 ws_facts_give_user_files(facts, user, dir);
 if (!user->text) return;
 files = calloc(facts->n + 1, sizeof *files);
 if (!files) { wpe_gitfacts_fail(facts); return; }
 for (i = 0; i < facts->n; i++)
  if (wpe_gitfacts_read_file(facts, i)) files[n++] = wpe_gitfacts_read_file(facts, i);   /* an include for some folders only, too */
 wpe_contain_facts_files_set(files, n);
 free(files);
}

/**
 * ws_git_hooks_words - The words that ask this git where the hooks of a repository are.
 * @dir: a folder git can be asked in.
 *
 * What the user gets: with a git older than 2.31 the editor still learns the folder, and asks before a write there.
 * The version is asked once; a git that gave none is taken for a current one and asked again the next time.
 */
static const char *ws_git_hooks_words(const char *dir)
{
 size_t len;
 int major, minor;
 char *out;

 if (ws_git_is_old < 0) {
  out = ws_git_answer(dir, "--version", 0, &len);
  (void)ws_git_version_note(out, &major, &minor);
  free(out);
 }
 return ws_git_is_old > 0 ? WS_GIT_FACTS_REPO_HOOKS_OLD : WS_GIT_FACTS_REPO_HOOKS;
}

/** Listings of included files, one after another. */
typedef struct {
 char  *text;
 size_t len;
} WsListings;

/** A file the sandbox hides unless it is shown, and what git listed of it. */
typedef struct {
 char      *name;     /* as the include writes it: what the names inside it are read against */
 WsListings listing;
} WsHidden;

/** What the included files of one repository gave: those followed on a branch or remote only, and the hidden ones. */
typedef struct {
 WsListings later;
 WsHidden  *hidden;
 size_t     nhidden;
} WsIncluded;

/** ws_listings_add - Put one listing behind the others.  Return: 0, or -1 out of memory. */
static int ws_listings_add(WsListings *all, const char *text, size_t len)
{
 char *grown;

 if (!len) return 0;
 grown = realloc(all->text, all->len + len);
 if (!grown) return -1;
 memcpy(grown + all->len, text, len);
 all->text = grown;
 all->len += len;
 return 0;
}

/**
 * ws_included_is_hidden - Does the sandbox of a question about a repository hide this included file?
 * @top: its work tree.  Return: 1 for a file outside it that is not one of the user's own config files.
 */
static int ws_included_is_hidden(const char *top, const char *file)
{
 char real[WPE_PATH_SIZE];

 if (wpe_contain_facts_file_shown(file)) return 0;
 if (wpe_path_resolve(file, real, sizeof real) != WPE_PATH_RESOLVED) return 1;
 return !wpe_path_lies_in(top, real);
}

/** ws_included_for_later - Is @file one that git follows on some branch or remote only? */
static int ws_included_for_later(const WpeGitFacts *found, const char *file)
{
 size_t i;

 for (i = 0; i < found->nbranch; i++)
  if (strcmp(found->branch[i], file) == 0) return 1;
 return 0;
}

/** ws_included_is_nothing - Is the include the empty device, which gives no values? */
static int ws_included_is_nothing(const struct stat *st)
{
 struct stat null;

 return S_ISCHR(st->st_mode) && stat("/dev/null", &null) == 0 && null.st_rdev == st->st_rdev;
}

/**
 * ws_included_text - Ask git to list one file.
 * @file: the name it is asked by; @follow: "--includes" or "--no-includes"; @len: receives the length.
 * Return: the malloc'd listing, or NULL (ws_git_answer_refused then says whether git could not read it).
 */
static char *ws_included_text(const char *dir, const char *file, const char *follow, size_t *len)
{
 char quoted[WS_QUOTED_PATH_SIZE], words[WS_QUOTED_PATH_SIZE + sizeof "config --file  " WS_GIT_FACTS_REPO_CONFIG];

 ws_git_answer_refused = 0;
 if (ws_quote_whole(quoted, sizeof quoted, file) != 0 ||
     WPE_FMT_WHOLE(words, "config --file %s --list --show-origin -z %s", quoted, follow) != WPE_FMT_OK)
  return NULL;
 return ws_git_answer(dir, words, 0, len);
}

/**
 * ws_included_ask - Ask git for the values of one file that counts on another branch or remote.
 * @found: takes them, so that the files they name can be asked about too; @all: receives the listing.
 * Return: 0, or -1 when they could not be had.  A file that is not there has none, nor has the empty device.
 * One that is not a regular file is not known.  Git's own "I cannot read this" is not held against the
 * repository: on that branch git would stop before it runs a hook.
 */
static int ws_included_ask(const char *dir, const char *top, const char *file, WpeGitFacts *found, WsListings *all)
{
 struct stat st;
 char *text;
 size_t len;
 int ok;

 if (stat(file, &st) != 0) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
 if (!S_ISREG(st.st_mode)) return ws_included_is_nothing(&st) ? 0 : -1;
 text = ws_included_text(dir, file, "--includes", &len);
 if (!text) return ws_git_answer_refused ? 0 : -1;
 ws_git_paths_learn(text, len);
 ok = ws_listings_add(all, text, len) == 0 && wpe_gitfacts_take_branch_config(found, text, len, top) == 0;
 free(text);
 return ok ? 0 : -1;
}

/** ws_included_same - Are two names one file that reads the names inside it from one folder? */
static int ws_included_same(const char *a, const char *b)
{
 char fa[WPE_PATH_SIZE], fb[WPE_PATH_SIZE], da[WPE_PATH_SIZE], db[WPE_PATH_SIZE];

 if (wpe_path_copy(da, sizeof da, a) != 0 || wpe_path_copy(db, sizeof db, b) != 0 || !realpath(a, fa) ||
     !realpath(b, fb) || strcmp(fa, fb) != 0)
  return 0;
 return realpath(dirname(da), fa) && realpath(dirname(db), fb) && strcmp(fa, fb) == 0;
}

/** ws_included_keep - Make room for one more hidden file.  Return: it, with its name, or NULL out of memory. */
static WsHidden *ws_included_keep(WsIncluded *all, const char *name)
{
 WsHidden *grown = realloc(all->hidden, (all->nhidden + 1) * sizeof *grown);

 if (!grown) return NULL;
 all->hidden = grown;
 memset(&grown[all->nhidden], 0, sizeof *grown);
 grown[all->nhidden].name = strdup(name);
 return grown[all->nhidden].name ? &grown[all->nhidden++] : NULL;
}

/**
 * ws_included_show - Show git one file its sandbox hides, read-only and alone, and ask for its values.
 * @file: the name the include writes; git is asked by where it leads, which is what the sandbox is shown;
 * @found: takes the hooks folder and the includes; @all: receives the listing.
 * Return: 0, or -1 when they could not be had.  A file that is not there has none, nor has the empty device, and
 * one asked already is not asked again.  One that is not a regular file or cannot be read is not known.
 */
static int ws_included_show(const char *dir, const char *top, const char *file, WpeGitFacts *found, WsIncluded *all)
{
 char real[WPE_PATH_SIZE];
 struct stat st;
 WsHidden *kept;
 char *text;
 size_t len, i;
 int ok;

 if (stat(file, &st) != 0) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
 if (!S_ISREG(st.st_mode)) return ws_included_is_nothing(&st) ? 0 : -1;
 for (i = 0; i < all->nhidden; i++)
  if (ws_included_same(all->hidden[i].name, file)) return 0;
 kept = realpath(file, real) ? ws_included_keep(all, file) : NULL;
 if (!kept) return -1;
 wpe_contain_facts_file_also(real);
 text = ws_included_text(dir, real, "--no-includes", &len);
 wpe_contain_facts_file_also(NULL);
 if (!text) return -1;
 ws_git_paths_learn(text, len);
 ok = ws_listings_add(&kept->listing, text, len) == 0 &&
      wpe_gitfacts_take_hidden_config(found, text, len, top, file) == 0;
 free(text);
 return ok ? 0 : -1;
}

/** ws_included_free - Release the listings. */
static void ws_included_free(WsIncluded *all)
{
 size_t i;

 for (i = 0; i < all->nhidden; i++) {
  free(all->hidden[i].name);
  free(all->hidden[i].listing.text);
 }
 free(all->hidden);
 free(all->later.text);
}

/** ws_included_take - Put the listings into the facts.  Return: 0, or -1 out of memory. */
static int ws_included_take(WpeGitFacts *f, const WsIncluded *all, const char *top)
{
 size_t i;

 if (wpe_gitfacts_take_branch_config(f, all->later.text, all->later.len, top) != 0) return -1;
 for (i = 0; i < all->nhidden; i++)
  if (wpe_gitfacts_take_hidden_config(f, all->hidden[i].listing.text, all->hidden[i].listing.len, top,
                                      all->hidden[i].name) != 0)
   return -1;
 return 0;
}

/**
 * ws_included_listings - The values of the included files git's listing of a repository left out.
 * @config/@len: that listing; @all: receives theirs, free both texts.
 * Return: 0, or -1 when one could not be had.
 *
 * What the user gets: a hooks folder named by a file for another branch or remote, or by a file outside the
 * workspace that the project includes, is asked about.  A repository with neither costs no start of git.  From a
 * file outside only the hooks folder is taken, and the files it includes are looked at the same way; their
 * number has the bound of the includes.
 */
static int ws_included_listings(const char *dir, const char *top, const char *config, size_t len, WsIncluded *all)
{
 WpeGitFacts seen, outside;
 size_t i;
 int ok;

 ws_git_paths_learn(config, len);
 wpe_gitfacts_init(&seen);
 wpe_gitfacts_init(&outside);
 ok = wpe_gitfacts_take_config(&seen, config, len, top) == 0;
 for (i = 0; ok && i < seen.nincluded; i++)
  if (ws_included_is_hidden(top, seen.included[i]))
   ok = ws_included_show(dir, top, seen.included[i], &outside, all) == 0;
  else if (ws_included_for_later(&seen, seen.included[i]))
   ok = ws_included_ask(dir, top, seen.included[i], &seen, &all->later) == 0;
 for (i = 0; ok && i < outside.nincluded; i++)     /* what a hidden file includes, git has not followed either */
  ok = ws_included_show(dir, top, outside.included[i], &outside, all) == 0;
 ok = ok && !seen.failed && !outside.failed;
 wpe_gitfacts_free(&seen);
 wpe_gitfacts_free(&outside);
 return ok ? 0 : -1;
}

/**
 * ws_facts_take_answers - Put what git said of one repository into the facts.
 * @facts/@own: as ws_facts_take_repository; @hooks/@config: the two answers, NULL for one that could not be had.
 */
static void ws_facts_take_answers(WpeGitFacts *facts, WpeGitFacts *own, const char *dir, const char *top,
                                  const char *hooks, const char *config, size_t len)
{
 WpeGitFacts *into[2] = { facts, own };
 WsIncluded more = { { NULL, 0 }, NULL, 0 };
 int i, whole = hooks && config && ws_included_listings(dir, top, config, len, &more) == 0;

 for (i = 0; i < 2 && into[i]; i++)
  if (!hooks || !config || wpe_gitfacts_take_hooks(into[i], hooks, dir) != 0 ||
      wpe_gitfacts_take_config(into[i], config, len, top) != 0 || ws_included_take(into[i], &more, top) != 0 ||
      !whole)
   wpe_gitfacts_fail(into[i]);
 ws_included_free(&more);
}

/**
 * ws_facts_take_repository - Ask git, inside one repository, where its hooks
 * are and what its config says.
 * @facts: receives the places; @own: facts of this repository alone that receive them too, or NULL;
 * @dir: where git is asked (an outer repository
 * is asked from the workspace: the sandbox shows nothing above it); @top: the
 * work tree a relative path of the answer is read against.
 */
static void ws_facts_take_repository(WpeGitFacts *facts, WpeGitFacts *own, const char *dir, const char *top)
{
 WpeGitFacts *into[2] = { facts, own };
 size_t len, unused, i;
 const char *words = ws_git_hooks_words(dir);
 char *config, *hooks = ws_git_answer(dir, words, 0, &unused);
 int refused = ws_git_answer_refused;

 config = ws_git_answer(dir, WS_GIT_FACTS_REPO_CONFIG, 0, &len);
 refused = refused && ws_git_answer_refused;
 if (!refused)
  ws_facts_take_answers(facts, own, dir, top, hooks, config, len);
 for (i = 0; refused && i < 2 && into[i]; i++)
  wpe_gitfacts_refuse(into[i]);
 free(hooks);
 free(config);
}

/** One repository whose git is asked what it reads and runs. */
typedef struct {
 const char *dir;      /* where git is asked */
 const char *top;      /* the work tree a relative path of the answer is read against */
 const char *gitdir;   /* its git folder and the shared one, as the scan found them, or NULL */
 const char *common;
 WpeGitFactsBefore before;   /* its files as they were before the question (ws_facts_each's) */
} WsFactsPlace;

/** What git answered for one of them; its text may hold NUL bytes. */
typedef struct {
 const char *hooks;    /* the folder of its hooks */
 const char *config;   /* its config listing */
 size_t      len;
} WsFactsAnswer;

/** Takes the answer of place @i (NULL: ask for it alone).  Return: 0 to go on, else no more are wanted. */
typedef int (*WsFactsEach)(void *data, const WsFactsPlace *place, const WsFactsAnswer *answer);

/* Both questions of many repositories in one start.  An answer gets its name when it is whole: of a start that
   was cut, each is there or is not, and no text has to say it (a project's config may end in any byte). */
#define WS_FACTS_LINE \
 "O=\"$" WS_ROOM_OUT_VAR "\"; f() { (cd \"$2\" && " \
 WS_GIT_WORD " %s >\"$O/$1.hooks\" 2>/dev/null && " \
 WS_GIT_WORD " " WS_GIT_FACTS_REPO_CONFIG " >\"$O/$1.config\" 2>/dev/null) || return 0; " \
 "{ printf f && cat \"$O/$1.hooks\" && printf '\\0' && cat \"$O/$1.config\"; } >\"$O/$1.part\" && " \
 "mv \"$O/$1.part\" \"$O/$1\" || exit 3; }" WS_BATCH_RUN
#define WS_FACTS_PART_FMT "looking at project %d of %d"

/** ws_facts_before - Note the files of a repository before git is asked about it.  @last: the answer that was not kept, or NULL. */
static void ws_facts_before(WsFactsPlace *place, const WpeGitFacts *last)
{
 wpe_gitfacts_before_free(&place->before);
 wpe_gitfacts_before_repository(&place->before, place->top, place->gitdir, place->common);
 if (last) wpe_gitfacts_before_answer(&place->before, last);
}

/**
 * ws_facts_batch - Ask about the next places in one start.  @got: what git was done with, also when the start was cut.
 *
 * What the user gets: only one project alone that takes too long counts as a git that hangs.  A start with several,
 * or with none, that takes too long was asked too much for the machine of now, and does not end what waits for it.
 * Return: as ws_git_batch.
 */
static WsGitReply ws_facts_batch(const WsFactsPlace *place, int n, WsBatchTexts *got)
{
 const char *dir[WS_BATCH_FILES];
 char cmd[WS_GIT_COMMAND_SIZE(1)];
 WsGitReply reply;
 int i;

 for (i = 0; i < n; i++) dir[i] = place[i].dir;
 if (ws_git_fmt(cmd, sizeof cmd, WS_FACTS_LINE, ws_git_hooks_words(dir[0])) != WPE_FMT_OK) return WS_GIT_UNANSWERED;
 wpe_ai_wait_late_ends(n == 1);
 reply = ws_git_batch(WS_GITQ_FACTS, cmd, WS_GIT_KIND_FACTS_REPO, dir, n, got, 1);
 wpe_ai_wait_late_ends(1);
 return reply;
}

/** ws_facts_split - Find the two answers in what the batch gave for a place.  Return: 1, or 0 when it gave none. */
static int ws_facts_split(const WsBatchTexts *got, int i, WsFactsAnswer *a)
{
 const char *text = got->text[i], *nul = text ? memchr(text, '\0', got->len[i]) : NULL;

 if (!nul || got->what[i] != WS_BATCH_FACTS) return 0;
 a->hooks = text;
 a->config = nul + 1;
 a->len = got->len[i] - (size_t)(nul + 1 - text);
 return 1;
}

/** ws_facts_done - How many of the @k places of a start that was cut git was done with: up to the last answer. */
static int ws_facts_done(const WsBatchTexts *got, int k)
{
 WsFactsAnswer a;

 while (k > 0 && !ws_facts_split(got, k - 1, &a)) k--;
 return k;
}

/**
 * ws_facts_each - Ask git what it reads and runs in each of these repositories: the one place that asks many.
 * @place/@n: the repositories; @each/@data: takes the answers, one by one, in their order.
 *
 * What the user gets: a folder with a hundred projects below it is looked at in a few starts of git and not in
 * two hundred, and a long look says which project it is at.  One that gave no answer beside the others is
 * asked alone, so a project with a broken config costs the others nothing.  The first is asked by itself, and
 * the time each start took says how many the next one asks (we_ai_pace.c): a git that is slow with every project
 * is asked about fewer and does not run into the limit that ends a git that hangs, and a machine that is slow to
 * start git at all is asked about many.  A start of several that runs into it all the same is asked again in
 * smaller ones, from the first project git was not done with.
 */
static void ws_facts_each(WsFactsPlace *place, int n, WsFactsEach each, void *data)
{
 WsBatchTexts got;
 WsFactsAnswer a;
 char part[48];
 int from, i, k, over, next = 1, stop = 0;
 long took;
 const long limit = WPE_AI_FACTS_TIMEOUT_S * WS_MS_PER_SECOND;
 WsGitReply reply;
 WpePace pace;

 wpe_pace_begin(&pace, limit, WS_BATCH_FILES);
 if (n > 1) (void)ws_git_hooks_words(place[0].dir);        /* not part of the time the first start takes */
 for (from = 0; !stop && from < n; from += over) {
  k = n - from < next ? n - from : next;
  if (n > WS_BATCH_FILES) {
   WPE_FMT_SHOWN(part, WS_FACTS_PART_FMT, from + 1, n);
   wpe_ai_wait_part(part);
  }
  memset(&got, 0, sizeof got);
  for (i = from; i < from + k; i++) ws_facts_before(&place[i], NULL);
  took = ws_now_ms();
  reply = n > 1 ? ws_facts_batch(place + from, k, &got) : WS_GIT_UNANSWERED;
  took = ws_now_ms() - took;
  next = wpe_pace_next(&pace, k, took);
  over = reply == WS_GIT_UNANSWERED && k > 1 && took >= limit &&!wpe_ai_wait_scope_over() ? ws_facts_done(&got, k) : k;
  if (n > 1) wpe_ai_trace("gitfacts start from=%d asked=%d of=%d ms=%ld next=%d over=%d", from, k, n, took, next, over);
  for (i = 0; !stop && i < over; i++) stop = each(data, &place[from + i], ws_facts_split(&got, i, &a) ? &a : NULL);
  for (i = from; i < from + k; i++) wpe_gitfacts_before_free(&place[i].before);
  ws_batch_free(&got);
 }
 wpe_ai_wait_part(NULL);
}

/**
 * ws_facts_take_answer - Put what git said of one repository into the facts; ask for it alone when a batch had no answer.
 * @facts/@own: as ws_facts_take_repository.
 */
static void ws_facts_take_answer(WpeGitFacts *facts, WpeGitFacts *own, const WsFactsPlace *place, const WsFactsAnswer *a)
{
 if (!a) {
  ws_facts_take_repository(facts, own, place->dir, place->top);
  return;
 }
 ws_facts_take_answers(facts, own, place->dir, place->top, a->hooks, a->config, a->len);
}

/**
 * ws_facts_places - The repositories of a scan whose git is asked.
 * @s: the scan; @root: the workspace; @below: 1 for the ones below it only; @n: receives how many.
 * Return: the malloc'd list (its texts are the scan's), or NULL out of memory.
 */
static WsFactsPlace *ws_facts_places(const WpeGitScan *s, const char *root, int below, int *n)
{
 WsFactsPlace *place = calloc(s->n + 1, sizeof *place);
 size_t i;

 *n = 0;
 for (i = 0; place && i < s->n; i++) {
  const WpeGitEntry *e = &s->v[i];

  if (e->kind == WPE_GIT_LINK || e->kind == WPE_GIT_BARE || !e->top[0]) continue;
  if (below && strcmp(e->top, root) == 0) continue;
  place[*n].dir = e->outside && !below ? root : e->top;     /* the sandbox shows nothing above the workspace */
  place[*n].gitdir = e->gitdir;
  place[*n].common = e->common;
  place[(*n)++].top = e->top;
 }
 return place;
}

/** ws_user_files_stand - Are the user's own files still as they were when git was asked about them?  If not, asking a project again helps nobody. */
static int ws_user_files_stand(const WsUserAnswer *user)
{
 WpeGitFacts all;

 wpe_gitfacts_init(&all);
 wpe_gitfacts_refuse(&all);           /* names no file of its own: every noted one is looked at */
 return wpe_gitfacts_stood_still(&all, &user->before, NULL);
}

/**
 * ws_facts_keep - Keep a repository's answer for the writes of the run, asking again when a config changed under the question.
 * @facts: the facts of many it was put into, or NULL; what a second question says goes there too, and they are
 * marked failed when no answer stood still; @own: its own, taken over when it is kept; @place: the repository;
 * @user: what git said about the user's own files.
 * Return: the kept answer, or NULL (@own is the caller's then).
 */
static const WpeGitFacts *ws_facts_keep(WpeGitFacts *facts, WpeGitFacts *own, const WsFactsPlace *place, const WsUserAnswer *user)
{
 const WpeGitFacts *kept = wpe_gitfacts_cache_put(place->top, own, &user->before, &place->before);
 WsFactsPlace again = *place;
 int asks;

 for (asks = 1; !kept && own->moved && asks < WS_FACTS_ASKS && !wpe_ai_wait_scope_over() && ws_user_files_stand(user); asks++) {
  memset(&again.before, 0, sizeof again.before);
  ws_facts_before(&again, own);
  wpe_gitfacts_free(own);
  ws_facts_give_user_files(own, user, place->top);
  ws_facts_take_repository(own, facts, place->dir, place->top);
  kept = wpe_gitfacts_cache_put(place->top, own, &user->before, &again.before);
  wpe_gitfacts_before_free(&again.before);
  wpe_ai_trace("gitfacts asked again: a config changed or was new kept=%d dir=%s", kept != NULL, place->top);
 }
 if (!kept && own->moved && facts) wpe_gitfacts_fail(facts);
 return kept;
}

/** The repository whose question to git was stopped (Esc, the tool limit, the editor's end) in this task: git is not asked about it again until the next task begins (wpe_ai_task_begins).  A task has one workspace, so one is enough. */
static char ws_facts_given_up[WPE_PATH_SIZE];
static int ws_facts_give_up_how;              /* how that question ended, until the pane said so; WPE_AI_WAIT_WHOLE once said */

/* What the pane says once when a write's question to git was given up; %s is the workspace. */
#define WS_FACTS_UNANSWERED_FMT "[agent] git gave no answer about what it reads and runs in %s: every write there asks you until this task ends."
#define WS_FACTS_STOPPED_FMT "[agent] the question to git about what it reads and runs in %s was stopped: every write there asks you until this task ends."
#define WS_FACTS_LATE_FMT    "[agent] the question to git about what it reads and runs in %s ran out of time: every write there asks you until this task ends."

/** ws_facts_give_up - Remember that the question to git about @rroot was given up; @how: the wait's outcome, or WS_GIVEN_UP_UNANSWERED. */
static void ws_facts_give_up(const char *rroot, int how)
{
 WPE_FMT_SHOWN(ws_facts_given_up, "%s", rroot);
 ws_facts_give_up_how = how;
}

/** ws_facts_is_given_up - Was the question to git about @rroot, or about a folder that holds it or that it holds, ended in this task? */
static int ws_facts_is_given_up(const char *rroot)
{
 return ws_facts_given_up[0] && (strcmp(ws_facts_given_up, rroot) == 0 || wpe_path_lies_in(ws_facts_given_up, rroot) ||
                                 wpe_path_lies_in(rroot, ws_facts_given_up));
}

/**
 * ws_facts_say_given_up - Say, once, that the writes of this task are asked about because git's answer was given up.
 * @f: the window whose pane shows it.
 *
 * What the user gets: after Esc (or the limit, or a git that failed) in the box "checking what git reads and runs", the write boxes
 * that follow mark every file of the workspace as one that may run code; this line says that it is because
 * git was not asked, and for how long, instead of leaving the mark to read as git's own answer.  Nothing is
 * said while the editor leaves.
 */
static void ws_facts_say_given_up(FENSTER *f)
{
 char line[WPE_PATH_SIZE + 160];
 int how = ws_facts_give_up_how, said;

 if (how == WPE_AI_WAIT_WHOLE || !ws_facts_given_up[0]) return;
 ws_facts_give_up_how = WPE_AI_WAIT_WHOLE;
 if (!f || wpe_end_requested()) return;
 if (how == WPE_AI_WAIT_LATE) said = WPE_FMT_SHOWN(line, WS_FACTS_LATE_FMT, ws_facts_given_up);
 else if (how == WS_GIVEN_UP_UNANSWERED) said = WPE_FMT_SHOWN(line, WS_FACTS_UNANSWERED_FMT, ws_facts_given_up);
 else said = WPE_FMT_SHOWN(line, WS_FACTS_STOPPED_FMT, ws_facts_given_up);
 if (said != WPE_FMT_OK) return;
 wpe_ai_pane_error(f, line);
}

/* Whether the look for the workspace's repositories stopped at its bound, and the pane said so in this task. */
enum { WS_PARTIAL_NO, WS_PARTIAL_TO_SAY, WS_PARTIAL_SAID };
static int ws_projects_partial;
#define WS_PARTIAL_LINE "[agent] this workspace holds more folders or git repositories than the editor looks at, or a folder of another disk or of the network: a write to a hooks folder that a project there shares is not asked about."

/** ws_projects_say_partial - Say, once a task, that not every repository of the workspace was looked at.  @f: the window whose pane shows it. */
static void ws_projects_say_partial(FENSTER *f)
{
 if (ws_projects_partial != WS_PARTIAL_TO_SAY || !f || wpe_end_requested()) return;
 ws_projects_partial = WS_PARTIAL_SAID;
 wpe_ai_pane_error(f, WS_PARTIAL_LINE);
}

/** wpe_ai_task_begins - See we_ai.h. */
void wpe_ai_task_begins(void)
{
 WPE_FMT_SHOWN(ws_facts_given_up, "%s", "");
 ws_projects_partial = WS_PARTIAL_NO;
 ws_projects_forget();
 ws_facts_give_up_how = WPE_AI_WAIT_WHOLE;
 wpe_gitfacts_homes_new_task();
}

/**
 * ws_facts_ask_for_write - Ask git what it reads and runs in a repository, for the write the edit tool is about to make.
 * @rroot: the resolved workspace.
 * Return: the facts, kept for the next write, or NULL when git could not be asked (a git that failed, Esc, the
 * tool limit, the editor's end): nothing is kept then.
 *
 * What the user gets: the questions are one family: when git is slow a box says it is checking what git reads
 * and Esc stops it; the write then asks the user, as it does for any repository git cannot describe.
 */
static const WpeGitFacts *ws_facts_ask_for_write(const char *rroot)
{
 WpeAiWaitScope scope;
 WpeGitFacts f;
 const WpeGitFacts *kept;
 WsUserAnswer user;
 WsFactsPlace place = { rroot, rroot, NULL, NULL, { { NULL, 0, 0 } } };
 int how;

 wpe_ai_wait_scope_enter(&scope, &ws_words_write_facts, 0);
 wpe_gitfacts_init(&f);
 ws_facts_take_user_files(&f, rroot, &user);
 ws_facts_before(&place, NULL);
 ws_facts_take_repository(&f, NULL, rroot, rroot);
 kept = ws_facts_keep(NULL, &f, &place, &user);
 wpe_gitfacts_before_free(&place.before);
 ws_user_answer_free(&user);
 wpe_contain_facts_files_set(NULL, 0);
 how = ws_homes_round_how(wpe_ai_wait_scope_leave(&scope));
 if (how != WPE_AI_WAIT_WHOLE) {
  ws_facts_give_up(rroot, how);
  kept = NULL;
 }
 if (!kept) {
  wpe_ai_trace("gitfacts for the edit tool: git could not be asked");
  wpe_gitfacts_free(&f);
  return NULL;
 }
 wpe_ai_trace("gitfacts for the edit tool places=%d files=%d", (int)kept->n, (int)kept->nfiles);
 return kept;
}

/**
 * ws_homes_ask_again - Before a write is judged, ask git for the "~name" homes not known to be current: those it
 * had none of, and those not asked yet in this task.
 * @root: the workspace.
 *
 * What the user gets: a user database that comes back in the middle of a task, or that gives another home in a
 * later one, does not let a write into a hooks folder behind such a name through unasked.  A config with no such
 * name costs nothing; a name costs a start of git at the task's first question, one without a home at each write.
 * Esc, the limit, or a git that gives no answer leaves every write of the task asking.
 */
static void ws_homes_ask_again(const char *root)
{
 char rroot[WPE_PATH_RESOLVED_MAX], name[WPE_PATH_SIZE];
 WpeAiWaitScope scope;
 size_t at = 0;
 int how;

 if (!wpe_gitfacts_next_home_to_ask(&at, name, sizeof name) ||
     wpe_path_resolve(root, rroot, sizeof rroot) != WPE_PATH_RESOLVED || ws_facts_is_given_up(rroot))
  return;
 ws_homes_round_begin();
 wpe_ai_wait_scope_enter(&scope, &ws_words_write_facts, 0);
 while (ws_git_home_learn(name) == 0 && wpe_gitfacts_next_home_to_ask(&at, name, sizeof name)) {}
 how = ws_homes_round_how(wpe_ai_wait_scope_leave(&scope));
 if (how != WPE_AI_WAIT_WHOLE) ws_facts_give_up(rroot, how);
}

/**
 * ws_ask_git_about_write - What git says about a write the edit tool is about to make.
 * @rroot: the resolved workspace; @rpath: the resolved file.
 *
 * What the user gets: the edit tool asks before it writes a hook that git
 * runs, wherever git finds it (a hooks folder core.hooksPath moved, set in the
 * repository's config, in the user's own, or in an include), and before it
 * writes a config file git reads or a script a value names.  The answer is
 * git's own, kept while the config files it came from are untouched, so the
 * question costs a sandboxed run once and again only after a config changed.
 * When git cannot answer, the caller asks the user.  A question the user stopped with Esc (or that ran out
 * of time) is not put again for any write of the same task, wherever the judge is called from: one Esc ends
 * the task's questions to git about that repository, and the next task asks again.
 * Return: 1 git runs or reads the file, 0 it does not, -1 git could not be asked.
 */
static int ws_ask_git_about_write(const char *rroot, const char *rpath)
{
 const WpeGitFacts *kept = wpe_gitfacts_cache_get(rroot);

 if (!kept && ws_facts_is_given_up(rroot)) return -1;
 if (!kept) {
  kept = ws_facts_ask_for_write(rroot);
  if (!kept) return -1;
 }
 if (kept->held) return -1;                    /* git cannot read the repository now: every write in it asks */
 return wpe_gitfacts_mark(kept, rpath) != NULL;
}

/* ---- what git runs or reads anywhere in the workspace ----------------------------------

   A project's hooks folder, a script its config names and a config it includes can lie outside the project, and
   his own ~/.gitconfig can name a place in the workspace.  Every repository the scan finds is asked once, its answer
   is kept with the others (we_gitfacts.h), and a write is looked up in all of them.  The list of repositories holds
   until a command ran: only a command, or a hosted engine at work, makes one. */

/* The key the answer about the user's own files is kept under: no repository has it. */
#define WS_PROJECTS_USER ""

typedef enum {
 WS_PROJECT_KNOWN,     /* git's answer is kept, or is asked for at the next write */
 WS_PROJECT_REFUSED,   /* git never could read it: it runs nothing there, for the user neither */
 WS_PROJECT_UNHEARD    /* the answer was lost (a limit, a sandbox that did not start): what git runs there is not known */
} WsProjectState;
typedef struct {
 char          *dir;                 /* where git is asked */
 char          *gitdir, *common;     /* its git folder and the shared one, or NULL */
 WsProjectState state;               /* what came of it */
} WsProject;
static struct {
 char root[WPE_PATH_SIZE];                                  /* the workspace the list is of; "": none was made */
 unsigned commands;                                         /* the commands watched when it was made */
 WsProject *v;
 size_t n;
} ws_projects;

/** ws_projects_forget - Drop the list of repositories: the next write looks for them again. */
static void ws_projects_forget(void)
{
 size_t i;

 for (i = 0; i < ws_projects.n; i++) {
  free(ws_projects.v[i].dir);
  free(ws_projects.v[i].gitdir);
  free(ws_projects.v[i].common);
 }
 free(ws_projects.v);
 memset(&ws_projects, 0, sizeof ws_projects);
}

/** ws_projects_add - Put a repository at the end of the list, which has room for it.  Return: 1, or 0 out of memory. */
static int ws_projects_add(const char *dir, const char *gitdir, const char *common)
{
 WsProject *p = &ws_projects.v[ws_projects.n];

 p->dir = ws_strdup(dir);
 if (!p->dir) return 0;
 p->gitdir = ws_strdup(gitdir);       /* without them git is asked twice, no more */
 p->common = ws_strdup(common);
 ws_projects.n++;
 return 1;
}

/**
 * ws_projects_find - Have the list of the workspace's repositories, looking for them when a command ran since.
 * @rroot: the resolved workspace.  Return: 0, or -1 when the look could not be made.
 *
 * The first of the list is the user's own files, which name places whether there is a repository or not.
 */
static int ws_projects_find(const char *rroot)
{
 WpeGitScan s;
 size_t i;
 int running, whole;
 unsigned commands = wpe_gitwatch_commands(&running);

 if (!running && ws_projects.n && ws_projects.commands == commands && strcmp(ws_projects.root, rroot) == 0) return 0;
 ws_projects_forget();
 whole = wpe_git_scan(rroot, &s) == 0 && wpe_path_copy(ws_projects.root, sizeof ws_projects.root, rroot) == 0 &&
         (ws_projects.v = calloc(s.n + 1, sizeof *ws_projects.v)) != NULL && ws_projects_add(WS_PROJECTS_USER, "", "");
 for (i = 0; whole && i < s.n; i++)
  whole = ws_projects_add(s.v[i].top[0] ? s.v[i].top : s.v[i].gitdir, s.v[i].gitdir, s.v[i].common);
 if (s.partial && ws_projects_partial != WS_PARTIAL_SAID) ws_projects_partial = WS_PARTIAL_TO_SAY;
 wpe_git_scan_free(&s);
 ws_projects.commands = commands;
 if (whole) return 0;
 ws_projects_forget();
 return -1;
}

/**
 * ws_projects_keep - Keep what git said of one repository of the list.
 * @p: the repository, or the user's own files; @f: the facts, taken over here; @place: where it was asked, NULL
 * for the user's own files; @user: what git said about those.
 *
 * A repository git cannot read (a broken config) keeps the last answer it gave.  One that never gave any is not
 * asked about again until a command ran, and a write inside it asks the user by the project's own rule.  An
 * answer that was lost is no "nothing there": every write of the workspace asks until a command ran.
 */
static void ws_projects_keep(WsProject *p, WpeGitFacts *f, const WsFactsPlace *place, const WsUserAnswer *user)
{
 int kept = place ? ws_facts_keep(NULL, f, place, user) != NULL
                  : wpe_gitfacts_cache_put(p->dir, f, &user->before, NULL) != NULL;

 if (kept) return;
 if (f->moved) f->refused = 0;        /* what git refused was not there any more: nobody knows */
 p->state = f->refused ? WS_PROJECT_REFUSED : WS_PROJECT_UNHEARD;
 wpe_ai_trace("gitfacts of a repository %s dir=%s", f->refused ? "refused" : "lost", p->dir);
 wpe_gitfacts_free(f);
}

/** The repositories a write has to ask about: @project[i] is the one of @place[i]. */
typedef struct {
 const WsUserAnswer *user;
 WsFactsPlace       *place;
 WsProject         **project;
 int                 n;
} WsProjectsAsk;

/** ws_projects_take - Keep what git said of one of them (WsFactsEach; @data: a WsProjectsAsk).  Return: 1 to ask no more, the wait was stopped. */
static int ws_projects_take(void *data, const WsFactsPlace *place, const WsFactsAnswer *answer)
{
 const WsProjectsAsk *ask = data;
 WpeGitFacts f;

 if (wpe_ai_wait_scope_over()) return 1;
 wpe_gitfacts_init(&f);
 ws_facts_give_user_files(&f, ask->user, place->top);
 ws_facts_take_answer(&f, NULL, place, answer);
 ws_projects_keep(ask->project[place - ask->place], &f, place, ask->user);
 return 0;
}

/** ws_projects_stale - Find the ones whose answer is not kept, or whose config changed.  Return: 0, or -1 out of memory. */
static int ws_projects_stale(WsProjectsAsk *ask)
{
 size_t i;

 ask->place = calloc(ws_projects.n + 1, sizeof *ask->place);
 ask->project = calloc(ws_projects.n + 1, sizeof *ask->project);
 if (!ask->place || !ask->project) return -1;
 for (i = 0; i < ws_projects.n; i++) {
  WsProject *p = &ws_projects.v[i];

  if (p->state != WS_PROJECT_KNOWN || wpe_gitfacts_cache_get(p->dir)) continue;
  /* a repository above is asked from the workspace: the sandbox shows nothing above it */
  ask->place[ask->n].dir = wpe_path_lies_in(ws_projects.root, p->dir) ? p->dir : ws_projects.root;
  ask->place[ask->n].top = p->dir;
  ask->place[ask->n].gitdir = p->gitdir;
  ask->place[ask->n].common = p->common;
  ask->project[ask->n++] = p;
 }
 return 0;
}

/**
 * ws_projects_ask - Ask git about every repository of the list whose answer is not kept, or whose config changed.
 * Return: 0, or -1 when Esc, the tool limit or the editor's end cut the questions.
 *
 * What the user gets: one box and one Esc for all of them, and only the first write after a change waits.
 */
static int ws_projects_ask(void)
{
 WpeAiWaitScope scope;
 WpeGitFacts f;
 WsUserAnswer user = { NULL, 0, 0, { { NULL, 0, 0 } } };
 WsProjectsAsk ask = { &user, NULL, NULL, 0 };
 int how, users, known = ws_projects_stale(&ask);

 if (known != 0 || ask.n == 0) {
  free(ask.place);
  free(ask.project);
  return known;
 }
 users = ask.project[0]->dir[0] == '\0';       /* the first of the list is the user's own files: no repository to ask in */
 wpe_ai_wait_scope_enter(&scope, &ws_words_write_facts, 0);
 wpe_gitfacts_init(&f);
 ws_facts_take_user_files(&f, WS_PROJECTS_USER, &user);
 if (users && !wpe_ai_wait_scope_over()) ws_projects_keep(ask.project[0], &f, NULL, &user);
 else wpe_gitfacts_free(&f);
 ws_facts_each(ask.place + users, ask.n - users, ws_projects_take, &ask);
 ws_user_answer_free(&user);
 wpe_contain_facts_files_set(NULL, 0);
 how = ws_homes_round_how(wpe_ai_wait_scope_leave(&scope));
 wpe_ai_trace("gitfacts of the workspace's repositories asked=%d of=%d", ask.n, (int)ws_projects.n);
 free(ask.place);
 free(ask.project);
 if (how == WPE_AI_WAIT_WHOLE) return 0;
 ws_facts_give_up(ws_projects.root, how);
 ws_projects_forget();
 return -1;
}

/** ws_in_a_git_folder - Does the file lie in a git folder of the workspace, whatever the folder's name is? */
static int ws_in_a_git_folder(const char *rroot, const char *rpath)
{
 char dir[WPE_PATH_SIZE], *slash;
 size_t n = strlen(rroot);

 if (wpe_path_copy(dir, sizeof dir, rpath) != 0) return 1;                    /* it cannot be told: ask */
 while ((slash = strrchr(dir, '/')) != NULL && slash != dir && (size_t)(slash - dir) >= n) {
  *slash = '\0';
  if (wpe_git_has_shape(dir)) return 1;
 }
 return 0;
}

/** ws_hooks_lead_to - Does a hooks folder of git's answer hold a hook that is a link to the file? */
static int ws_hooks_lead_to(const WpeGitFacts *facts, const char *rpath)
{
 size_t i;

 for (i = 0; i < facts->n; i++)
  if (facts->v[i].folder && facts->v[i].runs &&       /* where the folder is now: a link on the way may lead elsewhere since git answered */
      (wpe_path_lies_in(facts->v[i].lex, rpath) || wpe_path_leads_to(facts->v[i].lex, rpath))) return 1;
 return 0;
}

/**
 * ws_protect_git_places - Mark a write that lands where the git of any project of the workspace finds what it runs or reads.
 * @where: the scope's answer; @access: the access judged; @root: the workspace; @rpath: where the write really
 * lands, or an empty string when it could not be told.
 *
 * What the user gets: a hooks folder his projects share, a script his ~/.gitconfig names, a config a project
 * includes, a bare repository or a git folder kept beside its project asks at every dial, wherever it lies.
 * Return: WPE_SCOPE_PROTECTED for such a write, also when the questions to git were stopped; else @where unchanged.
 */
static int ws_protect_git_places(int where, int access, const char *root, const char *rpath)
{
 char rroot[WPE_PATH_RESOLVED_MAX];
 size_t i;

 if (access != WPE_SCOPE_WRITE || where != WPE_SCOPE_INSIDE || !rpath[0]) return where;
 if (wpe_path_resolve(root, rroot, sizeof rroot) != WPE_PATH_RESOLVED) return WPE_SCOPE_PROTECTED;
 if (ws_in_a_git_folder(rroot, rpath) || ws_facts_is_given_up(rroot)) return WPE_SCOPE_PROTECTED;
 if (ws_projects_find(rroot) != 0 || ws_projects_ask() != 0) return WPE_SCOPE_PROTECTED;
 for (i = 0; i < ws_projects.n; i++) {
  const WsProject *p = &ws_projects.v[i];
  const WpeGitFacts *kept;

  if (p->dir[0] && wpe_path_protected_top_leads_to(p->dir, rpath)) return WPE_SCOPE_PROTECTED;
  if (p->state == WS_PROJECT_REFUSED) continue;
  kept = wpe_gitfacts_cache_get(p->dir);        /* none: it was lost, or a config changed in this moment */
  if (!kept || wpe_gitfacts_mark(kept, rpath) || ws_hooks_lead_to(kept, rpath)) return WPE_SCOPE_PROTECTED;
 }
 return where;
}

/** ws_text_same - Are two optional texts the same (both missing, or equal)? */
static int ws_text_same(const char *a, const char *b)
{
 if (!a || !b)
  return !a && !b;
 return strcmp(a, b) == 0;
}

/**
 * ws_identity_same - Are two identities the same, value by value?
 */
static int ws_identity_same(const char *const a[WPE_GIT_IDENTITY_VALUES], const char *const b[WPE_GIT_IDENTITY_VALUES])
{
 int i;

 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++)
  if (!ws_text_same(a[i], b[i]))
   return 0;
 return 1;
}

/** What each repository below the workspace is compared with. */
typedef struct {
 const char        *rroot;     /* the workspace */
 const char *const *who;       /* the identity */
 const WsUserAnswer *user;     /* git's answer about the user's own files, asked once: each repository starts from it */
 int                agree;
} WsIdentityAsk;

/** ws_identity_repository_agrees - Would git commit in this repository as the identity asked about?  Return: 1 to ask no more: it would not, or git could not be asked. */
static int ws_identity_repository_agrees(void *data, const WsFactsPlace *place, const WsFactsAnswer *answer)
{
 WsIdentityAsk *ask = data;
 WpeGitFacts f;
 const char *there[WPE_GIT_IDENTITY_VALUES];

 wpe_gitfacts_init(&f);
 ws_facts_give_user_files(&f, ask->user, ask->rroot);
 ws_facts_take_answer(&f, NULL, place, answer);
 wpe_gitfacts_identity(&f, there);
 ask->agree = !f.failed && ws_identity_same((const char *const *)there, ask->who);
 wpe_gitfacts_free(&f);
 return !ask->agree;
}

/**
 * ws_identity_nested_agree - Does every repository below the workspace give the identity of the workspace's own?
 * @rroot: the resolved workspace; @who: what the workspace's repository (or the user's files) gave.
 * Return: 1 when there is no nested repository or every one agrees, else 0 (also when git could not be asked).
 *
 * An exported identity beats every config file, so handing the workspace's to a project whose own config
 * names another address would commit under the wrong one: with disagreement nothing is handed.
 */
static int ws_identity_nested_agree(const char *rroot, const char *const who[WPE_GIT_IDENTITY_VALUES])
{
 WpeGitScan s;
 WpeAiWaitScope scope;
 WpeGitFacts shown;
 WsFactsPlace *place;
 WsUserAnswer user = { NULL, 0, 0, { { NULL, 0, 0 } } };
 WsIdentityAsk ask = { rroot, who, &user, 1 };
 int n;

 if (wpe_git_scan(rroot, &s) != 0)
  return 0;
 place = ws_facts_places(&s, rroot, 1, &n);
 if (!place || s.partial)
  ask.agree = 0;
 if (ask.agree && n > 0) {
  wpe_ai_wait_scope_enter(&scope, &ws_words_write_facts, 0);
  wpe_gitfacts_init(&shown);
  ws_facts_take_user_files(&shown, rroot, &user);      /* the files are shown to the question below */
  wpe_gitfacts_free(&shown);
  ws_facts_each(place, n, ws_identity_repository_agrees, &ask);
  wpe_contain_facts_files_set(NULL, 0);
  ws_user_answer_free(&user);
  if (wpe_ai_wait_scope_leave(&scope) != WPE_AI_WAIT_WHOLE)
   ask.agree = 0;
 }
 free(place);
 wpe_git_scan_free(&s);
 return ask.agree;
}

/**
 * ws_identity_mail_variable - The address git takes from $EMAIL, or NULL.
 * @who: the identity the configuration gives.
 *
 * git takes the variable when no user.email is set anywhere, unless user.useConfigOnly forbids it: the commit is
 * then refused, as in his own terminal.  The sandbox does not pass the variable on.
 */
static const char *ws_identity_mail_variable(const char *const who[WPE_GIT_IDENTITY_VALUES])
{
 const char *mail = getenv("EMAIL");

 if (!mail || !*mail || !wpe_git_identity_takes_mail_variable(who))
  return NULL;
 return mail;
}

/**
 * ws_identity_facts - What git says of the folder @root, kept or asked for now.
 * @root: a folder; @rroot: receives it resolved.  Return: the facts (the cache's), or NULL when they cannot be had.
 */
static const WpeGitFacts *ws_identity_facts(const char *root, char rroot[WPE_PATH_SIZE])
{
 const WpeGitFacts *kept;

 if (!realpath(root, rroot))
  return NULL;
 kept = wpe_gitfacts_cache_get(rroot);
 if (!kept && !ws_facts_is_given_up(rroot))
  kept = ws_facts_ask_for_write(rroot);
 return kept && !kept->held ? kept : NULL;
}

/* Where each value of a commit's identity comes from, in git's order: the variable, its own key, the general one. */
static const struct { const char *variable; int own, general; } ws_identity_from[] = {
 { "GIT_AUTHOR_NAME", WPE_GIT_AUTHOR_NAME, WPE_GIT_USER_NAME },
 { "GIT_AUTHOR_EMAIL", WPE_GIT_AUTHOR_EMAIL, WPE_GIT_USER_EMAIL },
 { "GIT_COMMITTER_NAME", WPE_GIT_COMMITTER_NAME, WPE_GIT_USER_NAME },
 { "GIT_COMMITTER_EMAIL", WPE_GIT_COMMITTER_EMAIL, WPE_GIT_USER_EMAIL }
};
#define WS_IDENTITY_PARTS (sizeof ws_identity_from / sizeof ws_identity_from[0])

/**
 * ws_identity_part - One value a commit carries by the settings @set, or "" when they do not say.
 * @project: with what the facts say of each setting's file, or NULL; @from_project: receives whether the value is the
 * project's, when not NULL.  A project that sets author.* or committer.* to nothing sends the commit to user.*: that
 * value is the project's doing too, though it stands in the user's own file.
 */
static const char *ws_identity_part(char *const set[WPE_GIT_IDENTITY_VALUES], size_t part,
                                    const unsigned char *project, int *from_project)
{
 const char *exported = getenv(ws_identity_from[part].variable);
 int key = ws_identity_from[part].own, blanked = 0;

 if (from_project) *from_project = 0;
 if (exported && *exported)
  return exported;
 if (!set[key] || !*set[key]) {
  blanked = from_project && set[key] && project[key];
  key = ws_identity_from[part].general;
 }
 if (from_project) *from_project = blanked || (set[key] && project[key]);
 return set[key] ? set[key] : "";
}

/**
 * ws_identity_carried - One value a commit carries: by the settings @set, or for an address by $EMAIL.
 * @from_project: as ws_identity_part.
 */
static const char *ws_identity_carried(char *const set[WPE_GIT_IDENTITY_VALUES], size_t part,
                                       const unsigned char *project, int *from_project)
{
 const char *value = ws_identity_part(set, part, project, from_project), *mail;
 const char *who[WPE_GIT_IDENTITY_VALUES];
 size_t i;

 if (*value || ws_identity_from[part].general != WPE_GIT_USER_EMAIL)
  return value;
 for (i = 0; i < WPE_GIT_IDENTITY_VALUES; i++)
  who[i] = set[i] && *set[i] ? set[i] : NULL;      /* as wpe_gitfacts_identity, which the commit is handed from */
 mail = ws_identity_mail_variable(who);
 return mail ? mail : value;
}

/** wpe_ai_git_identity_of_project - See we_ai.h. */
char *wpe_ai_git_identity_of_project(FENSTER *f)
{
 char rroot[WPE_PATH_SIZE], *root = ws_root(f);
 const WpeGitFacts *kept = root ? ws_identity_facts(root, rroot) : NULL;
 const char *here[WS_IDENTITY_PARTS];
 size_t i;
 int another = 0, project;

 free(root);
 if (!kept)
  return NULL;
 for (i = 0; i < WS_IDENTITY_PARTS; i++) {
  here[i] = ws_identity_carried(kept->git_identity, i, kept->identity_from_project, &project);
  another |= project && strcmp(here[i], ws_identity_carried(kept->user_git_identity, i, NULL, NULL)) != 0;
 }
 if (!another)
  return NULL;
 if (strcmp(here[0], here[2]) == 0 && strcmp(here[1], here[3]) == 0)
  return wpe_fmt_dup("%s <%s>", here[0], here[1]);
 return wpe_fmt_dup("%s <%s>, committer %s <%s>", here[0], here[1], here[2], here[3]);
}

/** wpe_ai_git_identity_hand - See we_ai.h. */
void wpe_ai_git_identity_hand(FENSTER *f)
{
 char *root = ws_root(f);

 wpe_contain_git_identity_clear();
 if (root) ws_identity_hand(root, WS_IDENTITY_NESTED_TOO);
 free(root);
}

/**
 * ws_identity_hand - Hand the identity git would commit as in the folder @root to the next start of a git that commits.
 * @nested: WS_IDENTITY_NESTED_TOO when the command may commit in any repository below the folder (they must agree),
 * WS_IDENTITY_THIS_ONE for the review's own commit, which is made in one.
 */
static void ws_identity_hand(const char *root, int nested)
{
 char rroot[WPE_PATH_SIZE];
 const WpeGitFacts *kept = ws_identity_facts(root, rroot);
 const char *who[WPE_GIT_IDENTITY_VALUES], *mail;
 int found;

 wpe_contain_git_identity_clear();
 if (!kept) {
  wpe_ai_trace("commit identity not handed: it could not be asked");
  return;
 }
 found = wpe_gitfacts_identity(kept, who);
 mail = ws_identity_mail_variable((const char *const *)who);
 if (found == 0 && !mail) {
  wpe_ai_trace("commit identity not handed: none is configured");
  return;
 }
 if (nested == WS_IDENTITY_NESTED_TOO && !ws_identity_nested_agree(rroot, (const char *const *)who)) {
  wpe_ai_trace("commit identity not handed: repositories below the workspace do not agree, or it could not be asked");
  return;
 }
 if (mail) {
  who[WPE_GIT_USER_EMAIL] = mail;
  found++;
 }
 if (wpe_contain_git_identity_set((const char *const *)who) != 0)
  wpe_ai_trace("commit identity not handed: out of memory");
 else
  wpe_ai_trace("commit identity handed: %d of %d values", found, WPE_GIT_IDENTITY_VALUES);
}

/** Where the answers of a look at every repository go: all of them together, and each kept for the writes of the run. */
typedef struct { WpeGitFacts *facts; const WsUserAnswer *user; } WsFactsCollect;

/** ws_facts_put - Put one repository's answer beside the others, and keep it (WsFactsEach; @data: a WsFactsCollect).  Return: 0. */
static int ws_facts_put(void *data, const WsFactsPlace *place, const WsFactsAnswer *answer)
{
 WsFactsCollect *to = data;
 WpeGitFacts own;

 wpe_gitfacts_init(&own);
 ws_facts_give_user_files(&own, to->user, place->top);
 ws_facts_take_answer(to->facts, &own, place, answer);
 /* the workspace's own answer is kept by its first write: a command's sandbox holds what is kept for its folder */
 if (strcmp(place->top, ck_dir) == 0 || !ws_facts_keep(to->facts, &own, place, to->user)) wpe_gitfacts_free(&own);
 return 0;
}

#define WS_HOOK_SHIMS "_"    /* the name of such a folder */

/**
 * ws_facts_watch_hook_shims - A hooks folder of a hook tool that only calls the scripts above it (.husky/_):
 * the folder above is run by git too.
 */
static void ws_facts_watch_hook_shims(const char *folder)
{
 const char *slash = strrchr(folder, '/');
 char above[WPE_PATH_SIZE];

 if (!slash || strcmp(slash + 1, WS_HOOK_SHIMS) != 0 || !wpe_runmark_by_name(ws_path_under_root(folder, ck_dir)) ||
     wpe_path_copy(above, sizeof above, folder) != 0)
  return;
 above[slash - folder] = '\0';
 wpe_gitwatch_run_place(above, 1);
}

/** ws_facts_watch - Hand what git runs or reads to the watch of a session, which names a later change of it. */
static void ws_facts_watch(const WpeGitFacts *facts)
{
 size_t i;

 for (i = 0; i < facts->n; i++) {
  const WpeGitPlace *p = &facts->v[i];

  wpe_gitwatch_run_place(p->lex, p->folder);
  if (strcmp(p->lex, p->real) != 0)
   wpe_gitwatch_run_place(p->real, p->folder);
  if (p->folder)
   ws_facts_watch_hook_shims(p->lex);
 }
}

/**
 * ws_facts_collect - What git says it reads and runs, for every repository the review covers.
 * @facts: initialised; filled, and marked failed when any answer is missing.
 *
 * What the user gets: the review marks a hook, a config file or a script that
 * git would run for the user, wherever git finds it (a hooks folder moved by
 * core.hooksPath, an include, an alias), as git itself reads it.  Each project's
 * answer is kept, too, so that the run's writes need not ask git again.
 */
static void ws_facts_collect(WpeGitFacts *facts)
{
 WpeGitScan s;
 WsUserAnswer user;
 WsFactsCollect to = { facts, &user };
 WsFactsPlace *place;
 int n;

 wpe_gitfacts_init(facts);
 ws_projects_forget();
 if (wpe_git_scan(ck_dir, &s) != 0) { wpe_gitfacts_fail(facts); return; }
 if (s.partial) wpe_gitfacts_fail(facts);
 ws_facts_take_user_files(facts, ck_dir, &user);
 place = ws_facts_places(&s, ck_dir, 0, &n);
 if (place) ws_facts_each(place, n, ws_facts_put, &to);
 else wpe_gitfacts_fail(facts);
 free(place);
 ws_user_answer_free(&user);
 wpe_git_scan_free(&s);
 wpe_contain_facts_files_set(NULL, 0);
 ws_facts_watch(facts);
}

/* ===================== files git does not show ============================ */

/* What the hash record covers (we_runhash.h): the files git ignores that a tool
   of yours runs, and the files that steer the editor's own git.  Taken at the
   checkpoint, compared at the review. */

/* The most entries one walk looks at, and the folder no walk enters: git's own
   folder is the watch's.  A dependency folder is entered last, on what is left
   of the same budget (it can hold a .gitattributes or a Makefile a filter
   runs); a walk the budget cuts is not whole, which the review reads as "the
   run may have steered git" and says so. */
#define WS_WALK_ENTRIES_MAX 20000
#define WS_WALK_SKIP_DEPS   "node_modules"
#define WS_ATTRIBUTES_FILE  ".gitattributes"
#define WS_INFO_ATTRIBUTES  "info/attributes"


/** One row for a file git ignores that the run changed. */
typedef struct { char *path; WpeRunHashJudgement how; } WsHashRow;

static WpeRunHashes ck_hash_then;        /* the record of the checkpoint */
static int          ck_hash_then_ok;     /* it is there, and its walks were whole */
static int          ck_hash_taken;       /* a record was taken for this checkpoint */
static WsGitReply   ck_hash_unread = WS_GIT_YES;  /* why git could not be asked for the record (its settings, the ignored files), when it could not */
static char         ck_hash_unread_words[WPE_PATH_SIZE + 64];      /* that cause for the sentence, as it was then */
static int          ck_hash_steer_seen;  /* the review saw a file that steers git change (not only a list unread) */
static WsHashRow   *ck_hash_rows;        /* what the review found changed among ignored files */
static int          ck_hash_rows_n, ck_hash_rows_cap;
static WpeGitFacts  ck_facts_now;        /* the review's facts, taken once for the guard and the marks */
static int          ck_facts_now_valid;

/** The folders and files a walk has still to look at, on the heap: a deep tree cannot exhaust the stack. */
typedef struct { char **v; size_t n, cap; } WsWalkStack;

/** ws_walk_push - Put a folder on the stack of folders still to look at. */
static int ws_walk_push(WsWalkStack *s, const char *path)
{
 char *copy = ws_strdup(path);

 if (!copy) return -1;
 if (s->n == s->cap) {
  size_t cap = s->cap ? s->cap * 2 : 16;
  char **v = realloc(s->v, cap * sizeof *v);
  if (!v) { free(copy); return -1; }
  s->v = v;
  s->cap = cap;
 }
 s->v[s->n++] = copy;
 return 0;
}

/** ws_walk_name_is_skipped - Is this a folder no walk of the record enters? */
static int ws_walk_name_is_skipped(const char *name)
{
 return wpe_own_is_dot_entry(name);
}

/** ws_walk_name_is_deps - Is this a dependency folder: entered last, on what is left of the budget? */
static int ws_walk_name_is_deps(const char *name)
{
 return strcmp(name, WS_WALK_SKIP_DEPS) == 0;
}

/**
 * ws_walk_is_git_folder - Has the workspace scan already recorded this folder?
 * @dirfd: the open parent folder; @name: one entry below it.
 *
 * A nested repository's private object store does not consume the review's
 * walk budget.  The scan's recorded identity decides, so an ordinary folder
 * with a similar name remains visible in the review.
 */
static int ws_walk_is_git_folder(int dirfd, const char *name)
{
 WpeSeen seen;
 WpeSeenIdent ident;

 if (wpe_seen_look_listed(dirfd, name, 1, &seen) != 0)
  return 0;
 wpe_seen_ident_of_seen(&seen, &ident);
 if (!wpe_seen_ident_known(&ident))
  return 0;
 return wpe_git_scan_is_git_folder(ident.ident_dev, ident.ident_ino);
}

/**
 * ws_walk_one_folder - Look at the entries of one folder: files go to the visitor, folders to the stack.
 * @dir: the folder; @s: the stack; @seen: entries looked at so far in this walk.
 * Return: 1 when the folder was read whole, 0 when it could not be or the walk's bound stopped it.
 */
static int ws_walk_one_folder(const char *dir, WsWalkStack *s, WsWalkStack *deps, long *seen,
                              WsWalkVisit visit, WsWalkVisit visit_dir, void *data)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(WS_READ_WHAT);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(dir, &ask, &o);
 struct dirent *e;
 int whole = 1;

 if (!d) return 0;
 while ((e = readdir(d)) != NULL) {
  char path[WPE_PATH_SIZE];
  mode_t kind;

  if (ws_walk_name_is_skipped(e->d_name)) continue;
  if (++*seen > WS_WALK_ENTRIES_MAX) { whole = 0; break; }
  if (wpe_path_join(path, sizeof path, dir, e->d_name) != 0) { whole = 0; continue; }
  kind = wpe_read_entry_kind(d, e->d_name);
  if (kind == 0) continue;
  if (kind != S_IFDIR) visit(path, data);
  else {
   if (ws_walk_is_git_folder(dirfd(d), e->d_name))
    continue;
   if (wpe_read_mount_silent(path)) { whole = 0; continue; }   /* the record's walk names it */
   if (visit_dir) visit_dir(path, data);
   if (ws_walk_push(ws_walk_name_is_deps(e->d_name) ? deps : s, path) != 0) whole = 0;
  }
 }
 closedir(d);
 return whole;
}

/**
 * ws_walk_files - Visit every file and link below a folder, without following a link.
 * @top: the folder; @visit/@data: called for each.
 *
 * What the user gets: the record can look for a file anywhere in the workspace
 * however deep the folders go.  The folders wait on a stack on the heap, so a
 * chain of tens of thousands of them cannot exhaust the editor's stack, and the
 * walk stops at a count of entries and says it did.
 * Return: 1 when every folder was read whole, 0 when one could not be or the bound stopped the walk.
 */
static int ws_walk_tree(const char *top, WsWalkVisit visit, WsWalkVisit visit_dir, void *data)
{
 WsWalkStack s = { NULL, 0, 0 }, deps = { NULL, 0, 0 };
 WpeGitScan scan;
 long seen = 0;
 int whole = ws_walk_push(&s, top) == 0;

 /* The identity skip answers from the latest scan, which a caller's own scan has freed by now: take one for this walk. */
 if (wpe_git_scan(ck_dir, &scan) != 0) whole = 0;
 while (s.n > 0 || deps.n > 0) {
  char *dir = s.n > 0 ? s.v[--s.n] : deps.v[--deps.n];    /* dependency folders only after everything else */
  if (!ws_walk_one_folder(dir, &s, &deps, &seen, visit, visit_dir, data)) whole = 0;
  free(dir);
 }
 wpe_git_scan_free(&scan);
 free(s.v);
 free(deps.v);
 return whole;
}

/** ws_walk_files - ws_walk_tree for a caller that wants the files only. */
static int ws_walk_files(const char *top, WsWalkVisit visit, void *data)
{
 return ws_walk_tree(top, visit, NULL, data);
}

/** ws_visit_folder_bits - Put the permission bits of a folder the walk met into the record. */
static void ws_visit_folder_bits(const char *path, void *data)
{
 WpeSeen s;

 (void)data;
 if (ck_rec && wpe_seen_look_name(path, 0, &s) == 0) wpe_ckrec_folder_bits(ck_rec, path, wpe_seen_mode(&s));
}

/**
 * ws_record_root_bits - Record the permission bits of the workspace folder itself.
 *
 * What the user gets: with the folders below it (ws_visit_folder_bits, in the walk that already looks
 * for the files that steer git), a folder a run removes comes back with its own bits; one the walk did
 * not reach (past its bound) comes back for its owner only, and the pane says so.
 */
static void ws_record_root_bits(void)
{
 WpeSeen s;

 if (ck_rec && wpe_seen_look_name(ck_dir, 0, &s) == 0)
  wpe_ckrec_folder_bits(ck_rec, ck_dir, wpe_seen_mode(&s));
}

/** What the visitors of a record are given. */
typedef struct { WpeRunHashes *h; const WpeGitFacts *facts; } WsHashCtx;

/** ws_hash_visit_attributes - Note a .gitattributes file: it can send a file through a filter. */
static void ws_hash_visit_attributes(const char *path, void *data)
{
 WsHashCtx *x = data;
 const char *slash = strrchr(path, '/');

 if (strcmp(slash ? slash + 1 : path, WS_ATTRIBUTES_FILE) == 0)
  wpe_runhash_note(x->h, path, WPE_RUNHASH_STEERS);
}

/**
 * ws_hash_visit_marked - Note a file git ignores when a tool of yours runs it (the table, or a place git runs).
 *
 * A file below a name the editor made (its own state folder in the workspace,
 * say) is never noted: it would reach the review as a row of the run.
 */
static void ws_hash_visit_marked(const char *path, void *data)
{
 WsHashCtx *x = data;
 const char *rel = ws_path_under_root(path, ck_dir);

 if (wpe_own_listed_passes(ck_dir, path, 1)) return;
 if (wpe_runmark_by_name(rel) || wpe_gitfacts_mark(x->facts, path))
  wpe_runhash_note(x->h, path, WPE_RUNHASH_MARKED);
}

/**
 * ws_hash_note_gitdir_attributes - Note each repository's own attributes file (info/attributes).
 * @x: the record and the facts.
 * Return: 1 when the repositories could be listed.
 */
static int ws_hash_note_gitdir_attributes(WsHashCtx *x)
{
 WpeGitScan s;
 size_t i;
 char path[WPE_PATH_SIZE];

 if (wpe_git_scan(ck_dir, &s) != 0) return 0;
 for (i = 0; i < s.n; i++) {
  if (s.v[i].gitdir[0] && wpe_path_join(path, sizeof path, s.v[i].gitdir, WS_INFO_ATTRIBUTES) == 0)
   wpe_runhash_note(x->h, path, WPE_RUNHASH_STEERS);
  if (s.v[i].common[0] && wpe_path_join(path, sizeof path, s.v[i].common, WS_INFO_ATTRIBUTES) == 0)
   wpe_runhash_note(x->h, path, WPE_RUNHASH_STEERS);
 }
 wpe_git_scan_free(&s);
 return 1;
}

/**
 * ws_hash_note_steering - Note every file that decides what the editor's own git does.
 * @x: the record and the facts; @whole: set to 0 when something could not be looked at.
 *
 * The attributes files in the workspace, each repository's info/attributes,
 * every config file git reads, and the scripts a config value names (a filter
 * program).  A change to any of them can make the editor's git run something
 * the run wrote.
 */
static void ws_hash_note_steering(WsHashCtx *x, int *whole, WsWalkVisit visit_dir)
{
 size_t i;

 ck_folders_unreached = !ws_walk_tree(ck_dir, ws_hash_visit_attributes, visit_dir, x);
 if (ck_folders_unreached) *whole = 0;
 if (!ws_hash_note_gitdir_attributes(x)) *whole = 0;
 if (x->facts->failed) *whole = 0;          /* git's settings were not all read: the record is not whole, its cause is kept by ws_git_answer */
 for (i = 0; i < x->facts->nfiles; i++)
  wpe_runhash_note(x->h, x->facts->files[i], WPE_RUNHASH_STEERS);
 for (i = 0; i < x->facts->n; i++)
  if (x->facts->v[i].runs && !x->facts->v[i].folder)
   wpe_runhash_note(x->h, x->facts->v[i].lex, WPE_RUNHASH_STEERS);
}

/**
 * ws_strip_name_slash - A name git printed, without the slash that marks a folder.
 * @out/@sz: receive it.
 * Return: 0, or -1 when it does not fit.
 */
static int ws_strip_name_slash(char *out, size_t sz, const char *name)
{
 size_t n = strlen(name);

 if (n >= sz) return -1;
 memcpy(out, name, n + 1);
 while (n > 1 && out[n - 1] == '/') out[--n] = '\0';
 return 0;
}

/**
 * ws_hash_note_ignored_entry - Note what one entry of git's list of ignored files holds that a tool of yours runs.
 * @x: the record and the facts; @name: the entry as ws_git_list gives it (a full path, with
 * the slash git puts after a folder).
 */
static void ws_hash_note_ignored_entry(WsHashCtx *x, const char *name)
{
 char path[WPE_PATH_SIZE];

 if (ws_strip_name_slash(path, sizeof path, name) != 0) return;   /* ws_git_list gives full paths */
 if (ws_git_name_is_folder(name)) (void)ws_walk_files(path, ws_hash_visit_marked, x);
 else ws_hash_visit_marked(path, x);
}

/**
 * ws_hash_note_ignored - Note the files git ignores that a tool of yours runs.
 * @x: the record and the facts.
 *
 * What the user gets: husky keeps its helper in .husky/_ and tells git to
 * ignore it, so git's own list of the run's changes never shows it; the
 * record does, and the review lists such a file when the run changed it.
 * @whole: cleared when git did not give the list: the record is then not whole, as for any walk that
 * stopped short, and the cause is kept for the words of `c` (ws_say_attrs_ignored).
 */
static void ws_hash_note_ignored(WsHashCtx *x, int *whole)
{
 char **names;
 int n, i;
 WsGitReply reply = ws_git_list("ls-files --others --ignored --exclude-standard --directory -z -- .", &names, &n,
                                WS_GITQ_TOOL_IGNORED);

 if (reply != WS_GIT_YES) {
  wpe_ai_trace("runhash ignored files not listed: %s", ws_git_reply_words(reply));
  ws_hash_keep_unread(reply);
  *whole = 0;
  return;
 }
 wpe_ai_trace("runhash ignored entries=%d", n);
 for (i = 0; i < n; i++) ws_hash_note_ignored_entry(x, names[i]);
 wpe_ai_free_list(names, n);
}

/**
 * ws_hash_keep_unread - Keep why the record of the files that steer git could not be taken whole.
 * @reply: the reply of a question that fed the record (git's settings, the list of ignored files).
 *
 * What the user gets: when the record is not whole because git could not be asked, `c` and the review
 * say whether the sandbox that holds git would not start or git did not answer, and never blame the
 * run.  The one place that keeps the cause: the first reply that was no answer stays until the record
 * is taken again.
 */
static void ws_hash_keep_unread(WsGitReply reply)
{
 if (!ws_git_reply_is_none(reply)) return;
 if (ck_hash_unread != WS_GIT_YES) return;
 ck_hash_unread = reply;
 WPE_FMT_SHOWN(ck_hash_unread_words, "%s", ws_git_reply_words(reply));      /* now: a later question has words of its own */
}

/** ws_hash_count_class - How many notes of a record are of one class. */
static int ws_hash_count_class(const WpeRunHashes *h, WpeRunHashClass cls)
{
 size_t i;
 int k = 0;

 for (i = 0; i < h->n; i++)
  if (h->v[i].cls == cls) k++;
 return k;
}

/** ws_hash_forget - Let go of the record, the rows and the review's facts, and give the editor's git its attributes back. */
static void ws_hash_forget(void)
{
 int i;

 wpe_runhash_free(&ck_hash_then);
 ck_hash_then_ok = 0;
 ck_hash_taken = 0;
 ck_hash_unread = WS_GIT_YES;
 ck_hash_steer_seen = 0;
 for (i = 0; i < ck_hash_rows_n; i++) free(ck_hash_rows[i].path);
 free(ck_hash_rows);
 ck_hash_rows = NULL;
 ck_hash_rows_n = ck_hash_rows_cap = 0;
 if (ck_facts_now_valid) wpe_gitfacts_free(&ck_facts_now);
 ck_facts_now_valid = 0;
 ws_git_run_forget();
 wpe_contain_git_attrs_ignore(0);
}

/**
 * ws_hash_record_then - Take the record of the files git does not show, at the checkpoint.
 *
 * Asked once per checkpoint, after it is made, so the files it notes are the
 * files the run starts from.
 */
static void ws_hash_record_then(void)
{
 WpeGitFacts facts;
 WsHashCtx x;
 int whole = 1;

 wpe_runhash_init(&ck_hash_then);
 ck_hash_unread = WS_GIT_YES;
 ws_facts_collect(&facts);
 if (ws_homes_round_how(WPE_AI_WAIT_WHOLE) != WPE_AI_WAIT_WHOLE)
  ws_hash_keep_unread(WS_GIT_UNANSWERED);     /* a name's home was not had: no file was unreadable */
 x.h = &ck_hash_then;
 x.facts = &facts;
 ws_record_root_bits();                      /* the folders' bits come with the walk that looks for steering files */
 ws_hash_note_steering(&x, &whole, ws_visit_folder_bits);
 if (ck_mode == WS_CK_GIT) ws_hash_note_ignored(&x, &whole);
 wpe_gitfacts_free(&facts);
 ck_hash_taken = 1;
 ck_hash_then_ok = whole;
 wpe_ai_trace("runhash then paths=%d marked=%d whole=%d", (int)ck_hash_then.n,
              ws_hash_count_class(&ck_hash_then, WPE_RUNHASH_MARKED), whole);
}

/** ws_hash_row_add - Keep one ignored file the run changed, for the review's rows. */
static void ws_hash_row_add(const char *path, WpeRunHashJudgement how)
{
 if (ck_hash_rows_n == ck_hash_rows_cap) {
  int cap = ck_hash_rows_cap ? ck_hash_rows_cap * 2 : 8;
  WsHashRow *v = realloc(ck_hash_rows, (size_t)cap * sizeof *v);
  if (!v) return;
  ck_hash_rows = v;
  ck_hash_rows_cap = cap;
 }
 ck_hash_rows[ck_hash_rows_n].path = ws_strdup(path);
 ck_hash_rows[ck_hash_rows_n].how = how;
 if (ck_hash_rows[ck_hash_rows_n].path) ck_hash_rows_n++;
}

/** ws_hash_steer_text - The digests of what steered git at the checkpoint, for the next editor; NULL when they are not whole. */
static char *ws_hash_steer_text(void)
{
 return ck_hash_then_ok ? wpe_openrun_steer_text(&ck_hash_then) : NULL;
}

/**
 * ws_hash_steer_read - Take the digests the other editor left as this checkpoint's.
 *
 * What the user gets: his filters and line ends hold in the review, unless the run changed what they come from.
 * Without the digests nobody knows, and his files are read without filters, as after any look that was not whole.
 */
static void ws_hash_steer_read(void)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 const char *why;
 size_t len;

 ws_hash_forget();
 if (ws_open_path(WS_OPEN_STEER_LEAF, path, sizeof path) == 0 && wpe_journal_read(path, &text, &len, &why) == 0)
  ck_hash_then_ok = strlen(text) == len && wpe_openrun_steer_read(&ck_hash_then, text) == 0;
 free(text);
 ck_hash_taken = 1;
 if (ck_hash_then_ok) return;
 ck_hash_unread = WS_GIT_UNANSWERED;
 WPE_FMT_SHOWN(ck_hash_unread_words, "%s", "the editor that ended left no whole list of the files that say it");      /* git was not asked */
}

/**
 * ws_hash_judge_now - Compare the files noted at the checkpoint, and the places git now names, with how they are.
 * @now: the record taken now; @steered: set to 1 when a file that steers git changed.
 *
 * An ignored file that changed becomes a row for the review; a file that
 * steers the editor's own git (an attributes file, a config file, a script a
 * filter names) that changed, or that was not there to be noted, turns the
 * attributes off for this run's gits.
 */
static void ws_hash_judge_now(const WpeRunHashes *now, int *steered)
{
 size_t i;

 for (i = 0; i < now->n; i++) {
  WpeRunHashJudgement how = wpe_runhash_judge(&ck_hash_then, &now->v[i]);

  if (how == WPE_RUNHASH_SAME) continue;
  if (now->v[i].cls == WPE_RUNHASH_STEERS) {
   *steered = 1;
  } else {
   ws_hash_row_add(now->v[i].path, how);
  }
 }
}

/**
 * ws_hash_review_guard - At the start of the review: did this run steer the editor's own git?
 *
 * What the user gets: the review's git (the list of changes, the diffs) runs
 * filters and text conversions that the user's attributes name.  Normally that
 * is right: the review shows what the user's git shows.  If the run changed an
 * attributes file, a config file git reads or a script a filter names, those
 * could name something the run wrote, and the review's git would run it.  Then
 * the review's gits ignore the attributes for this run, and the review says so.
 * A record that could not be taken whole counts as a change: it fails toward
 * the safe side.
 */
static void ws_hash_review_guard(void)
{
 WpeRunHashes now;
 WsHashCtx x;
 size_t i;
 int whole = 1, steered = 0;

 if (!ck_hash_taken) return;
 if (ck_facts_now_valid) wpe_gitfacts_free(&ck_facts_now);
 ws_facts_collect(&ck_facts_now);
 ck_facts_now_valid = 1;
 wpe_runhash_init(&now);
 for (i = 0; i < ck_hash_then.n; i++)
  wpe_runhash_note(&now, ck_hash_then.v[i].path, ck_hash_then.v[i].cls);
 x.h = &now;
 x.facts = &ck_facts_now;
 ws_new_closed_forget();
 ws_hash_note_steering(&x, &whole, ws_visit_new_closed);
 ws_new_folders_judge();
 if (ck_mode == WS_CK_GIT) ws_hash_note_ignored(&x, &whole);
 ws_hash_judge_now(&now, &steered);
 wpe_runhash_free(&now);
 ck_hash_steer_seen = steered;
 if (!whole || !ck_hash_then_ok) steered = 1;
 wpe_contain_git_attrs_ignore(steered);
 wpe_ai_trace("runhash now steered=%d rows=%d whole=%d", steered, ck_hash_rows_n, whole);
 wpe_ai_trace("runhash now paths=%d marked=%d", (int)ck_hash_then.n, ws_hash_count_class(&ck_hash_then, WPE_RUNHASH_MARKED));
}

/** The room for the sentence of `c` when the editor's git ignores the attributes. */
#define WS_ATTRS_WORDS_MAX (400 + WPE_PATH_SIZE)     /* the words may name a folder */

/**
 * ws_attrs_unread_words - Why the editor's git ignores the attributes although no change of them was seen.
 *
 * What the user gets: the review and `c` tell a run that changed a file steering git from what could not be
 * read: a git that could not list the ignored files, or a folder nobody can enter.  What was not read is
 * said as not read, never as changed.
 * Return: the words, or NULL when a file that steers git was seen to change.
 */
static const char *ws_attrs_unread_words(void)
{
 if (ck_hash_steer_seen) return NULL;
 return ck_hash_unread != WS_GIT_YES ? ck_hash_unread_words : "a folder or a file could not be read";
}

/**
 * ws_say_commit_refused_attrs - Say why `c` makes no commit while the editor's git ignores the attributes.
 * @f: any window of the editor.
 *
 * What the user gets: the true cause.  When the run changed a file that steers git, `c` says so.  When
 * git could not list the ignored files, so the record could not be taken whole, `c` says that and never
 * blames the run.
 */
static void ws_say_commit_refused_attrs(FENSTER *f)
{
 char line[WS_ATTRS_WORDS_MAX];
 const char *unread = ws_attrs_unread_words();

 if (unread &&
     WPE_FMT_WHOLE(line, "[AI] not committed: %s, so what the run did to how git stores files could not be checked. "
                         "Look at the change, then commit with git yourself.", unread) == WPE_FMT_OK) {
  ws_say_notice(f, line);
  return;
 }
 ws_say_notice(f, "[AI] not committed: this run changed how git stores files (attributes or filters). "
                  "Look at the change, then commit with git yourself.");
}

/** ws_hash_row_text - The words of a row for an ignored file the run changed. */
static const char *ws_hash_row_text(WpeRunHashJudgement how)
{
 switch (how) {
 case WPE_RUNHASH_CHANGED:   return "[AI] changed, ignored by git, no copy";
 case WPE_RUNHASH_GONE:      return "[AI] gone, ignored by git, no copy";
 case WPE_RUNHASH_NEW:
 case WPE_RUNHASH_UNRECORDED: return "[AI] new, ignored by git";
 case WPE_RUNHASH_SAME:      return NULL;
 }
 return NULL;
}

/**
 * ws_hash_row_kind - The record's kind for an ignored file's row: one that r leaves where the run put it.
 * @how: what the run did to it.
 */
static WpeCkVerdictKind ws_hash_row_kind(WpeRunHashJudgement how)
{
 if (how == WPE_RUNHASH_GONE) return WPE_CK_REMOVED_NO_COPY;
 if (how == WPE_RUNHASH_CHANGED) return WPE_CK_CHANGED_NO_COPY;
 return WPE_CK_MAYBE_COPY;
}

/**
 * ws_hash_rows_add - Add the rows for the files git ignores that the run changed.
 * @c/@n/@cap: the changeset being built.
 *
 * What the user gets: a hook helper or a build file that git ignores is still
 * listed when the run wrote it, with the words "ignored by git" and no copy to
 * put back; `r` leaves it, and says so.  A file the checkpoint holds a copy of
 * (the assistant's own write copied it first) is listed once, as its diff, and
 * `r` puts it back: one meaning, one row.
 */
static void ws_hash_rows_add(ws_change **c, int *n, int *cap)
{
 int i, image;

 for (i = 0; i < ck_hash_rows_n; i++) {
  const char *text = ws_hash_row_text(ck_hash_rows[i].how);
  if (wpe_ckrec_may_restore(ck_rec, ck_hash_rows[i].path, &image)) continue;
  if (text) ws_add_change(c, n, cap, ck_hash_rows[i].path, 1, text, ws_hash_row_kind(ck_hash_rows[i].how));
 }
}

/**
 * ws_say_attrs_ignored - Say that this review's git ignored the user's attributes.
 * @f: any window of the editor.
 *
 * What the user gets: when a run changed what steers the editor's own git, the
 * review shows files as git stores them, not as the user's filters would show
 * them, and one line says why: the run's change, or what could not be read (never
 * said as the run's doing).
 */
static void ws_say_attrs_ignored(FENSTER *f)
{
 static char run_line[] =
  "[AI] this run changed a git attributes or filter setting: the review shows your files without your filters";
 char unread_line[WS_ATTRS_WORDS_MAX];
 const char *unread = ws_attrs_unread_words();

 if (!wpe_contain_git_attrs_ignored()) return;
 if (unread &&
     WPE_FMT_WHOLE(unread_line, "[AI] %s, so what the run did to how git stores files could not be checked: the review shows "
                                "your files without your filters", unread) == WPE_FMT_OK) {
  wpe_ai_message(unread_line, f);
  wpe_ai_pane_error(f, unread_line);
 } else {
  wpe_ai_message(run_line, f);
  wpe_ai_pane_error(f, run_line);
 }
 wpe_ai_trace("changeset attributes ignored");
}

/**
 * ws_mark_rows - Mark each row whose file one of your tools runs.
 * @c/@n: the rows; @incomplete: receives 1 when git's own answer could not be had.
 *
 * What the user gets: a Makefile, a CI file, a husky hook, an executable
 * script the run wrote, a hook in the folder git runs hooks from and a script
 * a git value names is shown in its row with the tool that runs it, so the
 * review is where such a change is seen before the user runs that tool.
 * A file the run removed keeps its mark: removing a hook changes what runs too.
 */
static const char **ws_mark_rows(const ws_change *c, int n, int *incomplete)
{
 const char **marks = calloc((size_t)n, sizeof *marks);
 WpeGitFacts facts;
 int i;
 *incomplete = 0;
 if (!marks) return NULL;                 /* out of memory: no marks, the rows are still shown */
 if (ck_facts_now_valid) {                /* the guard took them a moment ago: git is not asked twice */
  facts = ck_facts_now;
  ck_facts_now_valid = 0;
 } else ws_facts_collect(&facts);
 *incomplete = facts.failed;
 wpe_ai_trace("gitfacts places=%d files=%d incomplete=%d", (int)facts.n, (int)facts.nfiles, facts.failed);
 for (i = 0; i < n; i++) {
  int exec = 0, shebang = 0;
  if (!wpe_ckrec_kind_is_gone(c[i].kind)) ws_file_run_facts(c[i].path, &exec, &shebang);
  marks[i] = wpe_gitfacts_mark(&facts, c[i].path);
  if (!marks[i]) marks[i] = wpe_runmark_of(ws_path_under_root(c[i].path, ck_dir), exec, shebang);
 }
 ws_hook_files_take(&facts);
 wpe_gitfacts_free(&facts);
 ws_hook_touched_marks(c, marks, n, *incomplete);
 return marks;
}

/**
 * ws_sort_marked_first - Put the rows a tool of yours runs before the others, each group in its order.
 * @c/@marks/@n: the rows and their marks, moved together.
 */
static void ws_sort_marked_first(ws_change *c, const char **marks, int n)
{
 ws_change *sorted = marks ? malloc((size_t)n * sizeof *sorted) : NULL;
 const char **sorted_marks = marks ? malloc((size_t)n * sizeof *sorted_marks) : NULL;
 int i, k = 0;
 if (!sorted || !sorted_marks) { free(sorted); free(sorted_marks); return; }
 for (i = 0; i < n; i++) if (marks[i]) { sorted[k] = c[i]; sorted_marks[k++] = marks[i]; }
 for (i = 0; i < n; i++) if (!marks[i]) { sorted[k] = c[i]; sorted_marks[k++] = NULL; }
 memcpy(c, sorted, (size_t)n * sizeof *c);
 memcpy(marks, sorted_marks, (size_t)n * sizeof *marks);
 free(sorted); free(sorted_marks);
}

/**
 * ws_say_run_summary - The one line that counts the rows your tools run.
 * @f: any window of the editor; @marks/@n: the marks of the rows.
 */
static void ws_say_run_summary(FENSTER *f, const char **marks, int n)
{
 char line[WPE_CK_SENTENCE_MAX];
 if (!marks) return;
 wpe_runmark_summary(marks, n, line, sizeof line);
 if (!line[0]) return;
 wpe_ai_message(line, f);
 wpe_ai_pane_error(f, line);            /* the same line in the pane, where the run's end is read */
}

/**
 * ws_row_name - A file's name as a review row writes it, in memory of its own (free it).
 * @name: the file as the review names it.
 *
 * What the user gets: a name a run made with a line break, a carriage return or an escape in it is written out
 * as the approval question writes a command (\n, \r, \x1b), so it is one row and cannot start a row that looks
 * like the editor's own.  A name without such a byte is written as it is, so the row still opens its file.
 * Return: the name, or NULL when memory ran out.
 */
static char *ws_row_name(const char *name)
{
 const unsigned char *p;
 size_t need;
 char *shown;

 for (p = (const unsigned char *)name; *p; p++)
  if (iscntrl(*p))
   break;
 if (!*p)
  return wpe_fmt_dup("%s", name);
 need = wpe_startcmd_printable(name, NULL, 0);
 shown = malloc(need + 1);
 if (shown)
  (void)wpe_startcmd_printable(name, shown, need + 1);
 return shown;
}

/**
 * ws_row_line - The text of one review row, with its mark when a tool of yours runs the file.
 * @c: the row; @mark: its mark, or NULL.
 *
 * The row is built in memory of its own: it spells a path and its counts, and
 * a line of a fixed size cut the counts off a long path.
 * Return: the row (free it), or NULL when memory ran out.
 */
static char *ws_row_line(const ws_change *c, const char *mark)
{
 char *name = ws_row_name(ws_path_under_root(c->path, ck_dir));
 char *row;

 if (!name)
  return NULL;
 if (mark)
  row = wpe_fmt_dup("%s:%d: [%s] %s", name, c->line, mark, c->text);
 else
  row = wpe_fmt_dup("%s:%d: %s", name, c->line, c->text);
 free(name);
 return row;
}

/** From how many files on the same change of the bits is one row. */
#define WS_BITS_GROUP_FROM 5

/** ws_rows_same_bits - Are these two rows the same change of the bits of two files? */
static int ws_rows_same_bits(const ws_change *a, const ws_change *b)
{
 return a->kind == b->kind && (a->kind == WPE_CK_BITS || a->kind == WPE_CK_BITS_DOUBT) && strcmp(a->text, b->text) == 0;
}

/**
 * ws_row_or_group_line - The line of one row; one line for all files whose bits were changed alike.
 * @c/@n: the rows; @i: the row; @mark: its mark, or NULL.
 * Return: the line (free it), or NULL when it was said with the first of its group.
 *
 * What the user gets: a chmod of a whole folder does not push the other rows out of sight.  f asks about each
 * file, and Alt-T goes to each.
 */
static char *ws_row_or_group_line(const ws_change *c, int n, int i, const char *mark)
{
 int j, files = 0;

 if (c[i].kind != WPE_CK_BITS && c[i].kind != WPE_CK_BITS_DOUBT) return ws_row_line(&c[i], mark);
 for (j = 0; j < n && files < WS_BITS_GROUP_FROM; j++) files += ws_rows_same_bits(&c[j], &c[i]);
 if (files < WS_BITS_GROUP_FROM) return ws_row_line(&c[i], mark);
 for (j = i - 1; j >= 0; j--) if (ws_rows_same_bits(&c[j], &c[i])) return NULL;      /* the one before it, mostly */
 for (j = i, files = 0; j < n; j++) files += ws_rows_same_bits(&c[j], &c[i]);
 return wpe_fmt_dup("%d %s: %s", files, c[i].folder ? "folders" : "files", c[i].text);
}

/**
 * ws_show_rows - Put the review's rows in Messages and make them Alt-T / Alt-V's list.
 * @f: any window of the editor; @c/@n: the rows.
 *
 * Each row is spelled from the root so its line and counts survive a narrow
 * Messages window; what Alt-T opens stays absolute.  A row for a file that is
 * not there now (removed by the run) is in Messages but not in the list Alt-T
 * steps, so a jump never opens an empty window under a removed name.
 */
static void ws_show_rows(FENSTER *f, ws_change *c, const char **marks, int n)
{
 char **files = malloc((size_t)n * sizeof *files);
 int *lines = malloc((size_t)n * sizeof *lines), nj = 0, i;
 char **texts = malloc((size_t)n * sizeof *texts);
 for (i = 0; i < n; i++) {
  char *line = ws_row_or_group_line(c, n, i, marks ? marks[i] : NULL);
  if (line) {
   wpe_ai_message(line, f);
   free(line);
  }
  if (wpe_ckrec_kind_is_gone(c[i].kind) || c[i].folder) continue;      /* there is no text to go to */
  files[nj] = c[i].path; lines[nj] = c[i].line; texts[nj] = c[i].text;
  nj++;
 }
 e_set_error_list(nj, files, lines, NULL, texts);   /* Alt-T / Alt-V now step these */
 wpe_ai_trace("changeset jump list n=%d", nj);
 free(files); free(lines); free(texts);
}

/**
 * ws_say_unseen - Tell the user what the review could not see, and where the words are.
 * @f: any window of the editor; @unseen: the places not seen.
 *
 * What the user gets, after the rows and just before the keys: one pane
 * sentence per place of the checkpoint and of the review that was not reached,
 * one per file the run moved or removed that r leaves alone, and one Messages
 * line that counts the places not seen.  The pane shows the first few and
 * counts the others; every one is in the trace.
 */
static void ws_say_unseen(FENSTER *f, int unseen)
{
 char line[WPE_CK_SENTENCE_MAX];
 ws_say_notes(f, WPE_CK_THEN, "changeset");
 ws_say_notes(f, WPE_CK_NOW, "changeset");
 ws_say_sentences(f);
 if (unseen <= 0) return;
 wpe_ckrec_unseen_line(line, sizeof line, unseen);
 wpe_ai_message(line, f);
}

/** How many ignored names the review's one line names; the rest are counted. */
#define WS_IGNORED_MADE_SHOWN 3

/** Is this path one of the review's rows? */
static int ws_row_has_path(const ws_change *c, int n, const char *path)
{
 int i;

 for (i = 0; i < n; i++)
  if (strcmp(c[i].path, path) == 0) return 1;
 return 0;
}

/**
 * ws_ignored_made_line - The line that names the ignored files the run made.
 * @names/@n: the ignored names, absolute.
 * Return: the line, in memory of its own (free it), whatever the length of the names; NULL when
 * memory ran out.
 */
static char *ws_ignored_made_line(const char **names, int n)
{
 char *list = NULL, *grown, *line;
 int i, shown = n < WS_IGNORED_MADE_SHOWN ? n : WS_IGNORED_MADE_SHOWN;

 for (i = 0; i < shown; i++) {
  const char *rel = ws_path_under_root(names[i], ck_dir);

  grown = wpe_fmt_dup("%s%s%s", list ? list : "", i ? ", " : "", rel == names[i] ? names[i] : rel);
  free(list);
  list = grown;
  if (!list) return NULL;
 }
 if (n > shown) line = wpe_fmt_dup("[AI] not listed, ignored by your .gitignore: %s and %d more", list, n - shown);
 else           line = wpe_fmt_dup("[AI] not listed, ignored by your .gitignore: %s", list);
 free(list);
 return line;
}

/**
 * ws_say_ignored_made - Name the files the run made that git ignores and the review does not list.
 * @f: any window of the editor; @c/@n: the review's rows.
 *
 * What the user gets: a log or a build folder the run made is not a row (it is not in the commit,
 * as `git add` would not stage it), so one line says it was left out and names it, and an empty
 * review is not read as "the run changed nothing".  A file that already existed and is ignored is
 * not named: its change cannot be told.
 */
static void ws_say_ignored_made(FENSTER *f, const ws_change *c, int n)
{
 const char **made;
 char *line = NULL;
 int i, total, left = 0;

 if (ck_mode != WS_CK_GIT) return;
 total = wpe_ckrec_ignored_made(ck_rec, &made);
 if (total <= 0) return;
 for (i = 0; i < total; i++)
  if (!ws_row_has_path(c, n, made[i])) made[left++] = made[i];   /* the names with no row, packed in place */
 if (left > 0) line = ws_ignored_made_line(made, left);
 if (line) {
  ws_say_whole(f, line);
  wpe_ai_trace("changeset ignored made=%d", left);
 }
 free(line);
 free(made);
}

/**
 * ws_say_quiet_changed - Name the files git ignores that the run changed and the review does not list.
 * @f: any window of the editor; @c/@n: the review's rows.
 *
 * What the user gets: a log, a cache or a local setting that git ignores and a command rewrote in
 * place is named in one sentence, so a review with no rows is never read as "nothing changed".  A
 * file that already has a row (the digest of ignored files lists it, or the assistant's own write
 * copied it) is not named twice.
 */
static void ws_say_quiet_changed(FENSTER *f, const ws_change *c, int n)
{
 const char **names;
 char line[WPE_CK_SENTENCE_MAX];
 int i, total, left = 0;

 total = wpe_ckrec_quiet_changed(ck_rec, &names);
 if (total <= 0) return;
 for (i = 0; i < total; i++)
  if (!ws_row_has_path(c, n, names[i])) names[left++] = ws_path_under_root(names[i], ck_dir);
 if (left > 0 && wpe_ckrec_quiet_sentence(line, sizeof line, names, left) > 0) {
  ws_say_whole(f, line);
  wpe_ai_trace("changeset quiet changed=%d", left);
 }
 free(names);
}

/**
 * ws_say_ignored - Tell the user what the review ignored.
 * @f: any window of the editor; @ask: the question, already settled.
 *
 * What the user gets: when keys or pasted text typed before the question
 * were ignored, two short Messages rows each say so, whole in the 38-column
 * window; nothing is said when nothing was typed.
 */
static void ws_say_ignored(FENSTER *f, const WpeAsk *ask)
{
 if (wpe_paint_ask_dropped(ask) > 0) {
  wpe_ai_message(WPE_AI_IGNORED_KEYS_1, f);
  wpe_ai_message(WPE_AI_IGNORED_KEYS_2, f);
 }
 if (wpe_paint_ask_pasted(ask)) {
  wpe_ai_message(WPE_AI_IGNORED_PASTE_1, f);
  wpe_ai_message(WPE_AI_IGNORED_PASTE_2, f);
 }
}

/**
 * ws_ask_settle - The review's question is on the screen: drop what was
 * typed before it and say so.
 * @f: any window of the editor; @ask: the question.
 */
static void ws_ask_settle(FENSTER *f, WpeAsk *ask)
{
 if (wpe_paint_ask_shown(ask))
  return;
 wpe_paint_ask_settle(ask);
 ws_say_ignored(f, ask);
}

/**
 * ws_review_key - The next key of the review that is the review's own.
 * @ask: the question being answered.
 *
 * PgUp, PgDn and the arrows scroll the rows and never come here
 * (wpe_ai_question_key); the answer keys come back upper case.
 * Only a key pressed after the question was shown is read, and a letter comes
 * back only when it answers now (wpe_ai_question_key).
 */
static int ws_review_key(WpeAsk *ask)
{
 int raw = wpe_ai_question_key(ask);

 return raw == WPE_AI_KEY_ELSEWHERE ? raw : e_toupper(raw);
}

static int ws_review_first_row;      /* the row of Messages the review shown last begins with */

#define WS_FILE_KEYS_LINE "y = keep, n = revert, Esc = later"

/** ws_file_say_keys - A key a file's question does not know: the bottom row says the ones it does. */
static void ws_file_say_keys(void *self)
{
 static const WpeRowKey keys[] = { { "y =", 'y', 0, 1 }, { "n =", 'n', 0, 1 },{ "Esc =", WPE_ESC, 0 } };

 e_row_keys(WS_FILE_KEYS_LINE, keys, E_ROW_KEYS_N(keys));
 wpe_ai_flash((FENSTER *)self, WS_FILE_KEYS_LINE);
}

/**
 * ws_files_unreached - How many files a stopped revert never reached.
 * @c/@n: the rows; @from: the row the loop stopped at; @seen/@ns: the files it had already handled.
 *
 * One file can carry several rows; a file handled earlier whose later row lies ahead is not counted.
 * Return: the count of files.
 */
static int ws_files_unreached(ws_change *c, int n, int from, char **seen, int ns)
{
 int i;

 for (i = from; i < n; i++)
  if (!ws_list_has(seen, ns, c[i].path)) return ws_files_left(c, n, i, seen, ns);
 return 0;
}

/**
 * ws_say_not_reverted - Say how many files a stopped revert left as the run wrote them.
 * @f: any window of the editor; @left: how many files were not reverted.
 */
static void ws_say_not_reverted(FENSTER *f, int left)
{
 char line[200];

 if (left <= 0) return;
 WPE_FMT_SHOWN(line, "[AI] stopped: %d file%s not reverted", left, left == 1 ? "" : "s");
 wpe_ai_message(line, f);
}

/* The sweeps of a revert of all rows: what the run made, then what it changed or removed. */
#define WS_REVERT_PASSES  3
#define WS_REVERT_FOLDERS 2      /* the last one: the bits of folders */

/** ws_revert_pass_of - The sweep a row belongs to. */
static int ws_revert_pass_of(const ws_change *c)
{
 if (c->folder) return WS_REVERT_FOLDERS;
 return c->kind == WPE_CK_CREATED ? 0 : 1;
}

/**
 * ws_look_again - A folder was opened: read the changes anew, in one wait he can stop.
 * @f: any window of the editor; @c/@n: receive the rows.
 *
 * What was in the folder is in the kept list then, on disk too: the next start knows it as this one does.
 */
static void ws_look_again(FENSTER *f, ws_change **c, int *n)
{
 WpeAiWaitScope scope;

 wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
 ws_ids_forget();
 ws_collect_changes(c, n);
 if (ck_kept.n > 0 && ck_mode != WS_CK_KEPT) ws_kept_write(f, WS_LOOK_KEEP_ALL);
 wpe_ai_wait_scope_leave(&scope);
}

/**
 * ws_opened_look - His answers in f opened a folder: read what is in it before he can write there.
 * Return: 1 when one was opened.
 */
static int ws_opened_look(FENSTER *f)
{
 ws_change *c = NULL;
 int n = 0;

 if (ws_opened_n == 0 && ws_unsure_n == 0) return 0;
 ws_look_again(f, &c, &n);
 ws_free_changes(c, n);
 return 1;
}

static int ws_revert_rows(FENSTER *f, ws_change *c, int n, int unseen, int *not_reverted);

/**
 * ws_revert_all - Revert every row of the review, those of the folders the run closed too.
 * @f: any window of the editor; @c/@n: the rows; @unseen: the places not seen; @not_reverted: receives how many files
 * kept the change.
 * Return: as ws_revert_rows.
 *
 * What the user gets: a chmod 000 of a folder hides nothing from r.  It is open while the revert works, the changes
 * are read anew then, and "ALL" is said of what could be read.
 */
static int ws_revert_all(FENSTER *f, ws_change *c, int n, int unseen, int *not_reverted)
{
 ws_change *again = NULL;
 int m = 0, left;

 if (!ck_back_way) ws_remains_forget();      /* what an earlier answer could not put back is a row again */
 ws_shown_take(c, n);
 ws_ways_begin();
 if (ws_ways_unclose() > 0) {
  ws_look_again(f, &again, &m);
  unseen = wpe_ckrec_unseen(ck_rec);
  c = again;
  n = m;
  ws_shown_met_ignored(f);
 }
 left = ws_revert_rows(f, c, n, unseen, not_reverted);
 ws_shown_forget();
 ws_free_changes(again, m);
 ws_opened_forget();                       /* what was in them was read above */
 return left;
}

/**
 * ws_revert_rows - Revert each row.
 * @f: any window of the editor; @c/@n: the rows; @unseen: the places not seen; @not_reverted: as ws_revert_all.
 * Return: how many files were not reverted because Esc, a limit or the editor's end stopped it.
 *
 * One file is one count, whatever number of hunks it has.  The reverts are one family the user waits for:
 * Esc stops the loop at the file it is on, the files after it stay as the run wrote them, and one line says
 * how many.  The review is then shown again.
 */
/** ws_back_say_done - What came of bringing his reverted files back. */
static void ws_back_say_done(FENSTER *f, int back, int left)
{
 char line[128];

 if (left > 0) WPE_FMT_SHOWN(line, "[AI] brought back: %d of %d files, the others stay as they are", back, back + left);
 else WPE_FMT_SHOWN(line, "[AI] brought back: %d file%s", back, back == 1 ? "" : "s");
 wpe_ai_message(line, f);
}

static int ws_revert_rows(FENSTER *f, ws_change *c, int n, int unseen, int *not_reverted)
{
 WpeAiWaitScope scope;
 char **bad = NULL, **kept = NULL, **seen = NULL;
 int nb = 0, bc = 0, nk = 0, kc = 0, ns = 0, sc = 0, left = 0, i, pass, ahead = 0, met = ws_shown.met;
 int saved = 0;              /* of the kept: the files he saved himself */

 wpe_ai_wait_scope_enter(&scope, &ws_words_revert, 0);
 /* Three sweeps: what the run made goes first (a file or a link it put where a folder was), so a
    name the user had is free when the sweep that puts old things back reaches it.  The rows of folders
    come last and say what each is owed; all get it at the end, also when a stop left files (ws_ways_end). */
 for (pass = 0; pass < WS_REVERT_PASSES && !left; pass++)
 for (i = 0; i < n; i++) {
  int rc;

  if (ws_revert_pass_of(&c[i]) != pass) continue;
  if (i > 0 && c[i].kind == c[i - 1].kind && strcmp(c[i].path, c[i - 1].path) == 0) continue;     /* one row for each hunk: the file went back with the first */
  wpe_test_slow(WPE_TEST_FAULT_REVERT_SLOW);
  if (wpe_ai_wait_scope_work()) {      /* renames and removes run no command: the box and his Esc are seen here */
   left = ws_files_unreached(c, n, 0, seen, ns);
   break;
  }
  if (pass > 0 && ck_mode == WS_CK_GIT && i >= ahead) ahead = ws_restore_ahead_fetch(c, n, i);
  rc = ws_revert_and_note(f, c[i].path, c[i].kind);
  if (ws_heap_stopped) {
   left = ws_files_unreached(c, n, 0, seen, ns);
   break;
  }
  if (!ws_list_has(seen, ns, c[i].path)) ws_list_push(&seen, &ns, &sc, ws_strdup(c[i].path));
  if (rc == WS_REVERT_KEPT && !ws_list_has(kept, nk, c[i].path)) {
   ws_list_push(&kept, &nk, &kc, ws_strdup(c[i].path));
   if (c[i].kind == WPE_CK_SAVED_BY_YOU) saved++;
  }
  else if (rc != 0 && rc != WS_REVERT_KEPT && !ws_list_has(bad, nb, c[i].path))
   ws_list_push(&bad, &nb, &bc, ws_strdup(c[i].path));
 }
 ws_restore_ahead_drop();
 if (left == 0) ws_left_folders_go(f);
 ws_ways_end(f, &bad, &nb, &bc);
 wpe_ai_wait_scope_leave(&scope);
 *not_reverted = nb + nk + met;            /* a revert that failed or kept a file is no answer */
 ws_revert_bad = nb;
 if (left > 0) ws_say_not_reverted(f, left);
 if (ck_back_way == WS_BACK_REVERTED) ws_back_say_done(f, ns - nb - nk, ck_kept.n - (ns - nb - nk));
 else if (left == 0 || nb > 0 || nk > 0) ws_say_last_line(f, nb, nk + met - saved, unseen, saved);     /* never "ALL changes reverted" over files a stop left */
 ws_heap_say(f);
 wpe_ai_free_list(bad, nb);
 wpe_ai_free_list(kept, nk);
 wpe_ai_free_list(seen, ns);
 wpe_ai_trace("changeset revert all failed=%d kept=%d left=%d", nb, nk + met, left);
 return left;
}

/** ws_kept_kind_by_his_word - He said that this file is to go back, whoever changed it: the kind that does it. */
static WpeCkVerdictKind ws_kept_kind_by_his_word(const char *path)
{
 const WpeKeptFile *k = wpe_kept_find(&ck_kept, path);

 if (k && k->what == WPE_KEPT_MADE) return WPE_CK_CREATED;
 return k && k->what == WPE_KEPT_REMOVED ? WPE_CK_REMOVED : WPE_CK_STAYED;
}

/**
 * ws_revert_one_file - Revert one file the user answered "n" for, as a family of its own.
 * @f: any window of the editor; @path/@kind: the file and what the record says about it.
 * Return: as ws_revert_path.
 *
 * A question stands between the files of the file-by-file review, so each file is its own wait: an Esc
 * for one file does not refuse the next one's question.
 */
static int ws_revert_one_file(FENSTER *f, const char *path, WpeCkVerdictKind kind)
{
 WpeAiWaitScope scope;
 char **bad = NULL;
 int rc, nb = 0, bc = 0;

 if (kind == WPE_CK_BITS_DOUBT) kind = WPE_CK_BITS;
 if (wpe_ckrec_kind_asks(kind)) kind = ws_kept_kind_by_his_word(path);
 wpe_ai_wait_scope_enter(&scope, &ws_words_revert, 0);
 ws_ways_begin();
 ws_one_answer = 1;
 rc = ws_revert_and_note(f, path, kind);
 ws_one_answer = 0;
 ws_ways_end(f, &bad, &nb, &bc);
 wpe_ai_wait_scope_leave(&scope);
 wpe_ai_free_list(bad, nb);
 return nb > 0 ? -1 : rc;
}

/**
 * ws_read_kept_file_key - The key that answers the line about a file the
 * review leaves alone.
 * @f: any window of the editor.
 *
 * A question of its own: only a key pressed after the line was shown reads.
 * Return: the key, upper case.
 */
static int ws_read_kept_file_key(FENSTER *f)
{
 WpeAsk ask = WPE_ASK("review-kept-file");
 WpeAiQuestion is = { .any_key = 1, .part = 1, .in_text = 1 };

 ws_ask_settle(f, &ask);
 wpe_ai_question_opens_in_messages(f);
 wpe_ai_question_is(&is);
 wpe_ai_question_rows_from(ws_review_first_row);
 wpe_ai_question_can_wait();          /* as the questions about the other files */
 for (;;) {
  int k = ws_review_key(&ask);

  if (k == WPE_ESC || k == WPE_AI_KEY_ELSEWHERE || k == 13 || k == '\r' || k == '\n' || (k >= ' ' && k < WPE_KEY_BASE))
   return k;                           /* a click, Tab or a new size of the screen is not his word to go on */
 }
}

/**
 * ws_ask_file_by_file - Ask about each file in turn: keep it or revert it.
 * @f: any window of the editor; @c/@n: the rows; @unseen: the places not seen.
 * Return: how many files were kept or never asked about.
 */
static int ws_ask_file_by_file(FENSTER *f, ws_change *c, int n, int unseen, int *never_asked, int *later)
{
 char **seen = NULL, line[1400];
 int ns = 0, sc = 0, bad = 0, nk = 0, left = 0, kept = 0, i, named, bits, saved = 0;
 ws_remains_forget();                        /* what an earlier answer could not put back is a row again */
 for (i = 0; i < n; i++) {
  WpeAsk ask = WPE_ASK("review-file");
  WpeAiQuestion is = { .yes = "YN", .part = 1, .say_keys = ws_file_say_keys, .self = f, .in_text = 1 };    /* n takes the change away: it waits like y */
  bits = c[i].kind == WPE_CK_BITS || c[i].kind == WPE_CK_BITS_DOUBT;
  if (bits ? ws_bits_are_back(c[i].path) : ws_list_has(seen, ns, c[i].path)) continue;      /* his n for the text may have brought them */
  ws_list_push(&seen, &ns, &sc, ws_strdup(c[i].path));
  if (wpe_ckrec_kind_is_kept(c[i].kind) && !wpe_ckrec_kind_asks(c[i].kind)) {
   wpe_ckrec_kept_question(line, sizeof line, c[i].kind, ws_path_under_root(c[i].path, ck_dir));
   ws_say_kept_file(f, line);
   if (c[i].kind == WPE_CK_SAVED_BY_YOU) saved++;
   else nk++;
   named = ws_read_kept_file_key(f);
   if (named == WPE_ESC || named == WPE_AI_KEY_ELSEWHERE) { left = ws_files_left(c, n, i, seen, ns); break; }
   ws_answered_add(c[i].path);
   continue;
  }
  /* the question names the file the way its row does, so it fits the
     Messages window at its narrowest and the y/n hint stays visible */
  if (wpe_ckrec_kind_asks(c[i].kind))
   wpe_ckrec_asks_question(line, sizeof line, c[i].kind, ws_path_under_root(c[i].path, ck_dir));
  else if (bits)
   WPE_FMT_SHOWN(line, "%s ?  y = keep  n = revert  (its mode)", ws_path_under_root(c[i].path, ck_dir));
  else
   WPE_FMT_SHOWN(line, "keep %s ?  y = keep  n = revert",
                 ws_path_under_root(c[i].path, ck_dir));
  ws_say_file_question(f, line);
  ws_ask_settle(f, &ask);
  wpe_ai_question_opens_in_messages(f);
  wpe_ai_question_is(&is);
  wpe_ai_question_rows_from(ws_review_first_row);
  wpe_ai_question_can_wait();
  for (;;) {
   int kk = ws_review_key(&ask);

   if (kk == 'Y') { kept++; ws_answered_add(c[i].path); break; }
   if (kk == 'N') {
    if (ws_revert_one_file(f, c[i].path, c[i].kind) != 0) bad++;
    break;
   }
   /* Esc backs out of the question the way it backs out of the review: this
      file and those not asked about wait for later, what he answered stands. */
   if (kk == WPE_ESC || kk == WPE_AI_KEY_ELSEWHERE) { left = ws_files_left(c, n, i, seen, ns); break; }
  }
  if (left) break;
 }
 wpe_ai_free_list(seen, ns);
 if (left) ws_say_kept_unseen(f, left);
 if (bad > 0 || nk > 0 || saved > 0) ws_say_last_line(f, bad, nk, unseen, saved);
 ws_heap_say(f);
 wpe_ai_message("[AI] file-by-file review done", f);
 wpe_ai_trace("changeset file-by-file failed=%d", bad);
 *never_asked = left + bad;               /* a file never asked about, or one whose revert failed, is no answer */
 *later = left;
 return kept;
}

/* What the review's answer came to: the review is over, or the keys wait for another answer. */
#define WS_REVIEW_DONE   0
#define WS_REVIEW_AGAIN  1
#define WS_REVIEW_LATER  2       /* he left it for later: nothing is answered */

/**
 * ws_review_commit - Ask for the commit message and commit what the review listed.
 * @f: any window of the editor; @c/@n: the rows.
 * Return: WS_REVIEW_DONE when the commit was made, WS_REVIEW_AGAIN for a `c` that made none.
 *
 * What the user gets: Esc at the message, an empty message, a refusal and a stopped hook leave the
 * review open, with its keys, instead of ending it as if every change had been kept.  The words
 * typed are kept for the next `c`.
 */
static int ws_review_commit_asked(FENSTER *f, ws_change *c, int n);
static int ws_review_commit(FENSTER *f, ws_change *c, int n)
{
 WpeAiWaitScope family;
 int again;

 /* The commit is one thing he started with c: asking git who he is, the message, the check of git's settings,
    the stage, the hooks and the apply are its steps, and one Esc stops them all (the step's own box speaks). */
 wpe_ai_wait_scope_enter(&family, &ws_words_commit, WPE_AI_WAIT_SILENT);
 again = ws_review_commit_asked(f, c, n);
 wpe_ai_wait_scope_leave(&family);
 return again;
}

/**
 * ws_review_commit_asked - The steps of the commit, inside its family.
 * @f/@c/@n: as ws_review_commit.
 * Return: as ws_review_commit.
 */
static int ws_review_commit_asked(FENSTER *f, ws_change *c, int n)
{
 char *whose = wpe_ai_git_identity_of_project(f), line[WPE_AI_REFUSAL_LINE_MAX];
 int confirmed;

 if (wpe_ai_wait_scope_stopped_by_key()) {         /* Esc in the question of who he is: no commit is begun */
  free(whose);
  wpe_ai_message("[AI] commit stopped, nothing was committed", f);
  wpe_ai_trace("changeset not committed");
  return WS_REVIEW_AGAIN;
 }
 if (whose && WPE_FMT_SHOWN(line, "   %s", whose) != WPE_FMT_FAILED) {
  wpe_ai_message("[AI] it commits as (from this project):", f);      /* a line of Messages is one row: the person has one of its own */
  wpe_ai_message(line, f);
 }
 free(whose);
 confirmed = e_add_arguments(ws_commit_msg, sizeof ws_commit_msg, "Commit message", f, 0, AltB, NULL);

 /* However he left the dialog, it was his act: what the commit asks next, and the review that comes back
    after an Esc or an empty message, open for him and not behind a key he does not know he owes. */
 wpe_ai_question_acted();
 if (!confirmed) {
  wpe_ai_message("[AI] not committed", f);
  return WS_REVIEW_AGAIN;
 }
 if (!ws_commit_msg[0]) {
  wpe_ai_message("[AI] not committed: the message is empty", f);
  return WS_REVIEW_AGAIN;
 }
 return ws_commit_changeset(f, c, n, ws_commit_msg) == WS_COMMIT_MADE ? WS_REVIEW_DONE : WS_REVIEW_AGAIN;
}

static int ws_left_by_esc;            /* the last review was left for later with Esc */

/** ws_kept_answered_out - Take the files he answered for out of a review an earlier editor left, on disk too. */
static void ws_kept_answered_out(FENSTER *f)
{
 int i, to = 0;

 if (ws_answered_n == 0) return;
 for (i = 0; i < ck_kept.n; i++) {
  if (ws_answered_holds(ck_kept.file[i].path)) free(ck_kept.file[i].path);
  else ck_kept.file[to++] = ck_kept.file[i];
 }
 ck_kept.n = to;
 ws_kept_write(f, WS_LOOK_KEEP_ALL);
}

/** wpe_ai_changeset_left - See we_ai.h. */
int wpe_ai_changeset_left(void) { return ws_left_by_esc; }

/**
 * ws_review_leaves - His Esc leaves the review for later, whoever opened it.
 * @f: any window of the editor.
 *
 * What the user gets: Esc takes nothing away.  Only a keeps, only r reverts;
 * the review waits on the bottom row until he answers it, and r still puts
 * his files back then.
 */
static int ws_review_leaves(FENSTER *f)
{
 ws_left_by_esc = 1;
 if (ck_mode == WS_CK_KEPT) ws_kept_answered_out(f);
 else ck_kept_current = 0;             /* what he answered leaves the list on disk too, at the next keep */
 wpe_ai_message("[AI] left for later: nothing more was kept or reverted", f);
 wpe_ai_trace("changeset review left");
 return WS_REVIEW_LATER;
}

/** ws_back_bits_words - How a file stands of which only the bits were reverted. */
static const char *ws_back_bits_words(const WpeKeptFile *k)
{
 WpeSeen look;
 mode_t now;

 if (!ws_bits_object_now(k->path, &now, &look)) return " (changed since: r leaves it)";
 if ((long)now == k->mode) return " (done)";
 return (long)now == k->left ? " (its mode)" : " (changed since: r leaves it)";
}

/** ws_back_show - The files of the way back, a row for each, and its keys. */
static void ws_back_show(FENSTER *f)
{
 int i, reverted = ck_back_way == WS_BACK_REVERTED;
 char line[WPE_PATH_SIZE + 64];

 wpe_ai_message(reverted ? "[AI] you reverted these:" : "[AI] you brought these back:", f);
 for (i = 0; i < ck_kept.n; i++) {
  WsIdent now;
  WsKeptNow stands = ws_kept_judge(&ck_kept.file[i], &now);
  const char *how = stands == WS_KEPT_AS_LEFT ? "" : stands == WS_KEPT_BACK ? " (done)" : " (changed since: r leaves it)";

  if (ck_kept.file[i].what == WPE_KEPT_BITS) how = ws_back_bits_words(&ck_kept.file[i]);

  WPE_FMT_SHOWN(line, "   %s%s", ws_path_under_root(ck_kept.file[i].path, ck_dir), how);
  wpe_ai_message(line, f);
 }
 wpe_asktext_begin();
 ws_say_answers(f, reverted ? "   r = bring them back" : "   r = REVERT them again", "R");
 ws_say_answers(f, "   Esc = leave them so", "");
}

/**
 * ws_hook_touched_turn - The way back was taken: whose are the hooks among its files now?
 * @c/@n: its rows; @brings_back: 1 when it brought the assistant's work back, 0 when it reverted that again.
 *
 * What the user gets: a hook of the assistant's that r brought back is not given his network and home, as before
 * the revert; one that is reverted again is his.
 */
static void ws_hook_touched_turn(const ws_change *c, int n, int brings_back)
{
 WpeAiWaitScope scope;
 int incomplete = 0;

 if (brings_back) {
  wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
  free(ws_mark_rows(c, n, &incomplete));       /* it notes the ones git runs */
  wpe_ai_wait_scope_leave(&scope);
 } else ws_hook_touched_forget_rows(c, n);
 wpe_ai_trace("changeset hooks of the assistant that wait for a commit: %d", (int)ws_hook_touched.n);
}

/**
 * ws_back_review - He opened the way back from his revert: r takes it, Esc leaves things as they are.
 * @f: any window of the editor.
 *
 * What the user gets: a revert of everything is not the end of the assistant's
 * work.  A file that he or another program wrote since is named and left
 * alone, as in every review.
 */
static void ws_back_review(FENSTER *f)
{
 WpeAsk ask = WPE_ASK("review");
 WpeAiQuestion is = { .yes = "R", .in_text = 1 };
 ws_change *c = NULL;
 int n = 0, not_done = 0, brings_back;

 ws_ids_forget();
 ws_collect_changes(&c, &n);
 ws_back_show(f);
 ws_ask_settle(f, &ask);
 wpe_ai_trace("changeset review settled");
 wpe_ai_question_opens_in_messages(f);
 wpe_ai_question_is(&is);
 wpe_ai_question_can_wait();
 for (;;) {
  int k = ws_review_key(&ask);

  if (k == WPE_AI_KEY_ELSEWHERE || k == WPE_ESC) break;
  if (k != 'R') continue;
  brings_back = ck_back_way == WS_BACK_REVERTED;
  ws_half_forget();      /* what an earlier answer settled is no half file of this way back */
  ws_back_cut = 0;
  if (ws_stands_store(f) != 0) break;
  (void)ws_revert_all(f, c, n, 0, &not_done);
  ws_hook_touched_turn(c, n, brings_back);
  if (!ws_back_begin(f)) ws_stands_drop();
  (void)ws_review_unsettled(f);      /* names a file the write left half written */
  break;
 }
 ws_free_changes(c, n);
}

/* The review's keys in one line for the bottom row, and the form for a narrow screen. */
#define WS_REVIEW_KEYS_LINE  "The review: a = keep all, r = REVERT all, f = file by file, Esc = later"
#define WS_REVIEW_KEYS_SHORT "a keep, r revert, f by file, Esc later"
#define WS_REVIEW_KEYS_COLS  74

/** ws_review_say_keys - A key the review does not know: the bottom row says the ones it does, until his next key. */
static void ws_review_say_keys(void *self)
{
 static const WpeRowKey keys[] = {
  { "a = keep", 'a', 0, 1 }, { "r = REVERT", 'r', 0, 1 }, { "f = file", 'f', 0 }, { "Esc = later", WPE_ESC, 0 }
 };
 static const WpeRowKey short_keys[] = {
  { "a keep", 'a', 0, 1 }, { "r revert", 'r', 0, 1 }, { "f by file", 'f', 0 }, { "Esc later", WPE_ESC, 0 }
 };
 const char *line = MAXSCOL >= WS_REVIEW_KEYS_COLS ? WS_REVIEW_KEYS_LINE : WS_REVIEW_KEYS_SHORT;

 e_row_keys(WS_REVIEW_KEYS_LINE, keys, E_ROW_KEYS_N(keys));
 e_row_keys(WS_REVIEW_KEYS_SHORT, short_keys, E_ROW_KEYS_N(short_keys));
 wpe_ai_flash((FENSTER *)self, line);
 wpe_ai_trace("changeset review says its keys");
}

/**
 * ws_review_leaves_unsettled - He kept all, and a file may be half written: keep the others, leave the review for it.
 * @f: any window of the editor; @c/@n: the rows.
 *
 * What the user gets: the files that are whole are answered and not asked about again; the half one stays in the
 * review with its old text, for f.
 */
static int ws_review_leaves_unsettled(FENSTER *f, const ws_change *c, int n)
{
 int i;

 for (i = 0; i < n; i++) {
  const WpeKeptFile *k = wpe_kept_find(&ck_kept, c[i].path);

  if (k && !ws_half_is(c[i].path) && !ws_kept_may_be_half(k)) ws_answered_add(c[i].path);
 }
 return ws_review_leaves(f);
}

/** ws_review_question_open - The review's rows are in Messages: from here on his keys answer them.  @is: what the question reads. */
static void ws_review_question_open(FENSTER *f, WpeAsk *ask, const WpeAiQuestion *is)
{
 ask->series = wpe_ai_question_unasked();    /* what he typed before it was drawn is his task's: none is dropped */
 ws_ask_settle(f, ask);
 wpe_ai_trace("changeset review settled");   /* a key typed after this line is read as the answer */
 wpe_ai_question_opens_in_messages(f);
 wpe_ai_question_is(is);
 wpe_ai_question_can_wait();
 wpe_ai_question_rows_from(ws_review_first_row);
 wpe_ai_question_show_rows();
}

/**
 * ws_review_answer - Wait for the user's answer to the review and carry it out.
 * @f: any window of the editor; @c/@n: the rows; @unseen: the places not seen; @kept: receives how many were kept.
 * Return: WS_REVIEW_DONE, WS_REVIEW_AGAIN when the review is to be built and shown again, or WS_REVIEW_LATER.
 */
static int ws_review_answer(FENSTER *f, ws_change *c, int n, int unseen, int *kept)
{
 WpeAsk ask = WPE_ASK("review");
 WpeAiQuestion is = { .yes = ck_mode == WS_CK_GIT ? "ARFC" : "ARF", .say_keys = ws_review_say_keys, .self = f, .in_text = 1 };
 *kept = 0;
 ws_review_question_open(f, &ask, &is);
 for (;;) {
  int k = ws_review_key(&ask);

  if (k == WPE_AI_KEY_ELSEWHERE) return WS_REVIEW_LATER;
  if (k == WPE_ESC) return ws_review_leaves(f);
  if (k == 'A') {
   *kept = n;
   wpe_ai_message("[AI] changes kept", f);
   wpe_ai_trace("changeset keep all");
   return ws_ck_settle_kept(f) ? WS_REVIEW_DONE : ws_review_leaves_unsettled(f, c, n);
  }
  if (k == 'R') {
   int not_reverted = 0;

   if (ws_revert_all(f, c, n, unseen, &not_reverted) > 0) {   /* stopped: the review is read and shown again */
    wpe_ai_question_acted();                                  /* by his Esc: it comes back for him */
    return WS_REVIEW_AGAIN;
   }
   /* A revert that failed, or a file that may be half written: no way back takes the place of the old texts. */
   if (ws_review_unsettled(f) > 0 || ws_revert_bad > 0) return ws_review_leaves(f);
   if (not_reverted == 0) ws_ck_settle();
   if (not_reverted == 0) ws_hook_touched_forget_rows(c, n);
   return WS_REVIEW_DONE;
  }
  if (k == 'F') {
   int never_asked = 0, later = 0, opened;

   *kept += ws_ask_file_by_file(f, c, n, unseen, &never_asked, &later);
   opened = ws_opened_look(f);
   if (later > 0) return ws_review_leaves(f);
   if (opened) {                      /* what is in the folder was never shown to him */
    wpe_ai_question_acted();
    return WS_REVIEW_AGAIN;
   }
   if (never_asked > 0 || !ws_ck_settle_kept(f)) return ws_review_leaves(f);      /* a revert failed, or one is half */
   return WS_REVIEW_DONE;
  }
  if (k == 'C' && ck_mode == WS_CK_GIT) {
   if (ws_review_commit(f, c, n) == WS_REVIEW_AGAIN) return WS_REVIEW_AGAIN;
   if (ws_review_unsettled(f) > 0) return ws_review_leaves(f);      /* not in the commit, and owed its old text */
   ws_ck_settle();
   *kept = n;
   return WS_REVIEW_DONE;
  }
 }
}

/**
 * ws_review_empty - Say that a round of the review found nothing to answer.
 * @f: any window of the editor; @unseen: the places not seen.
 */
static void ws_review_empty(FENSTER *f, int unseen)
{
 ws_say_unseen(f, unseen);
 if (unseen) wpe_ai_trace("changeset empty unknown=%d", unseen);
 else        wpe_ai_trace("changeset empty");
}

/**
 * ws_review_round_ends - Say whether a round of the review's build is the one to show.
 * @c/@n: the rows just built, whose files were read before their diffs; @final: no round is left.
 * Return: 1 when the round is settled (both reads agree on the same files) or it was the last,
 * where a file that still differs, or was not read first, is marked as changing; else 0.
 */
static int ws_review_round_ends(const ws_change *c, int n, int final)
{
 int covered = ws_ids_cover(c, n);
 int differ = ws_review_idents_differ(final);

 if (covered && !differ) return 1;
 if (!final) return 0;
 ws_ids_mark_unread(c, n);
 return 1;
}

/**
 * ws_review_rows_settled - Build the review's rows until the files they name stood still while it was built.
 * @c/@n/@unseen: receive the rows and the places not seen; @marks/@facts_incomplete: receive the
 * rows' marks when they were made here (git mode), else NULL.
 *
 * What the user gets: in git mode every listed file is read before its row's diff is built
 * and again after, so what is shown and what `c` commits are the same bytes.  The rows are not
 * known before the first diff, so the first build only says which files to read; the next one
 * reads them first.  A round is settled when it names the same files and both reads agree;
 * otherwise the rows are built again, at most WS_ROW_READ_TRIES times after that first build,
 * and a file that still differs is said as changing and not committed.
 */
static void ws_review_rows_settled(ws_change **c, int *n, int *unseen, const char ***marks, int *facts_incomplete)
{
 int tries = 0;

 *marks = NULL;
 ws_ids_forget();
 for (;;) {
  int primed = ws_ids_n > 0;

  ws_collect_changes(c, n);
  *unseen = wpe_ckrec_unseen(ck_rec);
  if (*n == 0 || ck_mode != WS_CK_GIT) return;
  *marks = ws_mark_rows(*c, *n, facts_incomplete);
  if (primed && ws_review_round_ends(*c, *n, ++tries >= WS_ROW_READ_TRIES)) return;
  free(*marks);
  *marks = NULL;
  ws_review_idents(*c, *n);   /* what the next build is read against, before its diffs */
  ws_free_changes(*c, *n);
 }
}

/* The last look at the changes found nothing, and the review it stands for has not been read yet. */
static int ws_looked_empty = 0;

/** ws_count_files - How many files the rows are about: a file has a row for each hunk. */
static int ws_count_files(const ws_change *c, int n)
{
 int i, j, files = 0;

 for (i = 0; i < n; i++) {
  for (j = 0; j < i; j++) if (strcmp(c[j].path, c[i].path) == 0) break;
  if (j == i) files++;
 }
 return files;
}

/**
 * ws_look_enter - Begin the wait of a look.
 * @scope: the level; @keep: WS_LOOK_*.
 *
 * What the user gets: a look while he works says on the status row that it lasts, and keeps what he
 * types.  The one made while the editor ends shows a box after a second, and Esc or a second Alt-X
 * leaves at once.
 */
static void ws_look_enter(WpeAiWaitScope *scope, int keep)
{
 if (keep == WS_LOOK_KEEP_ALL) wpe_ai_wait_scope_enter(scope, &ws_words_leaving, 0);
 else wpe_ai_wait_scope_enter(scope, &ws_words_round, WPE_AI_WAIT_SILENT | WPE_AI_WAIT_ROW);
}

/** ws_look_cut - Was the look stopped before its end?  Its rows are not all of them, so they are no list to keep. */
static int ws_look_cut(const WpeAiWaitScope *scope)
{
 return scope->outcome == WPE_AI_WAIT_STOPPED || scope->outcome == WPE_AI_WAIT_ENDING;
}

/**
 * ws_kept_complete - The list was made when the run ended: copy the old texts that are still missing.
 * @f: any window of the editor; @keep: WS_LOOK_KEEP_SOON or WS_LOOK_KEEP_ALL.
 * Return: as ws_look.
 */
static int ws_kept_complete(FENSTER *f, int keep)
{
 WpeAiWaitScope scope;

 if (ws_kept_pending() > 0 || (ck_kept_unwritten && ck_kept.n > 0)) {
  ws_look_enter(&scope, keep);
  ws_kept_write(f, keep);
  ws_look_was_cut = ws_look_cut(&scope);
  wpe_ai_wait_scope_leave(&scope);
 } else ws_kept_tells_all();          /* the run may have ended since the list was written */
 return ck_kept.n > 0 || ck_look_unknown > 0;
}

/* Why the last round or look did not see everything, or WPE_CK_WHY_NONE; how many places it could not open; and
   how many the review he read last named. */
static WpeCkWhy ck_unread_why = WPE_CK_WHY_NONE;
static int      ck_unread_places;

/** ws_note_was_there - Did the checkpoint already fail to reach this place? */
static int ws_note_was_there(const WpeCkNote *now)
{
 const WpeCkNote *then;
 int i, n = wpe_ckrec_notes(ck_rec, WPE_CK_THEN, &then);

 for (i = 0; i < n; i++)
  if (then[i].where && now->where && strcmp(then[i].where, now->where) == 0) return 1;
 return 0;
}

/**
 * ws_round_unread - Judge the round just built: is there something it did not see and another round may see?
 *
 * A git that was stopped, did not answer or did not start says nothing about
 * the files, so its silence is never "nothing changed".  A place that cannot
 * be opened now and could at the checkpoint is the run's doing, and he may
 * open it.  A place the checkpoint could not reach either is as it always was.
 */
static void ws_round_unread(void)
{
 const WpeCkNote *now;
 int i, n = ck_rec ? wpe_ckrec_notes(ck_rec, WPE_CK_NOW, &now) : 0;

 ck_unread_why = WPE_CK_WHY_NONE;
 ck_unread_places = 0;
 for (i = 0; i < n; i++) {
  WpeCkWhy why = now[i].why;

  if (why == WPE_CK_WHY_STOPPED || why == WPE_CK_WHY_TOOL || why == WPE_CK_WHY_SANDBOX) {
   ck_unread_why = why;
   ck_unread_places = 0;
   return;
  }
  if ((why == WPE_CK_WHY_REFUSED || why == WPE_CK_WHY_ROOT_REPLACED) && !ws_note_was_there(&now[i])) {
   ck_unread_why = why;
   ck_unread_places++;
  }
 }
}

/** ws_round_git_silent - Did git not say everything in the round just built? */
static int ws_round_git_silent(void)
{
 return ck_unread_why != WPE_CK_WHY_NONE && ck_unread_places == 0;
}

/**
 * ws_kept_add_since - Put what a later look found beside the list.
 * @c/@n: the rows of the look.  Return: how many files were added.
 *
 * What the user gets: a file that was written when the run was over, an engine's last words or his own, is named at
 * the next start too, "by it or by you": r leaves it and f asks.
 */
static int ws_kept_add_since(const ws_change *c, int n)
{
 int i, added = 0;

 for (i = 0; i < n; i++) {
  WpeKeptFile k;

  if (wpe_kept_find(&ck_kept, c[i].path) || !wpe_openrun_written_since(c[i].path, ck_look_since)) continue;
  if (!ck_kept.root) {
   if (wpe_kept_begin(&ck_kept, ck_rdir) != 0) break;
   ws_kept_stopped(&ck_kept);
  }
  ws_kept_entry(&c[i], &k);
  k.asks = 1;                        /* the engine could write it, and so could he */
  if (wpe_kept_add(&ck_kept, &k) == 0) added++;
 }
 return added;
}

/**
 * ws_look - Look at what the run changed, without a box and without reading a key.
 * @f: any window of the editor; @keep: whether to keep the review on disk for the next start too, and how
 * (WS_LOOK_*).
 * Return: 1 when there is something to review (a change, or a place not seen), else 0.
 */
static int ws_look(FENSTER *f, int keep)
{
 WpeAiWaitScope scope;
 ws_change *c = NULL;
 int n = 0, unseen;

 ws_looked_empty = 0;
 ws_look_was_cut = 0;
 if (!ck_mode)
  return 0;
 if (ws_cut.waits)
  return 1;                          /* its own file keeps it on disk; git is asked when he opens the review */
 if (keep != WS_LOOK_ONLY && ck_kept_current && !ck_look_again)
  return ws_kept_complete(f, keep);
 ws_look_enter(&scope, keep);
 ws_ids_forget();
 ws_names_only = 1;
 ws_collect_changes(&c, &n);        /* built once: the review he opens reads the files until they stand still */
 ws_names_only = 0;
 unseen = wpe_ckrec_unseen(ck_rec);
 ws_round_unread();
 ws_look_silent = ws_round_git_silent();
 if (ws_look_silent || unseen > 0) ws_open_rests = 0;      /* a look that did not see all says nothing for the next editor */
 if (keep != WS_LOOK_ONLY && ck_look_again) {
  ck_look_again = 0;               /* the list says how the turn left the files: what was written after it is judged by it */
  if (ws_kept_add_since(c, n) > 0) {
   ws_kept_say_open();
   ws_kept_write(f, keep);
  }
  ws_kept_tells_all();             /* and the run is over now */
 } else if (keep != WS_LOOK_ONLY && ck_mode != WS_CK_KEPT && !ws_look_cut(&scope) &&        /* a kept review is on disk already */
     !(ws_round_git_silent() && ck_kept.n > 0)) {        /* what git did say before is more than its silence */
  ws_kept_take(f, c, n, keep);
  if (ws_round_git_silent() || wpe_child_rest_of_commands() > 0)
   ck_kept_current = 0;                                  /* another look may see more: a program of the run still writes */
 }
 ws_look_was_cut = ws_look_cut(&scope);
 wpe_ai_wait_scope_leave(&scope);
 ck_look_files = ws_count_files(c, n);
 ck_look_unknown = unseen;
 ws_free_changes(c, n);
 wpe_ai_trace("changeset looked n=%d unknown=%d", n, unseen);
 ws_looked_empty = (n == 0 && unseen == 0);
 return !ws_looked_empty;
}

/** wpe_ai_changeset_has_rows - See we_ai.h. */
int wpe_ai_changeset_has_rows(void)
{
 return ws_look(NULL, WS_LOOK_ONLY);
}

static void ws_kept_rest_turn(void *data);

/** ws_kept_rest_due - Old texts are still missing from the folder: a turn of the key loop copies the next ones. */
static void ws_kept_rest_due(void)
{
 if (ck_kept_current && ws_kept_pending() > 0)
  (void)wpe_paint_at_every_turn(ws_kept_rest_turn, NULL, "the old texts of the review that waits");
}

/**
 * ws_kept_rest_turn - Copy the next old texts git still holds, and ask for another turn while some are missing.
 *
 * What the user gets: after a run that changed hundreds of files he works on at once, and a kill a
 * moment later finds every old text on disk.  When git gives none the quit tries again.
 */
static void ws_kept_rest_turn(void *data)
{
 int had = ws_kept_pending();

 (void)data;
 if (!ck_kept_current || had == 0 || !WpeEditor) return;
 (void)ws_kept_complete(e_window_top(WpeEditor), WS_LOOK_KEEP_SOON);
 if (ws_kept_pending() < had) ws_kept_rest_due();
}

/* ---- the files between two turns of a hosted engine ----
   The engine lives on between two turns and may write; so may his git, or any other program.  Nobody can
   tell whose a change is, so none is claimed for the engine and none is in a review.  The files are looked
   at as the turn ends and again as the next one takes its checkpoint, and what differs is named once. */

static WpeRest       ws_rest;
static unsigned long ws_rest_serial;     /* the checkpoint the turn wrote under; 0 when nobody looked */

/** ws_rest_forget - No list stands: nothing is said from it. */
static void ws_rest_forget(void)
{
 wpe_rest_free(&ws_rest);
 ws_rest_serial = 0;
}

/**
 * ws_rest_take - List the files that are not as the last commit has them, and look at each.
 * Return: 0, or -1 when git did not name them all (@r is empty then).
 */
static int ws_rest_take(WpeRest *r)
{
 static const char *const lists[] = {
  "diff --relative --name-only --no-renames --ignore-submodules=dirty -z HEAD -- .",
  "ls-files --others --exclude-standard -z -- ."
 };
 char **names;
 size_t l;
 int i, n, bad = 0;

 memset(r, 0, sizeof *r);
 for (l = 0; l < sizeof lists / sizeof lists[0] && !bad; l++) {
  if (ws_git_list(lists[l], &names, &n, WS_GITQ_REST) != WS_GIT_YES) { bad = 1; break; }
  for (i = 0; i < n && !bad; i++) {
   if (wpe_own_path_passes(ck_dir, ws_path_under_root(names[i], ck_dir))) continue;
   bad = wpe_rest_add(r, names[i]) != 0;
  }
  wpe_ai_free_list(names, n);
 }
 if (bad) wpe_rest_free(r);
 wpe_rest_done(r);
 return bad ? -1 : 0;
}

/**
 * ws_rest_refresh - The editor itself changed this file for him: it is as he knows it.
 *
 * What the user gets: a file he saved or put back with r is not named to him as changed by somebody.
 */
static void ws_rest_refresh(const char *path)
{
 if (ws_rest_serial && wpe_rest_again(&ws_rest, path) != 0)
  ws_rest_forget();                      /* the list is not whole any more */
}

/** wpe_ai_rest_begins - See we_ai.h. */
void wpe_ai_rest_begins(void)
{
 WpeAiWaitScope scope;

 ws_rest_forget();
 if (ck_mode != WS_CK_GIT) return;
 ws_look_enter(&scope, WS_LOOK_ONLY);
 if (ws_rest_take(&ws_rest) == 0) ws_rest_serial = ck_serial;
 wpe_ai_wait_scope_leave(&scope);
 wpe_ai_trace("between two turns begins files=%d", ws_rest_serial ? ws_rest.n : -1);
}

/** wpe_ai_rest_ends - See we_ai.h. */
int wpe_ai_rest_ends(char *line, size_t n)
{
 WpeAiWaitScope scope;
 const char **names = NULL;
 WpeRest now;
 int count = 0;

 (void)wpe_fmt_shown(line, n, "%s", "");
 if (ck_mode == WS_CK_GIT && ws_rest_serial && ws_rest_serial + 1 == ck_serial) {
  ws_look_enter(&scope, WS_LOOK_ONLY);
  if (ws_rest_take(&now) == 0) count = wpe_rest_differs(&ws_rest, &now, &names);
  wpe_ai_wait_scope_leave(&scope);
  if (count > 0) wpe_rest_sentence(line, n, names, count, ck_dir);
  free(names);
  wpe_rest_free(&now);
  wpe_ai_trace("between two turns changed=%d", count);
 }
 ws_rest_forget();
 return count > 0;
}

/** wpe_ai_changeset_keep - See we_ai.h. */
int wpe_ai_changeset_keep(FENSTER *f, int whole)
{
 int rows = ws_look(f, whole ? WS_LOOK_KEEP_ALL : WS_LOOK_KEEP_SOON);

 if (whole) return ws_look_was_cut ? WPE_AI_KEEP_CUT : rows;
 ws_kept_rest_due();
 return rows;
}

/**
 * ws_count_must_wait - Would a look for the count be refused now?
 *
 * What the user gets: a quit he takes back does the running command no harm.  A git that is started while the
 * command holds the workspace is refused, and the refusal would stand in the command's own output, where the
 * assistant reads that it was never started.
 */
static int ws_count_must_wait(void)
{
 return ck_look_files == WS_LOOK_NONE && wpe_contain_command_in_workspace();
}

/** wpe_ai_changeset_files - See we_ai.h. */
int wpe_ai_changeset_files(void)
{
 if (!wpe_ai_changeset_unseen() || ws_count_must_wait()) return 0;
 if (ck_look_files == WS_LOOK_NONE) (void)ws_look(NULL, WS_LOOK_ONLY);
 return ck_look_files;
}

/** wpe_ai_changeset_uncounted - See we_ai.h. */
int wpe_ai_changeset_uncounted(void)
{
 if (!wpe_ai_changeset_unseen()) return 0;
 if (ws_count_must_wait()) return 1;
 return wpe_ai_changeset_files() == 0 && ck_look_unknown > 0;
}

/** wpe_ai_changeset_unkept - See we_ai.h. */
int wpe_ai_changeset_unkept(char *first, size_t sz)
{
 int i, n = 0;

 (void)wpe_fmt_shown(first, sz, "%s", "");
 if (!wpe_ai_changeset_unseen() || ck_mode == WS_CK_KEPT) return 0;
 if (ck_kept.n == 0 && ws_open_stands && ws_open_whole) {      /* no list yet: the next start makes it from the open run's file */
  ws_open_left_say();
  return 0;
 }
 if (ck_kept.n == 0)                     /* no list at all: no memory for it, or git said nothing since the run */
  return ck_look_files > 0 ? ck_look_files : ws_round_git_silent();
 for (i = 0; i < ck_kept.n; i++) {
  const WpeKeptFile *k = &ck_kept.file[i];

  if (!k->lost && !k->pending && !(ck_kept_unwritten && k->what != WPE_KEPT_ALONE)) continue;
  if (n++ == 0) (void)wpe_fmt_shown(first, sz, "%s", ws_path_under_root(k->path, ck_dir));
 }
 return n;
}

/** ws_kept_list_read - Read the kept list of a folder.  Return: 0, or -1 when there is none that is whole. */
static int ws_kept_list_read(const char *folder, WpeKeptList *l)
{
 char path[WPE_PATH_SIZE], *text;
 WpeReadOutcome ro;
 size_t len;
 int rc;

 if (wpe_path_join(path, sizeof path, folder, WPE_KEPT_LEAF) != 0) return -1;
 text = ws_read_before_image(path, &len, &ro);
 if (!text) return -1;
 rc = strlen(text) == len ? wpe_kept_read(l, text) : -1;
 free(text);
 return rc;
}

/* ---- a run that was cut off ----------------------------------------------------------------
   An editor that ended while the assistant worked left the file of the open run (ws_open_begin) and no list.
   The next one takes it up without a question to git, says that it waits, and makes the list when he opens the
   review: from then on it is a kept review like any other. */

#define WS_CUT_WHERE "[AI] The editor ended while the assistant worked here. %s. The copies of your files are in %s"
#define WS_CUT_OTHER_VERSION "Another version of the editor wrote what it left, and this one cannot read it"
#define WS_CUT_NOT_WHOLE     "What it left is damaged and cannot be read"
#define WS_CUT_OTHER_FOLDER  "This folder is not the one it worked in, so no review is made of it"
#define WS_CUT_NOT_WRITTEN   "Its review cannot be offered now, because nothing can be written there (is the disk full?)"
#define WS_CUT_BY_NAME \
 "[AI] what git needs for this run is gone: a file that only a command of the run changed may be missing from this review."
/* What he can do about a run that git could not tell of. */
#define WS_CUT_WHEN_GIT_IS_BACK "when git works again, open it with the key in the bottom row, or at the next start."
#define WS_CUT_WHEN_THERE_IS_ROOM "make room there, then open it with the key in the bottom row, or at the next start."
#define WS_CUT_NO_ROOM            "there was no room to unpack what git needs for it (is the disk full?)"
#define WS_CUT_LEFT_TO_HIM      "/runs names its folder."

/** ws_cut_say - Say once in this session why a run that was cut off is not offered, and where its copies are. */
static void ws_cut_say(FENSTER *f, const char *why, const char *folder)
{
 static char said[WPE_PATH_SIZE];
 char line[WPE_AI_REFUSAL_LINE_MAX + WPE_PATH_SIZE];

 if (strcmp(said, folder) == 0) return;
 WPE_FMT_SHOWN(said, "%s", folder);
 WPE_FMT_SHOWN(line, WS_CUT_WHERE, why, folder);
 wpe_ai_pane_error(f, line);
}

/**
 * ws_cut_name_fits - Does the name the run had for the workspace still lead to it?  Then it is this editor's too.
 *
 * The record spells the files by that name.
 */
static int ws_cut_name_fits(const WpeOpenRun *o)
{
 char real[WPE_PATH_RESOLVED_MAX];

 if (strcmp(o->as, ck_dir) == 0) return 1;
 if (wpe_path_resolve(o->as, real, sizeof real) != WPE_PATH_RESOLVED || strcmp(real, ck_rdir) != 0) return 0;
 return wpe_path_copy(ck_dir, sizeof ck_dir, o->as) == 0;
}

/** What a folder holds for this workspace. */
typedef enum {
 WS_LEFT_NOTHING,      /* no run that was cut off: perhaps a list */
 WS_LEFT_CUT,          /* a run that was cut off, read into ws_cut and ck_rec */
 WS_LEFT_LIST,         /* a kept list, read into ck_kept */
 WS_LEFT_AT_REST,      /* a session that had changed nothing: nobody has anything to answer */
 WS_LEFT_NOT_NOW       /* a run that cannot be offered (its engine lives, it cannot be read) */
} WsLeft;

/** ws_left_at_rest - A session was at rest: its list tells all, and with no file of that name nothing was changed. */
static WsLeft ws_left_at_rest(const char *folder)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(path, sizeof path, folder, WPE_KEPT_LEAF) != 0) return WS_LEFT_NOTHING;
 return lstat(path, &st) != 0 && errno == ENOENT ? WS_LEFT_AT_REST : WS_LEFT_NOTHING;
}

/** ws_folder_pid - The editor that made the checkpoint's folder @folder, named "<time>-<pid>"; 0 for another name. */
static long ws_folder_pid(const char *folder)
{
 const char *leaf = strrchr(folder, '/');
 const char *dash = strchr(leaf ? leaf : folder, '-');

 return dash ? strtol(dash + 1, NULL, 10) : 0;
}

/** ws_cut_hold - The run that was read is of this workspace: hold it with its record, and with the list of its last look. */
static void ws_cut_hold(WpeOpenRun *o, WpeCkRecord *rec, const char *folder)
{
 wpe_ckrec_free(ck_rec);
 ck_rec = rec;
 wpe_ckrec_hold_root(ck_rec, ck_dir);
 wpe_contain_root_set(ck_dir);
 ws_cut_forget();
 ws_cut.run = *o;
 ws_cut.pid = ws_folder_pid(folder);
 ws_cut.waits = 1;
 if (ws_kept_list_read(folder, &ws_cut.seen) == 0 && strcmp(ws_cut.seen.root, ck_rdir) != 0) wpe_kept_free(&ws_cut.seen);
}

/** ws_cut_files - How many files the list of the last look names that are not back as they were; no git is asked. */
static int ws_cut_files(void)
{
 WpeSeen look;
 mode_t bits;
 WsIdent now;
 int i, n = 0;

 for (i = 0; i < ws_cut.seen.n; i++) {
  const WpeKeptFile *k = &ws_cut.seen.file[i];

  if (ws_kept_judge(k, &now) != WS_KEPT_BACK || k->mark[0]) n++;      /* of a closed folder nobody can say that all is back */
  else if (k->what == WPE_KEPT_BITS && (ws_bits_now(k->path, &bits, &look) || ws_bits_folder_now(k->path, &bits, &look)) &&
           (long)bits != k->mode) n++;
 }
 return n;
}

/**
 * ws_cut_judge - May the run that was read be offered here?
 * @f: any window of the editor; @o: the run; @rec: its record; @folder: where it lies; @left: receives an engine
 * that still lives.
 */
static WsLeft ws_cut_judge(FENSTER *f, WpeOpenRun *o, WpeCkRecord *rec, const char *folder, WpeAiLeftReview *left)
{
 WpeSeen now;

 if (o->engine && wpe_journal_program_alive(o->engine, o->engine_start)) {
  left->engine = o->engine;          /* it may still write: nobody can say yet what the run did */
  return WS_LEFT_NOT_NOW;
 }
 if (wpe_seen_look_name(ck_rdir, 0, &now) == 0 && wpe_openrun_same_folder(o, &now, rec) && ws_cut_name_fits(o)) return WS_LEFT_CUT;
 ws_cut_say(f, WS_CUT_OTHER_FOLDER, folder);
 return WS_LEFT_NOT_NOW;
}

/** ws_cut_read - Read the file of an open run in @folder, if there is one of this workspace (as ws_cut_judge). */
static WsLeft ws_cut_read(FENSTER *f, const char *folder, WpeAiLeftReview *left)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 WpeCkRecord *rec;
 WpeOpenRunRead got = WPE_OPENRUN_UNREADABLE;
 WsLeft what = WS_LEFT_NOTHING;
 const char *why;
 WpeSeen made_then;
 WpeOpenRun o;
 size_t len;

 if (wpe_path_join(path, sizeof path, folder, WPE_OPENRUN_LEAF) != 0 || wpe_journal_read(path, &text, &len, &why) != 0)
  return WS_LEFT_NOTHING;
 rec = ws_new_record();
 memset(&made_then, 0, sizeof made_then);
 (void)wpe_seen_look_name(folder, 0, &made_then);      /* the checkpoint made this folder before the run began */
 if (rec) wpe_ckrec_began_with(rec, &made_then);
 memset(&o, 0, sizeof o);
 if (rec && strlen(text) == len) got = wpe_openrun_read(&o, text, ck_rdir, rec);
 free(text);
 if (got == WPE_OPENRUN_READ) {
  ws_open_gone_take(&o, folder);
  if (o.spans > 0) wpe_ckrec_began_by(rec, &o.span[0].from);
  if (o.quiet) what = ws_left_at_rest(folder);
  if (what == WS_LEFT_NOTHING) what = ws_cut_judge(f, &o, rec, folder, left);
 }
 else if (got == WPE_OPENRUN_OTHER_VERSION) ws_cut_say(f, WS_CUT_OTHER_VERSION, folder);
 else if (got == WPE_OPENRUN_UNREADABLE && o.root) ws_cut_say(f, WS_CUT_NOT_WHOLE, folder);
 if (what == WS_LEFT_CUT) {
  ws_cut_hold(&o, rec, folder);
  return what;
 }
 wpe_openrun_free(&o);
 wpe_ckrec_free(rec);
 return what;
}

/**
 * ws_left_read - Read what waits in a folder for this workspace: a run that was cut off, else a kept list.
 *
 * The run leads when both are there: the list is then of an earlier look, and the engine may have written after it.
 * The list says how the run had left the files until then.
 * Return: what it is; WS_LEFT_CUT and WS_LEFT_LIST are held then.
 */
static WsLeft ws_left_read(FENSTER *f, const char *folder, WpeAiLeftReview *left)
{
 WsLeft cut = ws_cut_read(f, folder, left);
 WpeKeptList l;
 int i;

 if (cut != WS_LEFT_NOTHING) return cut;
 if (ws_kept_list_read(folder, &l) != 0) return WS_LEFT_NOTHING;
 if (strcmp(l.root, ck_rdir) != 0) {
  wpe_kept_free(&l);
  return WS_LEFT_NOTHING;
 }
 for (i = 0; i < l.n; i++) l.file[i].pending = 0;      /* without the open run's file nothing of git's is there any more */
 ck_kept = l;
 return WS_LEFT_LIST;
}

/** ws_left_held - Is there a review to answer in what was read? */
static int ws_left_held(WsLeft what)
{
 return what == WS_LEFT_CUT || what == WS_LEFT_LIST;
}

/** ws_left_waits - Would the folder be offered in this workspace?  Only reads, and says nothing. */
static int ws_left_waits(const char *folder)
{
 char path[WPE_PATH_SIZE], *text = NULL;
 WpeCkRecord *rec = NULL;
 WpeKeptList l;
 const char *why;
 WpeOpenRun o;
 size_t len;
 int waits = -1;                     /* no run: the list decides */

 memset(&o, 0, sizeof o);
 if (wpe_path_join(path, sizeof path, folder, WPE_OPENRUN_LEAF) == 0 && wpe_journal_read(path, &text, &len, &why) == 0) rec = ws_new_record();
 if (rec && strlen(text) == len && wpe_openrun_read(&o, text, ck_rdir, rec) == WPE_OPENRUN_READ)
  waits = !(o.engine && wpe_journal_program_alive(o.engine, o.engine_start)) && !(o.quiet && ws_left_at_rest(folder) == WS_LEFT_AT_REST);
 free(text);
 wpe_openrun_free(&o);
 wpe_ckrec_free(rec);
 if (waits >= 0) return waits;
 if (ws_kept_list_read(folder, &l) != 0) return 0;
 waits = strcmp(l.root, ck_rdir) == 0;
 wpe_kept_free(&l);
 return waits;
}

/**
 * ws_left_take - Take what waits in the folder of an editor that is gone.
 *
 * What the user gets: of two editors that start at the same moment one offers the review.  The folder is read
 * once more after the claim, since the other one may have changed it before it let go.
 * Return: 1 when it is this editor's and is held.
 */
static int ws_left_take(FENSTER *f, const WpeCkfRun *run, WpeAiLeftReview *left)
{
 WpeCkfClaim claim;
 WsLeft what = ws_left_read(f, run->path, left);
 int in_use;

 if (what == WS_LEFT_AT_REST) (void)wpe_ckf_drop_asked(run->leaf, &in_use);
 if (!ws_left_held(what)) return 0;
 ws_cut_forget();
 wpe_kept_free(&ck_kept);
 claim = wpe_ckf_claim(run->leaf);
 if (claim == WPE_CKF_NOT_WRITTEN) ws_cut_say(f, WS_CUT_NOT_WRITTEN, run->path);
 return claim == WPE_CKF_CLAIMED && ws_left_held(ws_left_read(f, run->path, left));
}

/** ws_kept_next_image - A number no copy of a kept list has. */
static int ws_kept_next_image(const WpeKeptList *l)
{
 int i, next = 0;

 for (i = 0; i < l->n; i++) if (l->file[i].image >= next) next = l->file[i].image + 1;
 return next;
}

/** ws_cut_images - The number after the last copy the record of the run, or the list of its last look, names. */
static int ws_cut_images(void)
{
 char **names;
 int n = wpe_ckrec_held_names(ck_rec, &names), i, image, next = ws_kept_next_image(&ws_cut.seen);

 for (i = 0; i < n; i++)
  if (wpe_ckrec_may_restore(ck_rec, names[i], &image) && image >= next) next = image + 1;
 if (n > 0) wpe_ai_free_list(names, n);
 return next;
}

/** ws_cut_begin - The folder is named (ck_leaf, ck_snapdir): give the checkpoint the state it had in the other editor. */
static void ws_cut_begin(void)
{
 int cap = 0;

 ck_n = ws_cut_images();
 ws_list_push(&ck_dirs, &ck_dirs_n, &cap, ws_strdup(ck_dir));
 ws_mode_names_read();
 ws_bits_read_back();
 ws_folders_read_back();
 if (ws_cut.run.ref) WPE_FMT_SHOWN(ck_ref, "%s", ws_cut.run.ref);
 ws_open_stands = 0;
 ws_open_run_over = 1;               /* the list ends the file, once it is whole */
}

/* The line that makes the checkpoint's store again in the room of its start: the pack the other editor left is
   unpacked into the object folder, and the index is read from the commit.  A git that knows the repository and cannot
   go on ends the line with a number that says where: at the pack, at folders of the commit that nobody has, or at the
   index alone, when those folders can be read. */
#define WS_TAKE_UP_NOT_UNPACKED  4
#define WS_TAKE_UP_NOT_WRITTEN   5
#define WS_TAKE_UP_TREES_GONE    6
#define WS_TAKE_UP_FAILED_ITSELF "R=$?; [ $R -eq 1 ] || [ $R -eq 128 ] || exit 3; "
#define WS_TAKE_UP_LINE \
 "cd %s && S=\"$" WS_ROOM_OUT_VAR "\" && " \
 "A=$(" WS_GIT_WORD " rev-parse --path-format=absolute --git-path objects) && " \
 "export GIT_INDEX_FILE=\"$S/" WS_CHECKPOINT_INDEX "\" GIT_OBJECT_DIRECTORY=\"$S/" WS_CHECKPOINT_OBJECTS "\" " \
 "GIT_ALTERNATE_OBJECT_DIRECTORIES=\"$A\" && " \
 "{ " WS_GIT_WORD " unpack-objects -q < \"$" WS_ROOM_IN_VAR "/" WS_CHECKPOINT_BASE "\" >/dev/null 2>&1 || " \
 "{ " WS_TAKE_UP_FAILED_ITSELF "exit %d; }; } && " \
 "{ " WS_GIT_WORD " read-tree %s 2>/dev/null || " \
 "{ " WS_TAKE_UP_FAILED_ITSELF WS_GIT_WORD " ls-tree -r %s >/dev/null 2>&1 && exit %d; exit %d; }; } && " \
 "{ " WS_GIT_WORD " update-index -q --refresh >/dev/null 2>&1; :; } && " \
 "echo " WS_CHECKPOINT_ALT_KEY "\"$A\""

/** ws_cut_store_close - Let go of the store: what the review needs of it are copies, or it was of no use. */
static void ws_cut_store_close(void)
{
 ws_store_drop();
 ck_priv_objects[0] = ck_priv_index[0] = ck_alt_objects[0] = '\0';
}

/** What came of the wish to ask git about a run that was cut off. */
typedef enum {
 WS_CUT_STORE_OPEN,       /* git can be asked */
 WS_CUT_STORE_GONE,       /* the pack is missing or damaged: git will never tell */
 WS_CUT_STORE_NOT_NOW     /* git, or the disk, did not get as far as the pack: another time it may */
} WsCutStore;

/** ws_cut_pack_refused - The pack could not be read.  Return: GONE when none is there or it is no pack of ours, else NOT_NOW. */
static WsCutStore ws_cut_pack_refused(const WpeReadOutcome *ro)
{
 int is_there = ro->why == WPE_READ_REFUSED_BY_SYSTEM && ro->err != ENOENT;

 if (!is_there && ro->why != WPE_READ_NO_MEMORY) return WS_CUT_STORE_GONE;
 ck_unread_why = WPE_CK_WHY_TOOL;
 ws_cut.unread = "what git needs for it could not be opened";
 return WS_CUT_STORE_NOT_NOW;
}

/** ws_cut_had_no_room - Did the take-up end with @status for want of room?  A whole pack that git could not unpack says so, not git's words. */
static int ws_cut_had_no_room(int status, const WsRoomInput *pack)
{
 if (status == WS_TAKE_UP_NOT_UNPACKED) return wpe_gitwatch_pack_is_whole(pack->bytes, pack->len);
 return ws_git_last_disk_full || status == WS_TAKE_UP_NOT_WRITTEN;
}

/** ws_cut_git_failed - The take-up line ended with @status and not well.  Return: GONE when what git needs is lost, else NOT_NOW. */
static WsCutStore ws_cut_git_failed(int status, const WsRoomInput *pack)
{
 WsGitReply reply = ws_git_reply_of_done(status);

 ws_cut.no_room = ws_cut_had_no_room(status, pack);
 if (!ws_cut.no_room && (reply == WS_GIT_YES || status == WS_TAKE_UP_NOT_UNPACKED || status == WS_TAKE_UP_TREES_GONE))
  return WS_CUT_STORE_GONE;
 ck_unread_why = reply == WS_GIT_REFUSED ? WPE_CK_WHY_SANDBOX : WPE_CK_WHY_TOOL;
 if (ws_cut.no_room) ws_cut.unread = WS_CUT_NO_ROOM;
 else if (ws_git_last_never_ran) ws_cut.unread = WS_GIT_ABSENT_WORDS;
 return WS_CUT_STORE_NOT_NOW;
}

/**
 * ws_cut_store_open - Make the checkpoint's store again from the pack in the folder.
 *
 * What the user gets: a git that is missing, refused or late today, or a disk that is full, is not taken for a run
 * whose old texts are lost.
 */
static WsCutStore ws_cut_store_open(void)
{
 char q[WS_QUOTED_PATH_SIZE], cmd[WS_GIT_COMMAND_SIZE(1)], path[WPE_PATH_SIZE], alt[WPE_PATH_SIZE], *out;
 static const char *const folders[] = { WS_CHECKPOINT_OBJECTS, NULL };
 WsRoomInput pack;
 WpeReadOutcome ro;
 WsGitRoom use;
 WsCutStore got = WS_CUT_STORE_GONE;
 int status = 0;

 ws_store_drop();
 memset(&pack, 0, sizeof pack);
 if (ws_open_path(WS_OPEN_BASE_LEAF, path, sizeof path) != 0 || ws_quote_whole(q, sizeof q, ck_dir) != 0 ||
     ws_git_fmt(cmd, sizeof cmd, WS_TAKE_UP_LINE, q, WS_TAKE_UP_NOT_UNPACKED, ck_ref, ck_ref, WS_TAKE_UP_NOT_WRITTEN,
                WS_TAKE_UP_TREES_GONE) != WPE_FMT_OK) return WS_CUT_STORE_GONE;
 pack.leaf = WS_CHECKPOINT_BASE;
 pack.bytes = wpe_path_read_judged(path, WS_OPEN_BASE_MAX, WPE_READ_WHOLE_OR_REFUSE, &pack.len, &ro);
 if (!pack.bytes) return ws_cut_pack_refused(&ro);
 memset(&use, 0, sizeof use);
 use.in = &pack;
 use.nin = 1;
 use.out_folders = folders;
 use.keep = &ws_store;
 out = ws_git_run_with(WS_GITQ_TAKE_UP, cmd, &status, WS_GIT_KIND_CHECKPOINT, WPE_CONTAIN_SIGN_NONE, &use);
 if (ws_git_reply_of_done(status) == WS_GIT_YES && out &&
     ws_line_value(out, WS_CHECKPOINT_ALT_KEY, alt, sizeof alt) == 0 && alt[0] == '/' &&
     wpe_path_copy(ck_alt_objects, sizeof ck_alt_objects, alt) == 0 &&
     wpe_contain_room_out(&ws_store, WS_CHECKPOINT_OBJECTS, ck_priv_objects, sizeof ck_priv_objects) == 0 &&
     wpe_contain_room_out(&ws_store, WS_CHECKPOINT_INDEX, ck_priv_index, sizeof ck_priv_index) == 0) got = WS_CUT_STORE_OPEN;
 else got = ws_cut_git_failed(status, &pack);
 free(out);
 free((char *)pack.bytes);
 if (got != WS_CUT_STORE_OPEN) ws_cut_store_close();
 wpe_ai_trace("open run base usable=%d gone=%d status=%d", got == WS_CUT_STORE_OPEN, got == WS_CUT_STORE_GONE, status);
 return got;
}

/** ws_cut_was_seen - Had the other editor's last look seen the run leave the file as it is now, or take it away? */
static int ws_cut_was_seen(const WpeKeptFile *k)
{
 const WpeKeptFile *then = wpe_kept_find(&ws_cut.seen, k->path);

 if (!then || then->asks || (then->what == WPE_KEPT_ALONE && !then->pending)) return 0;
 if (k->gone) return then->what == WPE_KEPT_REMOVED || (then->pending && !then->after[0]);      /* seen gone, its old text still in git then */
 return k->after[0] && strcmp(k->after, then->after) == 0;
}

/** ws_cut_was_closed_in - Did the run close the file's folder behind it, and was nobody in there until this look opened it? */
static int ws_cut_was_closed_in(const WpeKeptFile *k)
{
 const char *opened = ws_nearest_above(ws_opened, ws_opened_n, k->path), *unsure = ws_nearest_above(ws_unsure, ws_unsure_n, k->path);

 if (!k->gone) return ws_is_just_opened(k->path);
 return opened && !(unsure && strlen(unsure) > strlen(opened));      /* nobody could take it away but the run */
}

/** ws_cut_folders_left - Of which folders is it known how the run left them?  The other editor's last list has a mark of each. */
static void ws_cut_folders_left(void)
{
 char mark[WPE_KEPT_HEX];
 int i;

 ws_left_folders_forget();
 for (i = 0; i < ws_cut.seen.n; i++) {
  const WpeKeptFile *k = &ws_cut.seen.file[i];

  if (k->asks || !k->mark[0]) continue;
  ws_folder_mark(k->path, mark);
  if (strcmp(mark, k->mark) == 0) ws_left_folder_note(k->path);
 }
}

/**
 * ws_cut_collect - The rows of the look, with the folders open that the run closed.
 * @c/@n: receive them.
 *
 * What the user gets: a chmod 000 before the editor was killed hides no change: git and the checkpoint still hold the
 * old texts now, and at r they are gone.  The folders are open while they are read; ws_cut_look closes them again.
 */
static void ws_cut_collect(ws_change **c, int *n)
{
 if (ck_mode == WS_CK_GIT) ws_hash_steer_read();
 ws_collect_changes(c, n);
 ws_cut_folders_left();
 if (!wpe_ai_wait_scope_over() && ws_ways_unclose() > 0) {
  ws_free_changes(*c, *n);
  *c = NULL;
  *n = 0;
  ws_ids_forget();
  ws_collect_changes(c, n);
 }
 if (ck_mode != WS_CK_GIT) ws_new_folders_find();
 ws_round_unread();
}

/**
 * ws_cut_was_dated - Was the entry changed while a command or tool of the run was at work?
 * @k: the entry; @then: what the other editor's last look had of it, or NULL.
 *
 * What the user gets: a kill before anyone looked no longer leaves every file for him to judge.  What he saved in
 * the editor stays his, and a run that was at rest is told by its last look.
 */
static int ws_cut_was_dated(const WpeKeptFile *k, const WpeKeptFile *then)
{
 char real[WPE_PATH_SIZE];

 if (!ws_cut.dated || (ws_cut.run.quiet && then) || ws_open_real_name(k->path, real, sizeof real) != 0) return 0;
 return !wpe_openrun_he_saved(&ws_cut.run, real) && wpe_openrun_dated(&ws_cut.run, ck_rdir, real);
}

/**
 * ws_cut_whose - Whose is the change of an entry?
 * @k: the entry; receives @asks when nobody can show that it is the run's.
 * Return: 1 when it belongs in the review, 0 for a text he said yes to already.
 */
static int ws_cut_whose(WpeKeptFile *k)
{
 char real[WPE_PATH_SIZE];
 int known = k->after[0] && ws_open_real_name(k->path, real, sizeof real) == 0;
 const WpeKeptFile *then = wpe_kept_find(&ws_cut.seen, k->path);

 if (k->what == WPE_KEPT_BITS) {      /* no line of the run's file tells of bits, only the last look does */
  if (then) k->asks = then->asks || then->mode != k->mode || then->left != k->left;
  else k->asks = !ws_cut_was_closed_in(k);      /* a folder inside a closed one */
  return 1;
 }
 if (known && wpe_openrun_is_kept(&ws_cut.run, real, k->after)) return 0;
 k->asks = !(known && wpe_openrun_is_the_runs(&ws_cut.run, real, k->after)) && !ws_cut_was_seen(k) && !ws_cut_was_closed_in(k) &&
           !ws_cut_was_dated(k, then);
 if (k->asks && k->after[0] && ws_cut.run.quiet && then && then->after[0] && !then->asks) {
  memcpy(k->after, then->after, sizeof k->after);      /* the run was at rest and had left another text: "changed since" */
  k->asks = 0;
 }
 return 1;
}

/**
 * ws_cut_is_not_the_runs - The run was over, and its last look had not seen this change: somebody else made it since.
 *
 * What the user gets: a review that waited for days names what the run did, and not each file he changed in between.
 * What is in a folder that look could not enter stays in: nobody has seen it yet.
 */
static int ws_cut_is_not_the_runs(const char *path)
{
 int i;

 if (ws_cut.run.quiet != WPE_OPENRUN_OVER || wpe_kept_find(&ws_cut.seen, path)) return 0;
 for (i = 0; i < ws_cut.seen.n; i++) {
  const WpeKeptFile *k = &ws_cut.seen.file[i];

  if (k->mark[0] && ws_nearest_above(&k->path, 1, path)) return 0;
 }
 return 1;
}

/** ws_cut_list_rows - The list from the rows of a look.  Return: 0, or -1 out of memory. */
static int ws_cut_list_rows(const ws_change *c, int n, WpeKeptList *l)
{
 int i;

 for (i = 0; i < n; i++) {
  WpeKeptFile k;

  if (wpe_kept_find(l, c[i].path) || ws_cut_is_not_the_runs(c[i].path)) continue;
  ws_kept_entry(&c[i], &k);
  if (ws_cut_whose(&k) && wpe_kept_add(l, &k) != 0) return -1;
 }
 return 0;
}

/** ws_ident_is_link_to - Is this the identity of a link that leads to @target? */
static int ws_ident_is_link_to(const WsIdent *now, const char *target)
{
 WpeCkText digest;

 ws_text_of_bytes(&digest, target, strlen(target));
 return now->what == WS_ID_LINK && digest.known && strcmp(now->sha, digest.hex) == 0;
}

/**
 * ws_cut_name - One file the run is known to have written or copied, with no git to ask.
 *
 * Only a copy in the folder brings one back.  A file the record does not know is no new one: git knew it, and the
 * record holds only what git does not track.  Such a file is named and r leaves it.
 * Return: 0, or -1 out of memory.
 */
static int ws_cut_name(const char *path, WpeKeptList *l)
{
 WpeKeptFile k;
 WsIdent now;
 size_t size;

 const char *target = wpe_ckrec_link_then(ck_rec, path);

 if (wpe_kept_find(l, path)) return 0;
 memset(&k, 0, sizeof k);
 k.path = (char *)path;
 k.what = WPE_KEPT_ALONE;
 k.mode = k.left = WPE_KEPT_NO_MODE;
 k.image = WPE_KEPT_NO_IMAGE;
 ws_ident_take(path, &now, &size);
 if (now.what == WS_ID_FILE) WPE_FMT_SHOWN(k.after, "%s", now.sha);
 k.gone = now.what == WS_ID_GONE;
 k.link = now.what == WS_ID_LINK && target;
 if (k.link) WPE_FMT_SHOWN(k.after, "%s", now.sha);
 if (now.what == WS_ID_FILE || k.gone || k.link) ws_kept_old_text(&k);
 if (!target) k.pending = 0;         /* git cannot be asked; where a link led is in the record */
 if (k.link && ws_ident_is_link_to(&now, target)) return 0;
 if (ws_kept_is_the_copy(&k, &now)) return 0;
 return ws_cut_whose(&k) ? wpe_kept_add(l, &k) : 0;
}

/**
 * ws_cut_seen_name - One file the other editor's last look named: git was asked then, so the list knows what it was.
 * Return: 0, or -1 out of memory.
 */
static int ws_cut_seen_name(const WpeKeptFile *then, WpeKeptList *l)
{
 WpeKeptFile k = *then, now_k = *then;
 WsIdent now;
 size_t size;

 if (wpe_ckrec_link_then(ck_rec, k.path)) return 0;      /* ws_cut_name says more of it: the record knows where it led */
 ws_ident_take(k.path, &now, &size);
 if (now.what == WS_ID_FILE) WPE_FMT_SHOWN(now_k.after, "%s", now.sha);
 now_k.gone = now.what == WS_ID_GONE;
 if (!ws_cut_whose(&now_k)) return 0;
 k.pending = 0;                      /* git's part is lost: it is named, and nothing holds its old text */
 if (now.what == WS_ID_FILE && !now_k.asks) memcpy(k.after, now_k.after, sizeof k.after);      /* the run wrote it once more after that look */
 return wpe_kept_add(l, &k);
}

/** ws_cut_list_names - The list without git: the files whose copies are there and those the run is known to have written. */
static int ws_cut_list_names(WpeKeptList *l)
{
 char **names, shown[WPE_PATH_SIZE];
 int n = wpe_ckrec_held_names(ck_rec, &names), i, rc = 0;

 for (i = 0; i < ws_cut.seen.n && rc == 0; i++) rc = ws_cut_seen_name(&ws_cut.seen.file[i], l);
 for (i = 0; i < n && rc == 0; i++) rc = ws_cut_name(names[i], l);
 if (n > 0) wpe_ai_free_list(names, n);
 n = wpe_ckrec_link_names(ck_rec, &names);
 for (i = 0; i < n && rc == 0; i++) rc = ws_cut_name(names[i], l);
 if (n > 0) wpe_ai_free_list(names, n);
 for (i = 0; i < ws_cut.run.n && rc == 0; i++) {
  const WpeOpenRunFile *file = &ws_cut.run.file[i];

  if (!file->wrote[0]) continue;
  if (strcmp(file->path, ck_rdir) == 0 || wpe_path_join(shown, sizeof shown, ck_dir, file->path + strlen(ck_rdir) + 1) != 0) continue;
  rc = ws_cut_name(shown, l);
 }
 return rc;
}

/** ws_cut_list_make - The list is made: hold it and write it.  Return: 0, or -1 when an old text is still in git alone. */
static int ws_cut_list_make(FENSTER *f, const ws_change *c, int n)
{
 WpeKeptList l;
 int rc;

 if (wpe_kept_begin(&l, ck_rdir) != 0) return -1;
 ws_kept_stopped(&l);
 rc = ws_cut.by_name ? ws_cut_list_names(&l) : ws_cut_list_rows(c, n, &l);
 if (rc == 0 && !ws_cut.by_name) rc = ws_kept_folders(&l, 1);
 if (rc != 0) {
  wpe_kept_free(&l);
  return -1;
 }
 ck_kept = l;
 ck_kept_current = 1;
 ws_look_silent = 0;
 if (ws_cut.by_name) ws_open_run_over = 0;      /* its file stays until he has answered: the pack may be readable then */
 if (ck_kept.n > 0) ws_kept_write(f, WS_LOOK_KEEP_ALL);
 if (ws_kept_pending() == 0) return 0;
 wpe_kept_free(&ck_kept);
 return -1;
}

/** ws_cut_look - What the run changed, as the checkpoint of the other editor sees it.  Return: 0, or -1: not all was seen. */
static int ws_cut_look(FENSTER *f)
{
 ws_change *c = NULL;
 WpeOpenRunClock now;
 int n = 0, rc = -1;

 ck_mode = ck_ref[0] ? WS_CK_GIT : WS_CK_SNAPSHOT;
 ws_work_clock(&now, WPE_OPENRUN_WORKS);
 ws_cut.dated = wpe_openrun_dates_count(&ws_cut.run, ck_rdir, &now);
 wpe_ai_trace("open run dates count=%d", ws_cut.dated);
 ws_ways_begin();
 if (!ws_cut.by_name) ws_cut_collect(&c, &n);
 if (!wpe_ai_wait_scope_over() && (ws_cut.by_name || !ws_round_git_silent())) rc = ws_cut_list_make(f, c, n);
 if (rc == 0 && !ws_cut.by_name) ws_say_attrs_ignored(f);
 if (rc != 0 && ck_unread_why == WPE_CK_WHY_NONE) ck_unread_why = wpe_ai_wait_scope_over() ? WPE_CK_WHY_STOPPED : WPE_CK_WHY_TOOL;
 ws_free_changes(c, n);
 ws_hash_forget();
 ws_opened_forget();
 ws_ways_end(f, NULL, NULL, NULL);
 ck_mode = WS_CK_KEPT;
 return rc;
}

/** ws_cut_record_over - The list tells all now: the names the other checkpoint saw are not looked for in its review. */
static void ws_cut_record_over(void)
{
 WpeCkRecord *fresh = ws_new_record();

 if (!fresh) return;
 wpe_ckrec_hold_root(fresh, ck_dir);
 wpe_ckrec_take_unreached(fresh, ck_rec);
 wpe_ckrec_free(ck_rec);
 ck_rec = fresh;
}

/**
 * ws_cut_open - He opens the review of a run that was cut off: look at what it changed and make its list.
 * @f: any window of the editor.
 * Return: 0 when the review can be shown, -1 when it goes on waiting (he stopped it, or git did not answer).
 *
 * What the user gets: every file the run changed or may have changed.  One that the run is known to have left so
 * goes back with r; any other may be his own doing since, so r leaves it and f asks.  With git not there he can put
 * that right and open the review again: a refusal of the sandbox a moment ago does not answer for now.
 */
static int ws_cut_open(FENSTER *f)
{
 WsCutStore store = WS_CUT_STORE_OPEN;
 WpeAiWaitScope scope;
 int rc = -1;

 ck_unread_why = WPE_CK_WHY_NONE;
 ws_cut.unread = NULL;
 ws_cut.lost = ws_cut.no_room = 0;
 ws_git_run_forget();
 wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
 ws_ids_forget();
 if (ck_ref[0]) store = ws_cut_store_open();
 ws_cut.by_name = store == WS_CUT_STORE_GONE;
 if (wpe_ai_wait_scope_over()) ck_unread_why = WPE_CK_WHY_STOPPED;
 else if (store != WS_CUT_STORE_NOT_NOW) rc = ws_cut_look(f);
 if (rc == 0 && ws_cut.by_name && ck_kept.n == 0) {      /* no file is known, and nobody said that none was changed */
  ck_unread_why = WPE_CK_WHY_TOOL;
  ws_cut.unread = "what git needs for this run is gone";
  ws_cut.lost = 1;
  rc = -1;
 }
 ws_cut_store_close();
 wpe_ai_wait_scope_leave(&scope);
 wpe_ai_trace("open run taken up files=%d by_name=%d rc=%d", ck_kept.n, ws_cut.by_name, rc);
 if (rc != 0) return -1;
 ws_cut_record_over();
 ws_cut.waits = 0;
 ws_cut.shown = !ws_cut.run.quiet;
 if (ws_cut.by_name) wpe_ai_message(WS_CUT_BY_NAME, f);
 return 0;
}

/* The folders of the reviews this editor put aside, oldest first.  One more than there is room for waits for the
   next start, which reads the folders themselves. */
#define WS_ASIDE_MAX 8
static struct {
 char leaf[WS_LEAF_MAX];
 char path[WPE_PATH_SIZE];
 time_t left;                        /* when it was put aside */
} ck_aside[WS_ASIDE_MAX];
static int ck_aside_n;

/** ws_aside_add - Remember the folder of the checkpoint that is held as one put aside. */
static void ws_aside_add(void)
{
 if (ck_aside_n >= WS_ASIDE_MAX) return;
 WPE_FMT_SHOWN(ck_aside[ck_aside_n].leaf, "%s", ck_leaf);
 WPE_FMT_SHOWN(ck_aside[ck_aside_n].path, "%s", ck_snapdir);
 ck_aside[ck_aside_n].left = time(NULL);
 ck_aside_n++;
}


/**
 * ws_kept_find_aside - The newest review this editor put aside that is of this workspace.
 * @f, @left: as ws_left_read; @run: receives the folder.
 * Return: 1 when there is one, and it is held; it is no longer among those put aside.
 */
static int ws_kept_find_aside(FENSTER *f, WpeCkfRun *run, WpeAiLeftReview *left)
{
 int i = ck_aside_n;

 while (i-- > 0) {
  if (!ws_left_held(ws_left_read(f, ck_aside[i].path, left))) continue;
  WPE_FMT_SHOWN(run->leaf, "%s", ck_aside[i].leaf);
  WPE_FMT_SHOWN(run->path, "%s", ck_aside[i].path);
  run->made = ck_aside[i].left;
  ck_aside_n--;
  memmove(&ck_aside[i], &ck_aside[i + 1], (size_t)(ck_aside_n - i) * sizeof ck_aside[0]);
  return 1;
 }
 return 0;
}

/**
 * ws_kept_find_run - The newest folder of an editor that is gone in which a review of this workspace waits.
 * @f, @left: as ws_left_read; @run: receives the folder.
 * Return: 1 when there is one, and it is claimed and held.
 */
static int ws_kept_find_run(FENSTER *f, WpeCkfRun *run, WpeAiLeftReview *left)
{
 int n = wpe_ckf_runs(NULL, 0), i, found = 0;
 WpeCkfRun *runs = n > 0 ? calloc((size_t)n, sizeof *runs) : NULL;

 if (!runs) return 0;
 i = wpe_ckf_runs(runs, n);
 if (i > n) i = n;                    /* one more came between the two reads */
 while (i-- > 0 && !found) {          /* the list is oldest first */
  if (runs[i].unsure || !ws_left_take(f, &runs[i], left)) continue;
  *run = runs[i];
  found = 1;
 }
 free(runs);
 return found;
}

/** wpe_ai_changeset_older_waits - See we_ai.h. */
int wpe_ai_changeset_older_waits(void)
{
 int i, n, found = 0;
 WpeCkfRun *runs;

 for (i = 0; i < ck_aside_n; i++) if (ws_left_waits(ck_aside[i].path)) return 1;
 n = wpe_ckf_runs(NULL, 0);
 runs = n > 0 ? calloc((size_t)n, sizeof *runs) : NULL;
 if (!runs) return 0;
 i = wpe_ckf_runs(runs, n);
 if (i > n) i = n;
 while (i-- > 0 && !found) found = !runs[i].unsure && ws_left_waits(runs[i].path);
 free(runs);
 return found;
}

/** wpe_ai_changeset_load_kept - See we_ai.h. */
int wpe_ai_changeset_load_kept(FENSTER *f, WpeAiLeftReview *left)
{
 WpeCkfRun *run;

 memset(left, 0, sizeof *left);
 if (!f || wpe_ai_changeset_unseen() || ck_back_way) return 0;     /* the older one waits: its place still holds a revert he can take back */
 if (ck_aside_n == 0 && wpe_ckf_runs(NULL, 0) <= 0) return 0;
 run = calloc(1, sizeof *run);
 if (!run) return 0;
 wpe_ai_checkpoint_end();                /* a review he has answered makes room for the older one */
 ck_clear();
 if (ws_checkpoint_root_begin(f) != 0 || !(ws_kept_find_aside(f, run, left) || ws_kept_find_run(f, run, left))) {
  free(run);
  ck_clear();
  return 0;
 }
 WPE_FMT_SHOWN(ck_leaf, "%s", run->leaf);
 WPE_FMT_SHOWN(ck_snapdir, "%s", run->path);
 left->age_s = (long)(time(NULL) - run->made);
 left->engine = 0;                       /* an older run's: this one can be answered meanwhile */
 free(run);
 ck_mode = WS_CK_KEPT;
 ck_serial++;
 ck_n = ws_kept_next_image(&ck_kept);
 ck_settled = 0;
 ck_claimed = 1;                         /* it is this editor's now: another start leaves it alone */
 wpe_ai_checkpoint_folders_sweep();      /* and it is not told again among the runs nobody answered */
 ws_link_aside_settle();
 wpe_ai_trace("changeset loaded files=%d cut_off=%d", ck_kept.n, ws_cut.waits);
 ws_added_settle(f);                     /* before the look reads the index, and without waiting for him to open it */
 if (ws_commit_begun_is_made()) {        /* he answered c, and it was done: there is nothing left to ask */
  wpe_ai_message("[AI] an earlier editor ended just after your commit of its run: the commit is in your branch", f);
  ws_cut.waits = 0;
  ws_ck_abandon();
  ck_clear();
  return 0;
 }
 if (ws_cut.waits) {
  ws_cut_begin();
  left->cut_off = !ws_cut.run.quiet;
  left->files = ws_cut_files();
  ws_cut.left = ws_open_was_left();
  left->unread = left->cut_off && ws_cut.left;
  if (left->cut_off || left->files > 0) return 1;
  ws_cut.waits = 0;                      /* the run was at rest, and the last look of the other editor told it all */
 } else if (ws_look(f, WS_LOOK_ONLY)) {
  left->files = ck_look_files > 0 ? ck_look_files : ck_kept.n;   /* none could be read: the list's own number */
  return left->files > 0;
 }
 ws_ck_abandon();                        /* every file is as it was before the run: nothing to answer */
 ck_clear();
 return 0;
}

/**
 * ws_review_rows_read - Read what the review shows: its rows, the head `c` commits on and the rows' marks.
 * @f: any window of the editor; @c/@n/@unseen/@marks/@facts_incomplete: as ws_review_rows_settled, the marks made
 * here whenever there are rows.
 *
 * What the user gets: a slow git shows "reading the changes" after a second, and one Esc stops the whole
 * round; the review then says the changes could not be read, as it does when git fails.  The box is gone
 * before the first line of the review is shown.  Right after a look that found nothing, in the same turn, that
 * answer is the review's: git is not asked twice while he waits to see his letters.
 */
static void ws_review_rows_read(FENSTER *f, ws_change **c, int *n, int *unseen, const char ***marks, int *facts_incomplete)
{
 WpeAiWaitScope scope;

 if (ws_looked_empty) {
  ws_looked_empty = 0;
  *c = NULL;
  *n = *unseen = 0;
  *marks = NULL;
  ck_unread_why = WPE_CK_WHY_NONE;
  ck_unread_places = 0;
  return;
 }
 wpe_ai_wait_scope_enter(&scope, &ws_words_round, 0);
 ws_review_rows_settled(c, n, unseen, marks, facts_incomplete);
 ws_round_unread();
 if (ck_mode == WS_CK_GIT) ws_review_note_where();
 if (*n > 0 && !*marks) *marks = ws_mark_rows(*c, *n, facts_incomplete);
 wpe_ai_wait_scope_leave(&scope);
}

/** ws_say_cut_off - Above the review: it is of a run that the editor's end cut off. */
static void ws_say_cut_off(FENSTER *f, int files)
{
 char line[WPE_CK_SENTENCE_MAX];

 if (ws_cut.left)
  WPE_FMT_SHOWN(line, "[AI] the review you left for later: %d file%s changed", files, files == 1 ? "" : "s");
 else
  wpe_ckrec_cut_off_line(line, sizeof line, files);
 wpe_ai_message(line, f);
}

/**
 * ws_review_build_and_show - Build the review's rows from the disk as it is now and show them with their keys.
 * @f: any window of the editor; @c/@n: receive the rows; @unseen: receives the places not seen.
 * Return: how many rows (none: nothing is shown but the empty review's words, and no keys).
 *
 * What the user gets: the same review every time it is shown, whether it is the first or the one
 * that comes back after a `c` that made no commit, read again from the files as they are now.
 */
static int ws_review_build_and_show(FENSTER *f, ws_change **c, int *n, int *unseen)
{
 const char **marks;
 int facts_incomplete = 0;

 ws_review_rows_read(f, c, n, unseen, &marks, &facts_incomplete);
 ws_review_first_row = wpe_ai_messages_rows();
 if (ws_cut.shown) ws_say_cut_off(f, ws_count_files(*c, *n));
 ws_say_review_header(f, *n, *unseen);
 ws_say_attrs_ignored(f);
 if (*n == 0) {
  ws_review_empty(f, *unseen);
  ws_say_ignored_made(f, *c, 0);
  ws_say_quiet_changed(f, *c, 0);
  return 0;
 }
 ws_sort_marked_first(*c, marks, *n);
 ws_say_run_summary(f, marks, *n);
 if (facts_incomplete) wpe_ai_message(WS_GIT_FACTS_FAILED, f);
 ws_show_rows(f, *c, marks, *n);
 free(marks);
 ws_say_unseen(f, *unseen);
 ws_say_ignored_made(f, *c, *n);
 ws_say_quiet_changed(f, *c, *n);
 wpe_ai_trace("changeset n=%d unknown=%d", *n, *unseen);
 ws_back_too_large(f, *c, *n);
 ws_show_review_keys(f);
 return *n;
}

/** wpe_ai_changeset_unread_words - See we_ai.h. */
const char *wpe_ai_changeset_unread_words(void)
{
 if (ck_unread_why == WPE_CK_WHY_NONE) return "";
 if (ck_unread_why == WPE_CK_WHY_STOPPED) return "you stopped the reading";
 if (ws_cut.unread) return ws_cut.unread;
 if (ck_unread_why == WPE_CK_WHY_SANDBOX) return ws_git_reply_words(WS_GIT_REFUSED);
 if (ck_unread_why == WPE_CK_WHY_TOOL) return ws_git_silent_folder[0] ? ws_git_silent_words() : WS_GIT_SILENT_WORDS;
 return "a place in it could not be opened";
}

/** ws_cut_what_he_does - What brings back the review of a run that was cut off and could not be read, for the end of the pane's line. */
static const char *ws_cut_what_he_does(void)
{
 if (ws_cut.by_name) return WS_CUT_LEFT_TO_HIM;
 return ws_cut.no_room ? WS_CUT_WHEN_THERE_IS_ROOM : WS_CUT_WHEN_GIT_IS_BACK;
}

/**
 * ws_review_stays - The round did not see everything: the review is not over.
 * @f: any window of the editor.
 *
 * What the user gets: an Esc while the changes are read, or a git that hangs,
 * costs him nothing.  The review stays owed and on disk, r keeps its texts,
 * and the line says why and which key reads it again.  A run that was cut off
 * and that git could not tell of yet is offered at each next start too.
 */
static void ws_review_stays(FENSTER *f)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];
 const char *why = wpe_ai_changeset_unread_words();

 ws_ck_unsettle();
 if (ws_cut_unread() && ck_unread_why != WPE_CK_WHY_STOPPED) {
  WPE_FMT_SHOWN(line, "[AI] this review cannot be shown now: %s. It is kept with your old texts: %s", why,
                ws_cut_what_he_does());
  wpe_ai_pane_error(f, line);          /* the pane shows a long line whole */
 } else {
  WPE_FMT_SHOWN(line, "[AI] this review is not over: %s.", why);
  wpe_ai_message(line, f);
  wpe_ai_message("[AI] It is kept; the bottom row names the key that reads it again.", f);
 }
 wpe_ai_trace("changeset review stays: %s", why);
}

/**
 * wpe_ai_changeset_put_aside - See we_ai.h.
 *
 * The folder is let go of and not dropped, so its list and its copies wait as
 * those of an editor that is gone do, and come back the same way.  The
 * checkpoint's private copy of git ends here: a text git never handed over is
 * named without a copy then.  Two checkpoints held whole in memory would keep
 * that too, at the price of a second set of everything a review reads.
 */
int wpe_ai_changeset_put_aside(char *when, size_t n)
{
 const char *name = strrchr(ck_leaf, '/');
 time_t made = name ? (time_t)strtoll(name + 1, NULL, 10) : 0;
 struct tm at;
 WpeKeptList l;
 int kept;

 (void)wpe_fmt_shown(when, n, "%s", "an earlier run");
 if (made > 0 && localtime_r(&made, &at)) (void)wpe_fmt_shown(when, n, "%02d:%02d", at.tm_hour, at.tm_min);
 kept = ck_snapdir[0] && ws_kept_list_read(ck_snapdir, &l) == 0;
 if (kept) wpe_kept_free(&l);
 if (ck_kept.n == 0) kept = ws_cut.waits;
 wpe_ai_trace("changeset put aside kept=%d leaf=%s", kept, ck_leaf);
 ws_ck_unsettle();
 if (kept) ws_aside_add();
 ck_claimed = 0;                     /* it is nobody's now: no end of a checkpoint drops it */
 ck_clear();
 return kept;
}

/**
 * ws_review_over - The review was shown and he answered it.
 *
 * What the user gets: the same changes are not shown to him again, now or at the next start.  The
 * folder of a review kept from an earlier start goes at once when nothing is left to put back.
 */
static void ws_review_over(void)
{
 ck_seen = 1;
 ck_places_said = 0;
 ws_answered_forget();
 ws_kept_forget();
 if (ck_mode != WS_CK_KEPT || !ck_settled) return;
 wpe_ai_checkpoint_end();
 ck_clear();
}

#define WS_CUT_LOST_WORDS \
 "[AI] this review is lost: what git needs to tell what the run changed is gone. " \
 "This look touched no file of your project. a = keep the files as they are, and it is not offered again."
#define WS_CUT_LOST_KEYS_LINE "The lost review: a = keep the files as they are, Esc = later"

/** ws_cut_lost_say_keys - A key the lost review does not know: the bottom row says the ones it does. */
static void ws_cut_lost_say_keys(void *self)
{
 static const WpeRowKey keys[] = { { "a = keep", 'a', 0, 1 }, { "Esc = later", WPE_ESC, 0 } };

 e_row_keys(WS_CUT_LOST_KEYS_LINE, keys, E_ROW_KEYS_N(keys));
 wpe_ai_flash((FENSTER *)self, WS_CUT_LOST_KEYS_LINE);
}

/** ws_cut_lost_show - Say what is lost, and the two answers. */
static void ws_cut_lost_show(FENSTER *f)
{
 wpe_ai_pane_error(f, WS_CUT_LOST_WORDS);      /* the pane shows a long line whole */
 ws_review_first_row = wpe_ai_messages_rows();
 wpe_ai_message("[AI] this review is lost", f);
 wpe_ai_message(WS_REVIEW_KEYS_FIRST_ROW, f);
 wpe_asktext_begin();
 ws_say_answers(f, "   a = keep the files as they are", "A");
 ws_say_answers(f, "   Esc = later", "");
 wpe_ai_trace("changeset lost");
}

/**
 * ws_cut_lost_answer - Of a run that was cut off nothing can be shown any more: his a ends its review.
 * @f: any window of the editor.
 *
 * What the user gets: he is not asked at every start about a review that nobody can show him.  Only his a ends it;
 * his Esc leaves it, for a pack he may put back from a copy of his own.
 */
static void ws_cut_lost_answer(FENSTER *f)
{
 WpeAsk ask = WPE_ASK("review");
 WpeAiQuestion is = { .yes = "A", .say_keys = ws_cut_lost_say_keys, .self = f, .in_text = 1 };
 int k;

 ws_ck_unsettle();
 ws_cut_lost_show(f);
 ws_review_question_open(f, &ask, &is);
 do k = ws_review_key(&ask);
 while (k != 'A' && k != WPE_ESC && k != WPE_AI_KEY_ELSEWHERE);
 if (k == WPE_ESC) (void)ws_review_leaves(f);
 if (k != 'A') return;
 ws_cut.waits = 0;                     /* nothing is owed any more */
 ck_unread_why = WPE_CK_WHY_NONE;
 wpe_ai_message("[AI] the files stay as they are, and this review is over", f);
 wpe_ai_trace("changeset lost ended");
 ws_ck_settle();
 ws_review_over();
}

static int ws_changeset_review_rounds(FENSTER *f);

/** wpe_ai_changeset_review - See we_ai.h.  Whatever way the review is left, the hooks he stopped are settled then. */
int wpe_ai_changeset_review(FENSTER *f)
{
 int kept = ws_changeset_review_rounds(f);

 (void)ws_hookcmt_settle_pending(f);                 /* he leaves the review: what the stopped hooks left is read now */
 return kept;
}

static int ws_changeset_review_rounds(FENSTER *f)
{
 int round, kept = 0;

 ws_left_by_esc = 0;
 wpe_ai_messages_run_output_begins(f);   /* the run's first Messages rows */
 if (!ck_mode) { wpe_ai_message("[AI] no checkpoint - nothing to review", f); return 0; }
 if (ck_back_way) { ws_back_review(f); return 0; }
 if (ck_mode == WS_CK_GIT) ws_git_ask_silent_again();      /* copies are compared without git: no wait for it */
 ws_ways_settle(f);                  /* before the run's folders are looked at */
 if (ws_cut.waits && ws_cut_open(f) != 0) {
  if (ws_cut.lost) ws_cut_lost_answer(f);
  else ws_review_stays(f);
  return 0;
 }
 ws_added_settle(f);
 ws_heap_settle(f);
 ws_hand_settle();                    /* after the basket's record: it says whether a name that is gone is a revert's doing */
 for (round = 0; ; round++) {
  ws_change *c = NULL;
  int n = 0, unseen = 0, answer;

  ws_hookcmt_settle_pending(f);                   /* the hooks he stopped: what they left, before the review reads git */
  if (round > 0) wpe_ai_message("[AI] the review, again:", f);
  if (ws_review_build_and_show(f, &c, &n, &unseen) == 0) {
   ws_free_changes(c, n);
   if (ws_round_git_silent() || ck_unread_places > ck_places_said) {      /* the same places twice: he has read it */
    ck_places_said = ck_unread_places;
    ws_review_stays(f);
    return 0;
   }
   if (unseen == 0) ws_ck_settle();      /* nothing to answer; a place not seen is not "nothing" */
   ws_review_over();
   return 0;
  }
  answer = ws_review_answer(f, c, n, unseen, &kept);
  ws_free_changes(c, n);
  if (answer == WS_REVIEW_LATER) return 0;       /* not seen yet: it is owed, and kept on disk, as before */
  if (answer != WS_REVIEW_AGAIN) {
   if (ws_round_git_silent()) ws_review_stays(f);                 /* he answered what he saw */
   else if (!ws_back_begin(f)) ws_review_over();
   return kept;
  }
 }
}

/* ===================== sessions ========================================== */

/* One conversation for each folder or project: what a read, an a and a y are tied to, so another folder's
   conversation never inherits them, and a run's save never writes another folder's talk.  The conversations
   themselves are declared with the read grants, which they own. */

/** wpe_conv_place - See we_ai.h. */
const char *wpe_conv_place(const WpeConv *c)
{
 return c ? c->place : "";
}

/** wpe_conv_read - See we_ai.h. */
const char *wpe_conv_read(const WpeConv *c)
{
 return c ? c->read : NULL;
}

/** The words that join the sources of a conversation's "read" (a set of places). */
#define WS_READ_SEP "; "

/** conv_greatest_time - The greatest time any name this editor holds for the conversation has: its turns' and its record's. */
static unsigned long long conv_greatest_time(const WpeConv *c)
{
 unsigned long long g = wpe_rec_greatest_time(&c->rec), t;
 int i;

 for (i = 0; i < c->n; i++) {
  t = strtoull(c->tid[i], NULL, 16);
  if (t > g) g = t;
 }
 return g;
}

/**
 * conv_name_new - Make a name for a turn, a clear, a source or a word at its birth.
 * The time is the greater of the clock and the greatest time this editor has seen plus one: names never go back,
 * whatever the clock does, so what is said after a clear is never taken for older than the clear.
 */
static void conv_name_new(WpeConv *c, char *out, size_t n)
{
 wpe_rec_name_after(conv_greatest_time(c), wpe_rec_wall_ms(), (unsigned)getpid(), ++c->name_count, out, n);
}

/** conv_note_last_seen - The newest turn this editor holds is the newest it saw in the file (a file gone later is a clear after it). */
static void conv_note_last_seen(WpeConv *c)
{
 c->last_seen[0] = '\0';
 if (c->n > 0)
  (void)WPE_FMT_SHOWN(c->last_seen, "%s", c->tid[c->n - 1]);
}

/** conv_refresh_read - Make the text of what was read (shown to the user, kept for older editors) from the record. */
static void conv_refresh_read(WpeConv *c)
{
 free(c->read);
 c->read = wpe_rec_read_text(&c->rec);
}

/**
 * wpe_conv_set_read - See we_ai.h.  Every source of @source is noted as read, now: the session that read them lives
 * on after a clear and says so again at each turn, so what it read is never lost to a clear another editor made.
 * What was read only grows; a clear empties the conversation itself (wpe_conv_reset).
 */
void wpe_conv_set_read(WpeConv *c, const char *source)
{
 char name[WPE_REC_NAME_MAX];

 if (!c || !source || !*source) return;
 conv_name_new(c, name, sizeof name);
 wpe_rec_note_reads(&c->rec, source, name);
 if (c->cli)                                    /* the session that read them is the one that has this word: it lives on too */
  wpe_rec_set_word(&c->rec, c->cli, name);
 conv_refresh_read(c);
}

/* How many messages the saved session keeps; what a turn sends of them is
   bounded by bytes (wpe_ai_session_window), not by this count. */
#define WS_SESS_MAX 200

/**
 * wpe_conv_spill_of_use - Where the long results of the conversation in use are numbered.
 * @id: receives the number of the folder they are kept in.
 * Return: the counter, or NULL when no conversation is in use (nothing is then kept).
 */
long *wpe_conv_spill_of_use(int *id)
{
 static int ids;
 if (!ws_use_conv) return NULL;
 if (!ws_use_conv->spill_id) ws_use_conv->spill_id = ++ids;
 *id = ws_use_conv->spill_id;
 return &ws_use_conv->spill_count;
}

/** conv_empty - Forget the turns, the resume word, the flags, the grants, the long results and the state of a
 *  conversation; its place and holders stay. */
static void conv_empty(WpeConv *c)
{
 int i;
 ws_grants_clear(c);
 if (c->spill_id) wpe_ai_spill_forget(&c->spill_count, c->spill_id);
 if (c->taint) wpe_ai_taint_free(c->taint);
 c->taint = NULL;
 free(c->cli); c->cli = NULL;
 for (i = 0; i < c->n; i++) { free(c->content[i]); free(c->tid[i]); }
 free(c->role); free(c->content); free(c->tid);
 c->role = NULL; c->content = NULL; c->tid = NULL; c->n = 0;
 c->file_seen = 0;
 c->last_seen[0] = '\0';
 wpe_rec_free(&c->rec);
 free(c->program); c->program = NULL;
 c->unkept_told = 0;
 c->dropped = 0;
 c->project_announced = 0;
 c->tool_turn_opened = 0;
 free(c->read); c->read = NULL;
}

/**
 * wpe_ai_session_project_announced - Has this session already named its project instructions?
 *
 * The chat folds the project instructions into every turn once it has used
 * a tool (or always, under AIProjectInstructions "all") but tells the user
 * once per session, so the transcript is not peppered with the same line; the flag
 * lives with the session and starts over when the session is loaded or
 * cleared, not when a backend or model changes.
 * Return: 1 once the pane has shown the line for this session.
 */
int wpe_conv_project_announced(const WpeConv *c) { return c && c->project_announced; }

/** wpe_conv_mark_project_announced - Record that the pane showed the line. */
void wpe_conv_mark_project_announced(WpeConv *c) { if (c) c->project_announced = 1; }

/**
 * wpe_ai_session_tool_turn_opened - Has a chat turn of this session used a tool yet?
 *
 * A question answered from the open file costs the user nothing of the
 * project instructions; the turn in which the model first asks to read or
 * search the repository is where those instructions start to matter, and
 * from that turn on the chat carries them for the rest of the session.  The
 * flag lives with the session, so a cleared or reloaded session starts plain
 * again.
 * Return: 1 once a chat turn has answered with a tool line.
 */
int wpe_conv_tool_turn_opened(const WpeConv *c) { return c && c->tool_turn_opened; }

/** wpe_conv_mark_tool_turn - Record that a chat turn answered with a tool line. */
void wpe_conv_mark_tool_turn(WpeConv *c) { if (c) c->tool_turn_opened = 1; }

/** The folder below the state folder that holds the conversations, and the
    start of a project conversation's file name. */
#define WS_SESSION_SUB            "ai"
#define WS_SESSION_PROJECT_PREFIX "project-"

/**
 * ws_session_project_file - The project file the conversation is kept for.
 * @place/@sz: receive its resolved path.
 * Return: 0 with the path, -1 when it does not fit.
 *
 * Resolved, so the same project reached by two names has one conversation.
 * The file the editor read as the project decides it: a checkout that turns
 * the project's name into a link to another project's file does not give
 * this project the other one's conversation.  A project named and never
 * read has no such file, and its path is resolved.
 */
static int ws_session_project_file(char *place, size_t sz)
{
 char real[WPE_PATH_SIZE], *path;
 const char *held = e_prj_hold_place();
 int ret;

 if (held != NULL) return wpe_path_copy(place, sz, held);
 if ((path = e_prj_path()) == NULL) return wpe_path_copy(place, sz, e_prog.project);
 ret = wpe_path_copy(place, sz, realpath(path, real) ? real : path);
 FREE(path);
 return ret;
}

/**
 * ws_session_place - Which file keeps this window's conversation, and for what.
 * @f: the window the conversation belongs to; @leaf/@lsz: receive the file's
 * name; @place/@psz: receive the project file, or the folder, it is kept for.
 * Return: 0, or -1 when the place does not fit.
 *
 * What the user gets: a project's conversation is one file in the state
 * folder, "project-<hash>.session", and a folder's is "<hash>.session"; the
 * conversation never lives in the project, where a repository the user only
 * cloned could hand the assistant turns of its own or catch what is saved.
 * The file names the place it was kept for, so two places whose names hash
 * alike never resume each other's conversation.
 */
static int ws_session_place(FENSTER *f, char *leaf, size_t lsz, char *place, size_t psz)
{
 if (e_project_is_open()) {
  if (ws_session_project_file(place, psz) != 0) return -1;
  snprintf(leaf, lsz, WS_SESSION_PROJECT_PREFIX "%lu.session", wpe_place_hash(place));
  return 0;
 }
 if (wpe_path_copy(place, psz, f->dirct ? f->dirct : ".") != 0) return -1;
 snprintf(leaf, lsz, "%lu.session", wpe_place_hash(place));
 return 0;
}

/**
 * ws_session_say_unkept - Say, once, that the conversation is not being kept.
 * @f: the window; @o: the outcome of the write that found no folder.
 *
 * With no home folder known there is no state folder.  The editor, the
 * assistant's turns and the reviews all work; only the persistence is lost,
 * and the user is told so instead of finding a folder made under the one the
 * editor was started in.
 */
static void ws_session_say_unkept(WpeConv *c, FENSTER *f, const WpeWriteOutcome *o)
{
 if (!o->no_place || c->unkept_told) return;
 c->unkept_told = 1;
 wpe_ai_pane_error(f, "the conversation is not kept: no folder for the editor's state "
                      "(HOME is not set)");
}

/** The file name an older editor kept a project's conversation under. */
#define WS_OLD_SESSION_FILE ".xwpe-ai-session"

/**
 * wpe_ai_old_session_file_due - Should the pane tell about an old conversation file?
 * @f: the window the conversation belongs to.
 * Return: 1 the first time, for each project, that a project's folder holds a
 * file an older editor kept the conversation in; else 0.
 *
 * What the user gets: after the upgrade the old file is no longer read, and
 * one line says so, so a conversation that seems gone is not a mystery.  The
 * file is only asked about by name (access); it is never opened or read.
 */
int wpe_ai_old_session_file_due(FENSTER *f)
{
 static char told[WPE_PATH_SIZE];
 char path[WPE_PATH_SIZE], *root;
 int rc;

 if (!e_project_is_open()) return 0;
 root = ws_root(f);
 rc = wpe_path_join(path, sizeof path, root, WS_OLD_SESSION_FILE);
 if (rc == 0 && strcmp(told, root) == 0) rc = -1;
 if (rc == 0 && access(path, F_OK) != 0) rc = -1;
 if (rc == 0 && wpe_path_copy(told, sizeof told, root) != 0) rc = -1;
 free(root);
 return rc == 0;
}

/** conv_drop_oldest - Let the oldest turn go: the store keeps a bounded number, and a file a bounded size. */
static void conv_drop_oldest(WpeConv *c)
{
 free(c->content[0]);
 free(c->tid[0]);
 memmove(c->role, c->role + 1, (size_t)(c->n - 1) * sizeof *c->role);
 memmove(c->content, c->content + 1, (size_t)(c->n - 1) * sizeof *c->content);
 memmove(c->tid, c->tid + 1, (size_t)(c->n - 1) * sizeof *c->tid);
 c->n--;
 c->dropped++;
}

/**
 * conv_push - Add a turn that is already made: its text is taken, its name too (made here when NULL).
 * @c: the conversation; @role: who spoke; @text: malloc'd, kept; @tid: malloc'd, kept, or NULL.
 */
static void conv_push(WpeConv *c, wpe_ai_turn_role role, char *text, char *tid)
{
 char made[WPE_REC_NAME_MAX];

 if (c->n == WS_SESS_MAX)                       /* drop the oldest turn */
  conv_drop_oldest(c);
 c->role = realloc(c->role, (size_t)(c->n + 1) * sizeof *c->role);
 c->content = realloc(c->content, (size_t)(c->n + 1) * sizeof *c->content);
 c->tid = realloc(c->tid, (size_t)(c->n + 1) * sizeof *c->tid);
 if (!tid) {
  conv_name_new(c, made, sizeof made);
  tid = ws_strdup(made);
 }
 c->role[c->n] = role;
 c->content[c->n] = text;
 c->tid[c->n] = tid;
 c->n++;
}

void wpe_conv_append(WpeConv *c, wpe_ai_turn_role role, const char *content)
{
 if (!c) return;
 conv_push(c, role, ws_strdup(content), NULL);
}

int wpe_conv_messages(const WpeConv *c, wpe_ai_msg *buf, int max)
{
 int start, i, k = 0;
 if (!c) return 0;
 start = c->n > max ? c->n - max : 0;
 for (i = start; i < c->n; i++) {
  buf[k].role = wpe_ai_turn_role_name(c->role[i]);
  buf[k].content = c->content[i];
  k++;
 }
 return k;
}

/**
 * wpe_ai_session_dropped - How many messages the store has dropped this session.
 *
 * The store keeps WS_SESS_MAX messages and drops the oldest past that; a
 * turn that cannot send them says so in the pane, so the user knows the
 * model no longer sees the start of a very long conversation.  Cleared
 * with the session and when a saved session is loaded.
 * Return: the count.
 */
int wpe_conv_dropped(const WpeConv *c) { return c ? c->dropped : 0; }

/**
 * ws_window_takes - Does the next older message join the window?
 * @taken: messages already in the window; @used: their bytes;
 * @len: this message's bytes; @budget: the window's bytes.
 *
 * The newest message is always sent, however long, so a question is never
 * sent without itself; the others join while they fit whole.
 * Return: 1 when the message is sent.
 */
static int ws_window_takes(int taken, size_t used, size_t len, size_t budget)
{
 if (taken == 0)
  return 1;
 return used + len <= budget;
}

/**
 * wpe_ai_session_window - Which stored messages a turn sends.
 * @budget: the bytes of message content a turn may carry;
 * @w: filled with the window.
 *
 * Counted from the newest message backwards, whole messages only, so a
 * long conversation keeps its latest exchanges and the model never reads a
 * message cut in half.  The chat and the agent both take their history
 * from here, so one conversation reads the same to the model whichever of
 * the two the user typed into; the counts it leaves are what the pane line
 * about unsent messages says.  wpe_ai_session_messages(buf, w->count)
 * then hands out exactly these messages.
 */
void wpe_conv_window(const WpeConv *c, size_t budget, wpe_ai_history_window *w)
{
 size_t used = 0, len;
 int i = c ? c->n : 0;
 while (i > 0) {
  len = strlen(c->content[i - 1]);
  if (!ws_window_takes(c->n - i, used, len, budget))
   break;
  used += len;
  i--;
 }
 w->start = i;
 w->count = c ? c->n - i : 0;
 w->over_budget = i;
 w->dropped = c ? c->dropped : 0;
 w->pin = -1;
}

/**
 * ws_latest_question - The newest stored message the user typed as a question.
 * @result_head: how a tool's result opens; those are the user role too, but
 * they are answers to the model, not questions.
 * Return: its index, -1 when there is none.
 */
static int ws_latest_question(const WpeConv *c, const char *result_head)
{
 int i;
 (void)result_head;          /* the head is plain or labelled: the budget owner tells */
 if (!c) return -1;
 for (i = c->n - 1; i >= 0; i--)
  if (c->role[i] == WPE_AI_TURN_USER && !wpe_ai_tool_result_opens(c->content[i]))
   return i;
 return -1;
}

/**
 * wpe_ai_session_window_pinned - The window of a turn that keeps its question.
 * @budget, @w: as wpe_ai_session_window; @result_head: how a tool's result opens.
 *
 * What the user gets: an investigation of many tool results, each as large
 * as the budget allows, still carries the question it is answering.  When
 * the newest messages fill the budget and the question is older than them,
 * the question is pinned (w->pin) and the newest ones take what it leaves.
 */
static void ws_window_drop_orphan_results(const WpeConv *c, const char *result_head, wpe_ai_history_window *w);

void wpe_conv_window_pinned(const WpeConv *c, size_t budget, const char *result_head,
                            wpe_ai_history_window *w)
{
 int q = ws_latest_question(c, result_head);
 size_t len;
 wpe_conv_window(c, budget, w);
 if (q < 0 || q >= w->start) {
  ws_window_drop_orphan_results(c, result_head, w);
  return;
 }
 len = strlen(c->content[q]);
 wpe_conv_window(c, len < budget ? budget - len : 0, w);
 if (q < w->start) {
  w->pin = q;
  w->over_budget = w->start - 1;       /* the pinned question is sent */
 }
 ws_window_drop_orphan_results(c, result_head, w);
}

/**
 * ws_window_drop_orphan_results - Never start the window at the result of a call the window leaves out.
 * @c: the conversation; @result_head: how a tool's result opens; @w: the window, moved on past such results.
 *
 * What the user gets: a window cut by the budget may begin at a tool's result whose call, the message before it,
 * did not fit.  The model would be shown an answer to a call it cannot see, so those results are left out too (and
 * counted as not sent), the newest message always staying.
 */
static void ws_window_drop_orphan_results(const WpeConv *c, const char *result_head, wpe_ai_history_window *w)
{
 size_t head = strlen(result_head);

 while (w->count > 1 && c->role[w->start] == WPE_AI_TURN_USER &&
        strncmp(c->content[w->start], result_head, head) == 0 && w->start != w->pin) {
  w->start++;
  w->count--;
  w->over_budget++;
 }
}

int wpe_conv_message_at(const WpeConv *c, int index, wpe_ai_msg *m)
{
 if (!c || index < 0 || index >= c->n)
  return 0;
 m->role = wpe_ai_turn_role_name(c->role[index]);
 m->content = c->content[index];
 return 1;
}


/**
 * ws_rec_from_in - Put the record's own parts of a judged file into @rec: its clear, the sources, the words, the refusals.
 * Return: 0, or -1 out of memory.
 */
static int ws_rec_from_in(const ws_session_in *in, WpeRec *rec)
{
 int i;

 if (in->cleared && wpe_rec_clear(rec, in->cleared) != 0) return -1;
 for (i = 0; i < in->read_items.n; i++)
  if (wpe_rec_note_read(rec, in->read_items.key[i], in->read_items.at[i]) != 0) return -1;
 for (i = 0; i < in->words.n; i++)
  if (wpe_rec_set_word(rec, in->words.key[i], in->words.at[i]) != 0) return -1;
 for (i = 0; i < in->refused.n; i++)
  if (wpe_rec_refuse(rec, in->refused.key[i], in->refused.at[i]) != 0) return -1;
 return 0;
}

/** ws_legacy_name - The name of a turn an older editor wrote: its time is the file's, so it is the same for every editor. */
static void ws_legacy_name(char *out, size_t n, unsigned long long file_ms, int index)
{
 (void)wpe_fmt_shown(out, n, "%llx-L-%05d", file_ms, index);
}

/**
 * conv_note_legacy_record - What an older editor's file says of the record, as this editor notes it now: the
 * sources it read, and its resume word when this editor has none.  An older editor keeps no names, so these
 * are given fresh ones: never taken for older than a clear.
 */
static void conv_note_legacy_record(WpeConv *c, WpeRec *rec, const ws_session_in *in)
{
 char name[WPE_REC_NAME_MAX];

 wpe_rec_name_after(conv_greatest_time(c) > wpe_rec_greatest_time(rec) ? conv_greatest_time(c) : wpe_rec_greatest_time(rec),
                    wpe_rec_wall_ms(), (unsigned)getpid(), ++c->name_count, name, sizeof name);
 wpe_rec_note_reads(rec, in->read, name);
 if (in->id[0] && !wpe_rec_word(rec))
  wpe_rec_set_word(rec, in->id, name);
}

/** conv_sync_word_out - Make the resume word held the one the record offers. */
static void conv_sync_word_out(WpeConv *c)
{
 const char *w = wpe_rec_word(&c->rec);

 if ((w == NULL) != (c->cli == NULL) || (w && strcmp(w, c->cli)))
  wpe_ai_resume_id_take(&c->cli, w);
}

/**
 * conv_record_word - The word the editor holds is the one the record has now: a new one is recorded with a fresh name.
 * Its session read what it read, so the sources it holds are noted again (it outlives a clear).
 */
static void conv_record_word(WpeConv *c)
{
 char name[WPE_REC_NAME_MAX];
 const char *w = wpe_rec_word(&c->rec);

 if (!c->cli || (w && !strcmp(w, c->cli))) return;
 conv_name_new(c, name, sizeof name);
 wpe_rec_set_word(&c->rec, c->cli, name);
 conv_sync_word_out(c);
}

/**
 * ws_session_take - Make a judged file's conversation the session.
 * @in: what ws_session_parse took out of the file; @file_ms: when it was written.
 *
 * The resume word goes through the one setter, so it is an id or nothing.
 */
static void ws_session_take(WpeConv *c, const ws_session_in *in, unsigned long long file_ms)
{
 int i;
 char name[WPE_REC_NAME_MAX];

 if (in->has_record)
  ws_rec_from_in(in, &c->rec);
 else
  conv_note_legacy_record(c, &c->rec, in);
 for (i = 0; i < in->n; i++) {
  char *tid;
  if (in->tid && in->tid[i]) tid = ws_strdup(in->tid[i]);
  else { ws_legacy_name(name, sizeof name, file_ms, i); tid = ws_strdup(name); }
  conv_push(c, in->role[i], ws_strdup(in->content[i]), tid);
 }
 conv_sync_word_out(c);
 conv_refresh_read(c);
 free(c->program);
 c->program = in->program ? ws_strdup(in->program) : NULL;
 c->file_seen = 1;                              /* what the file holds now is what this editor holds */
 conv_note_last_seen(c);
}

/* The conversation whose resume word the editor's CLI word globals (e_ai_resume_session, e_ai_last_session_id) speak for
   now: only that one adopts a session id the CLI answers with. */
static const WpeConv *ws_cli_owner;

/**
 * wpe_conv_arm_cli - The next request of the CLI backend resumes this conversation's session.
 * @c: the conversation the request is for (NULL allowed).
 *
 * What the user gets: a question asked in one folder never goes on in the CLI session of another.
 */
void wpe_conv_arm_cli(WpeConv *c)
{
 wpe_ai_resume_id_take(&e_ai_resume_session, c ? c->cli : NULL);
 wpe_ai_resume_id_take(&e_ai_last_session_id, NULL);
 ws_cli_owner = c;
}

/**
 * conv_load - Read a conversation's file into its slot.
 * @c: the slot, with its place and leaf set and nothing else in it.
 */
static void conv_load(WpeConv *c)
{
 char path[WPE_PATH_SIZE], *text;
 ws_session_verdict v;
 ws_session_in in;

 if (ws_state_file_path(WS_SESSION_SUB, c->leaf, path, sizeof path) != 0) return;
 text = ws_read_file(path, WS_SESSION_READ_LIMIT);
 if (!text) return;
 v = ws_session_parse(text, c->place, &in);
 free(text);
 if (v != WS_SESSION_OK) {
  wpe_ai_trace("session refused %s: %s", path, ws_session_verdict_words(v));
  return;
 }
 ws_session_take(c, &in, wpe_rec_file_ms(path));
 ws_session_in_free(&in);
 wpe_ai_trace("session load %s cli=%zu n=%d", path, c->cli ? strlen(c->cli) : (size_t)0, c->n);   /* the word stays out of the trace */
}

/* The places let go to make room, newest last: a conversation that comes back from one of them is told so. */
#define WS_LET_GO_MAX 16
static char ws_let_go[WS_LET_GO_MAX][WPE_PATH_SIZE];     /* a ring: the oldest note is written over */
static int  ws_let_go_at;

/** conv_note_let_go - Remember that the conversation of @place was let go. */
static void conv_note_let_go(const char *place)
{
 (void)WPE_FMT_SHOWN(ws_let_go[ws_let_go_at], "%s", place);
 ws_let_go_at = (ws_let_go_at + 1) % WS_LET_GO_MAX;
}

/** conv_take_let_go - Was the conversation of @place let go before?  Forgets it: it is told once.  Return: 1 if so. */
static int conv_take_let_go(const char *place)
{
 int i;
 for (i = 0; i < WS_LET_GO_MAX; i++)
  if (ws_let_go[i][0] && !strcmp(ws_let_go[i], place)) {
   (void)WPE_FMT_SHOWN(ws_let_go[i], "%s", "");
   return 1;
  }
 return 0;
}

/**
 * wpe_conv_came_back - Was this conversation let go for room and read again from its file?
 * @c: the conversation.
 * Return: 1 once after it came back: what it had read and the folders you opened for reading were not kept, so
 * the questions are asked again, and the pane says so.
 */
int wpe_conv_came_back(WpeConv *c)
{
 int was;
 if (!c) return 0;
 was = c->came_back;
 c->came_back = 0;
 return was;
}

/**
 * conv_slot_for - The slot a place has, or a free one, or the oldest one at rest.
 * @place: the project file or folder.
 * Return: the slot (a conversation of that place when it is in memory, else emptied for it), NULL when every slot is held.
 */
static WpeConv *conv_slot_for(const char *place)
{
 int i, at = -1;

 for (i = 0; i < WS_CONV_MAX; i++)
  if (ws_convs[i].in_use && !strcmp(ws_convs[i].place, place)) return &ws_convs[i];
 for (i = 0; i < WS_CONV_MAX && at < 0; i++)
  if (!ws_convs[i].in_use) at = i;
 if (at < 0)                                          /* all kept: the oldest at rest goes (it was saved when its run ended) */
  for (i = 0; i < WS_CONV_MAX; i++)
   if (ws_convs[i].held == 0 && !ws_convs[i].save_pending &&   /* what waits for the record is not let go */
       (at < 0 || ws_convs[i].used < ws_convs[at].used)) at = i;
 if (at < 0) return NULL;
 if (ws_convs[at].in_use) conv_note_let_go(ws_convs[at].place);
 conv_empty(&ws_convs[at]);
 memset(&ws_convs[at], 0, sizeof ws_convs[at]);
 return &ws_convs[at];
}

/**
 * conv_open_at - The conversation kept for @place in the file @leaf, held for the caller.
 * @place, @leaf: its key and the name of its file; @engine: the hosted engine's name, "" for the built-in one.
 * Return: the conversation, loaded from its file when it was not in memory; NULL when every slot is held.
 */
static WpeConv *conv_open_at(const char *place, const char *leaf, const char *engine)
{
 WpeConv *c = conv_slot_for(place);
 int fresh;

 if (!c) return NULL;
 fresh = !c->in_use;
 if (fresh) {
  (void)WPE_FMT_SHOWN(c->place, "%s", place);
  (void)WPE_FMT_SHOWN(c->leaf, "%s", leaf);
  (void)WPE_FMT_SHOWN(c->engine, "%s", engine);
  c->in_use = 1;
  c->came_back = conv_take_let_go(place);
  conv_load(c);
 }
 c->held++;
 c->used = ++ws_conv_clock;
 return c;
}

/**
 * wpe_conv_open - The conversation of this window's folder or project, held for the caller.
 * @f: the window.
 * Return: the conversation, loaded from its file when it was not in memory; NULL when its place does not fit or
 * every slot is held.  Give it back with wpe_conv_close.
 *
 * What the user gets: the talk with the assistant picks up where it stopped, for this project or folder.  Only a
 * file the editor wrote is used: one with a turn of a role the editor never writes, a resume word that is not an
 * id, or another place's name is not read at all, so nobody who can put a file in the state folder can speak to the
 * assistant in the user's name.  A run, a chat or a plan holds the conversation it began in until it ends, so
 * another folder's chat opened meanwhile never takes it over.
 */
WpeConv *wpe_conv_open(FENSTER *f)
{
 char leaf[WS_LEAF_MAX], place[WPE_PATH_SIZE];

 if (ws_session_place(f, leaf, sizeof leaf, place, sizeof place) != 0) return NULL;
 return conv_open_at(place, leaf, "");
}

/** The word that heads the place of a hosted engine's talk: no built-in conversation's place begins with it. */
#define WS_HOSTED_PLACE_HEAD "hosted engine "
#define WS_HOSTED_LEAF_PREFIX "hosted-"

/**
 * wpe_conv_open_hosted - The talk with a hosted engine in this window's folder or project, held for the caller.
 * @f: the window; @engine: the engine's name (the command it runs).
 * Return: the talk, loaded from its file when it was not in memory; NULL when the place does not fit, no name was
 * given or every slot is held.  Give it back with wpe_conv_close.
 *
 * What the user gets: what he said to a hosted engine and what it answered stay with the folder, in a record of
 * their own with the engine's name and its own session word; they are never the turns of the built-in chat or
 * agent of the same folder, nor another engine's.  It is the same owner as the built-in conversation, so it is kept
 * in the same state folder with the same mode and the same limit of turns.
 */
WpeConv *wpe_conv_open_hosted(FENSTER *f, const char *engine)
{
 char leaf[WS_LEAF_MAX], place[WPE_PATH_SIZE], key[WPE_PATH_SIZE], name[WS_ENGINE_MAX], folder_leaf[WS_LEAF_MAX];
 size_t i;

 if (!engine || !*engine) return NULL;
 if (ws_session_place(f, folder_leaf, sizeof folder_leaf, place, sizeof place) != 0) return NULL;
 (void)WPE_FMT_SHOWN(name, "%s", engine);
 for (i = 0; name[i]; i++)                       /* a name is one line: no control byte reaches the record */
  if ((unsigned char)name[i] < ' ') name[i] = '?';
 if (WPE_FMT_WHOLE(key, WS_HOSTED_PLACE_HEAD "%s\n%s", name, place) != WPE_FMT_OK) return NULL;
 if (WPE_FMT_WHOLE(leaf, WS_HOSTED_LEAF_PREFIX "%lu-%lu.session", wpe_place_hash(place), wpe_place_hash(key)) != WPE_FMT_OK)
  return NULL;
 return conv_open_at(key, leaf, name);
}

#define WS_LOCK_NONE (-1)     /* there is no folder yet to lock: this editor is the first to write */
#define WS_LOCK_BUSY (-2)     /* another editor holds the lock */
static void ws_record_lock_give(int fd);

/**
 * ws_clear_file - Clear the talk a file of the state folder keeps: it is rewritten as a clear with a name of its own
 * and nothing else (no turns, no word), so an editor that holds the old talk cannot write it back.
 * @leaf: the file's name.  The record's lock is held.
 * Return: 1 if the file held a talk, 0 if it held none, -1 if it could not be cleared.
 */
static int ws_clear_file(const char *leaf)
{
 char path[WPE_PATH_SIZE], place[WPE_PATH_SIZE] = "", *text;
 static unsigned counter;
 struct json_object *top, *v, *o;
 ws_session_in in;
 WpeWriteOutcome wo;
 unsigned long long seen;
 char name[WPE_REC_NAME_MAX];
 const char *json;
 int i, had, rc;

 if (ws_state_file_path(WS_SESSION_SUB, leaf, path, sizeof path) != 0) return 0;   /* no state folder: nothing on the disk to clear */
 text = ws_read_file(path, WS_SESSION_READ_LIMIT);
 top = text ? json_tokener_parse(text) : NULL;
 if (top && json_object_object_get_ex(top, "place", &v) && json_object_is_type(v, json_type_string))
  if (wpe_path_copy(place, sizeof place, json_object_get_string(v)) != 0) place[0] = '\0';
 if (!top || ws_session_parse(text, place, &in) != WS_SESSION_OK) {      /* not the editor's file: it is taken away as before */
  if (top) json_object_put(top);
  free(text);
  wpe_write_own_remove(WPE_OWN_STATE, WS_SESSION_SUB, leaf);
  return access(path, F_OK) == 0 ? -1 : 0;
 }
 free(text);
 seen = wpe_rec_file_ms(path);
 for (i = 0; i < in.n; i++) if (in.tid && in.tid[i] && strtoull(in.tid[i], NULL, 16) > seen) seen = strtoull(in.tid[i], NULL, 16);
 for (i = 0; i < in.read_items.n; i++) if (strtoull(in.read_items.at[i], NULL, 16) > seen) seen = strtoull(in.read_items.at[i], NULL, 16);
 for (i = 0; i < in.words.n; i++) if (strtoull(in.words.at[i], NULL, 16) > seen) seen = strtoull(in.words.at[i], NULL, 16);
 for (i = 0; i < in.refused.n; i++) if (strtoull(in.refused.at[i], NULL, 16) > seen) seen = strtoull(in.refused.at[i], NULL, 16);
 if (in.cleared && strtoull(in.cleared, NULL, 16) > seen) seen = strtoull(in.cleared, NULL, 16);
 had = in.n > 0 || in.words.n > 0 || in.id[0];
 wpe_rec_name_after(seen, wpe_rec_wall_ms(), (unsigned)getpid(), ++counter, name, sizeof name);
 ws_session_in_free(&in);
 o = json_object_new_object();
 json_object_object_add(o, "cli_session", json_object_new_string(""));
 json_object_object_add(o, "place", json_object_new_string(place));
 if (json_object_object_get_ex(top, "engine", &v) && json_object_is_type(v, json_type_string))
  json_object_object_add(o, "engine", json_object_new_string(json_object_get_string(v)));
 json_object_object_add(o, "read", json_object_new_string(""));
 v = json_object_new_object();
 json_object_object_add(v, "cleared", json_object_new_string(name));
 json_object_object_add(o, "record", v);
 json_object_object_add(o, "messages", json_object_new_array());
 json_object_put(top);
 json = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
 rc = ws_write_state_file(WS_SESSION_SUB, leaf, json, &wo);
 json_object_put(o);
 return rc != 0 ? -1 : had;
}

static void ws_retry_arm(void);
static int ws_record_lock_take(void);

static int ws_clear_holds;                  /* a clear holds the record's lock (wpe_conv_clear_begin) */
static char ws_clear_failed_file[WPE_PATH_SIZE];   /* the file the last refused clear could not write, "" when it was held */

/**
 * ws_hosted_clear_disk - Clear the files of the talks with hosted engines of @place; the record's lock is held by the
 * clear (wpe_conv_clear_begin).
 * @failed: counts the files that could not be cleared.
 * Return: how many talks were cleared.
 */
static int ws_hosted_clear_disk(const char *place, int *failed)
{
 char head[WS_LEAF_MAX], leaf[WS_LEAF_MAX], path[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(WS_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 DIR *d = NULL;
 char *slash;
 size_t hl;
 int removed = 0;

 if (WPE_FMT_WHOLE(head, WS_HOSTED_LEAF_PREFIX "%lu-", wpe_place_hash(place)) == WPE_FMT_OK &&
     WPE_FMT_WHOLE(leaf, "%s%s", head, "x") == WPE_FMT_OK &&
     ws_state_file_path(WS_SESSION_SUB, leaf, path, sizeof path) == 0 &&
     wpe_path_copy(dir, sizeof dir, path) == 0 && (slash = strrchr(dir, '/')) != NULL) {
  *slash = '\0';
  d = wpe_read_folder(dir, &ask, &o);
 }
 hl = strlen(head);
 while (d && (e = readdir(d)) != NULL) {
  size_t n = strlen(e->d_name);
  int had;
  if (n <= hl || strncmp(e->d_name, head, hl) != 0 || n < 8 || strcmp(e->d_name + n - 8, ".session") != 0) continue;
  had = ws_clear_file(e->d_name);
  if (had < 0) { if (failed) (*failed)++; }
  else removed += had;
 }
 if (d) closedir(d);
 return removed;
}

/**
 * wpe_conv_clear_hosted - Take away the talks with every hosted engine in this window's folder or project.
 * @f: the window; @failed: receives how many records could not be cleared (a held record is refused by the caller).
 * Return: how many talks were cleared.
 *
 * What the user gets: "Clear conversation" clears what he said to a hosted engine of this folder too, the file and
 * the engine's session word, whichever engine it was: nothing of his words stays on the disk for a later /resume.
 * A talk a live session holds is emptied in memory as well, after its file is cleared: a file that could not be
 * written leaves its talk whole here, and the line says that it is not cleared.  The clear holds the record's lock
 * (wpe_conv_clear_begin): it is done or it is not, and nothing of it waits.
 */
int wpe_conv_clear_hosted(FENSTER *f, int *failed)
{
 char leaf[WS_LEAF_MAX], place[WPE_PATH_SIZE];
 size_t hl;
 int removed, i, mine = !ws_clear_holds;

 if (failed) *failed = 0;
 if (ws_session_place(f, leaf, sizeof leaf, place, sizeof place) != 0) return 0;
 if (mine && !wpe_conv_clear_begin()) {                   /* held by another editor: nothing is changed */
  if (failed) (*failed)++;
  return 0;
 }
 removed = ws_hosted_clear_disk(place, failed);
 if (failed && *failed) {                                 /* a file could not be cleared: the talks stay whole in memory */
  if (mine) wpe_conv_clear_end();
  return removed;
 }
 hl = strlen(place);
 for (i = 0; i < WS_CONV_MAX; i++) {                      /* the files are clear: a talk in memory goes empty */
  size_t pl = strlen(ws_convs[i].place);
  if (!ws_convs[i].in_use || !ws_convs[i].engine[0] || pl <= hl + 1) continue;
  if (ws_convs[i].place[pl - hl - 1] != '\n' || strcmp(ws_convs[i].place + pl - hl, place) != 0) continue;
  conv_empty(&ws_convs[i]);
  ws_convs[i].save_pending = 0;                           /* what waited to be saved was cleared with the rest */
  if (ws_convs[i].held == 0) memset(&ws_convs[i], 0, sizeof ws_convs[i]);
 }
 if (mine) wpe_conv_clear_end();
 return removed;
}

/** wpe_conv_program - See we_ai.h. */
const char *wpe_conv_program(const WpeConv *c)
{
 return c && c->program ? c->program : "";
}

/** wpe_conv_set_program - See we_ai.h. */
void wpe_conv_set_program(WpeConv *c, const char *path)
{
 if (!c || !c->engine[0]) return;
 free(c->program);
 c->program = path && *path && strlen(path) < WPE_AI_SESSION_PROGRAM_MAX ? ws_strdup(path) : NULL;
}

/** wpe_conv_declined - See we_ai.h. */
int wpe_conv_declined(const WpeConv *c)
{
 return c && c->declined;
}

/** wpe_conv_set_declined - See we_ai.h. */
void wpe_conv_set_declined(WpeConv *c, int declined)
{
 if (c && c->engine[0]) c->declined = declined ? 1 : 0;
}

/** wpe_conv_ended - See we_ai.h. */
int wpe_conv_ended(const WpeConv *c)
{
 return c && c->engine[0] && wpe_rec_ended(&c->rec);
}

/** wpe_conv_set_ended - See we_ai.h. */
void wpe_conv_set_ended(WpeConv *c, int ended)
{
 char name[WPE_REC_NAME_MAX];

 if (!c || !c->engine[0] || !ended || !c->cli) return;     /* the one word the engine does not know: no other is touched */
 conv_name_new(c, name, sizeof name);
 wpe_rec_refuse(&c->rec, c->cli, name);
 conv_sync_word_out(c);
}

/**
 * wpe_conv_append_bounded - Add a turn of a hosted talk, cut at a whole letter when it is longer than the record holds.
 * @c, @role, @content: as for wpe_conv_append.
 *
 * What the user gets: an answer longer than the record's bound is kept up to it with a line that says the rest is
 * not kept, so the record is always one the reader takes.
 */
void wpe_conv_append_bounded(WpeConv *c, wpe_ai_turn_role role, const char *content)
{
 size_t n = content ? strlen(content) : 0, keep;
 char *cut;

 if (n <= WS_HOSTED_TURN_MAX) {
  wpe_conv_append(c, role, content);
  return;
 }
 keep = ws_present_head_bytes(content, n, WS_HOSTED_TURN_MAX);        /* not inside a letter */
 cut = malloc(keep + sizeof WS_HOSTED_CUT_MARK);
 if (!cut) return;
 memcpy(cut, content, keep);
 memcpy(cut + keep, WS_HOSTED_CUT_MARK, sizeof WS_HOSTED_CUT_MARK);
 wpe_conv_append(c, role, cut);
 free(cut);
}

/** wpe_conv_engine - See we_ai.h. */
const char *wpe_conv_engine(const WpeConv *c)
{
 return c ? c->engine : "";
}

/** wpe_conv_count - See we_ai.h. */
int wpe_conv_count(const WpeConv *c)
{
 return c ? c->n : 0;
}

/** wpe_conv_engine_session - See we_ai.h. */
const char *wpe_conv_engine_session(const WpeConv *c)
{
 return c && c->cli ? c->cli : "";
}

/** wpe_conv_set_engine_session - See we_ai.h. */
void wpe_conv_set_engine_session(WpeConv *c, const char *id)
{
 if (!c || !c->engine[0]) return;
 wpe_ai_resume_id_take(&c->cli, id);
 conv_record_word(c);
}

/**
 * wpe_conv_taint - What this conversation read, the a and the y's of the user: the state that is its own.
 * @c: the conversation.
 * Return: the state, made when it had none; NULL out of memory or for no conversation.
 */
WpeAiTaint *wpe_conv_taint(WpeConv *c)
{
 if (!c) return NULL;
 if (!c->taint) c->taint = wpe_ai_taint_new();
 return c->taint;
}

/** wpe_conv_hold - One more holder for a conversation already held. */
void wpe_conv_hold(WpeConv *c)
{
 if (c) c->held++;
}

/** wpe_conv_close - The holder is done with its conversation; it stays in memory, at rest, until its slot is needed. */
void wpe_conv_close(WpeConv *c)
{
 if (c && c->held > 0) c->held--;
}

/** ws_stamps_json - A set whose members carry the name of their moment, as [["name","text"],...]. */
static struct json_object *ws_stamps_json(char *const *key, char *const *at, int n)
{
 struct json_object *arr = json_object_new_array();
 int i;

 for (i = 0; i < n; i++) {
  struct json_object *pair = json_object_new_array();
  json_object_array_add(pair, json_object_new_string(at[i]));
  json_object_array_add(pair, json_object_new_string(key[i]));
  json_object_array_add(arr, pair);
 }
 return arr;
}

/** ws_record_json - The record's own parts as the file keeps them: the newest clear, the sources, the words, the refusals. */
static struct json_object *ws_record_json(const WpeConv *c)
{
 struct json_object *o = json_object_new_object();

 if (c->rec.cleared) json_object_object_add(o, "cleared", json_object_new_string(c->rec.cleared));
 json_object_object_add(o, "read", ws_stamps_json(c->rec.read, c->rec.read_at, c->rec.nread));
 json_object_object_add(o, "words", ws_stamps_json(c->rec.words, c->rec.words_at, c->rec.nwords));
 json_object_object_add(o, "refused", ws_stamps_json(c->rec.refused, c->rec.refused_at, c->rec.nrefused));
 return o;
}

/**
 * ws_session_json - The conversation as the file that keeps it.
 * @c: the conversation; it names the project file or folder it is kept for.
 * Return: the JSON object, to be released with json_object_put.
 */
static struct json_object *ws_session_json(const WpeConv *c)
{
 struct json_object *o = json_object_new_object(), *arr = json_object_new_array();
 int i;

 json_object_object_add(o, "cli_session", json_object_new_string(c->cli ? c->cli : ""));
 json_object_object_add(o, "place", json_object_new_string(c->place));
 if (c->engine[0]) {
  json_object_object_add(o, "engine", json_object_new_string(c->engine));
  json_object_object_add(o, "program", json_object_new_string(c->program ? c->program : ""));
 }
 /* Always written: a file with no "read" is an older editor's, and what it read is unknown (counts as read). */
 json_object_object_add(o, "read", json_object_new_string(c->read ? c->read : ""));
 json_object_object_add(o, "record", ws_record_json(c));
 for (i = 0; i < c->n; i++) {
  struct json_object *m = json_object_new_object();
  json_object_object_add(m, "role", json_object_new_string(wpe_ai_turn_role_name(c->role[i])));
  json_object_object_add(m, "content", json_object_new_string(c->content[i]));
  json_object_object_add(m, "tid", json_object_new_string(c->tid[i]));
  json_object_array_add(arr, m);
 }
 json_object_object_add(o, "messages", arr);
 return o;
}

/**
 * ws_session_save_failed - Tell the user and the trace the conversation was not kept.
 * @f: the window; @o: the outcome of the write.
 *
 * The conversation on screen stays usable, so the turn is not abandoned: the
 * user is told the exchange was not persisted, and the trace says so instead
 * of naming a file that is not there.  With no state folder at all the pane
 * says that once.
 */
static void ws_session_save_failed(WpeConv *c, FENSTER *f, const WpeWriteOutcome *o)
{
 int err = o->err ? o->err : EIO;

 if (o->no_place) ws_session_say_unkept(c, f, o);
 else ws_write_failed(f, "save the conversation to", o->path, err);
 wpe_ai_trace("session save failed %s: %s", o->path, o->no_place ? WS_NO_HOME_REASON : strerror(err));
}

/**
 * ws_record_lock_take - Take the lock of the conversation records (the state folder of them), never waiting for it.
 * Return: the descriptor to give back, WS_LOCK_NONE with no folder to lock, WS_LOCK_BUSY when another editor holds it.
 *
 * What the user gets: reading the file, joining it with this editor's turns and writing it are one step that no other
 * editor's save slips into, so two saves at one moment lose no turn.  As the rescue copies' lock, it is a flock of the
 * folder: a crash releases it, and a program that holds it can never keep the editor waiting.
 */
static int ws_record_lock_take(void)
{
 char path[WPE_PATH_SIZE], *slash;
 int fd;

 if (ws_state_file_path(WS_SESSION_SUB, "lock", path, sizeof path) != 0) return WS_LOCK_NONE;
 slash = strrchr(path, '/');
 if (!slash) return WS_LOCK_NONE;
 *slash = '\0';
 fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0) return WS_LOCK_NONE;
 if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
  int busy = errno == EWOULDBLOCK;
  close(fd);
  return busy ? WS_LOCK_BUSY : WS_LOCK_NONE;
 }
 return fd;
}

/** ws_record_lock_give - Give the lock back. */
static void ws_record_lock_give(int fd)
{
 if (fd >= 0) close(fd);                        /* closing the descriptor releases it */
}

/** ws_say_locked - Say, once for the conversation, that its save waits for another editor's. */
static void ws_say_locked(WpeConv *c, FENSTER *f)
{
 if (c->unkept_told || !f) return;
 c->unkept_told = 1;
 wpe_ai_pane_error(f, "the conversation is being saved by another editor; this turn is kept here and saved as soon as it lets go");
}

/**
 * conv_make_mine - This editor's conversation as one record, to be joined: the record's parts and its turns.
 * Return: 0, or -1 out of memory (@mine is then to be freed).
 */
static int conv_make_mine(WpeConv *c, WpeRec *mine)
{
 int i;

 memset(mine, 0, sizeof *mine);
 if (wpe_rec_join(mine, &c->rec, 0) != 0) return -1;
 for (i = 0; i < c->n; i++)
  if (wpe_rec_add_turn(mine, (int)c->role[i], c->content[i], c->tid[i]) != 0) return -1;
 return 0;
}

/**
 * conv_take_mine - Make the joined record @mine this editor's conversation again: its turns, its record's parts, the
 * word it offers and the text of what was read.  @mine is spent.
 */
static void conv_take_mine(WpeConv *c, WpeRec *mine)
{
 wpe_ai_turn_role *role = calloc((size_t)mine->n + 1, sizeof *role);
 char **content = calloc((size_t)mine->n + 1, sizeof *content), **tid = calloc((size_t)mine->n + 1, sizeof *tid);
 int i;

 if (!role || !content || !tid) { free(role); free(content); free(tid); wpe_rec_free(mine); return; }
 for (i = 0; i < c->n; i++) { free(c->content[i]); free(c->tid[i]); }
 free(c->role); free(c->content); free(c->tid);
 for (i = 0; i < mine->n; i++) {
  role[i] = (wpe_ai_turn_role)mine->t[i].role;
  content[i] = mine->t[i].text;                 /* the strings are taken, not copied */
  tid[i] = mine->t[i].name;
 }
 c->role = role; c->content = content; c->tid = tid; c->n = mine->n;
 free(mine->t);
 mine->t = NULL;
 mine->n = 0;
 wpe_rec_free(&c->rec);
 c->rec = *mine;
 memset(mine, 0, sizeof *mine);
 conv_sync_word_out(c);
 conv_refresh_read(c);
}

/** conv_theirs - The file's judged conversation as a record: its turns, each with its name, and the record's parts. */
static int conv_theirs(const ws_session_in *in, unsigned long long file_ms, WpeRec *theirs)
{
 char made[WPE_REC_NAME_MAX];
 int i;

 memset(theirs, 0, sizeof *theirs);
 if (ws_rec_from_in(in, theirs) != 0) return -1;
 for (i = 0; i < in->n; i++) {
  const char *name = in->tid && in->tid[i] ? in->tid[i] : NULL;
  if (!name) { ws_legacy_name(made, sizeof made, file_ms, i); name = made; }
  if (wpe_rec_add_turn(theirs, (int)in->role[i], in->content[i], name) != 0) return -1;
 }
 return 0;
}

/** conv_adopt_older - An older editor's file has no names: its turns are matched to ours as a sequence, and what
 *  matches none is ours from now with a fresh name; the sources it read are noted now.  Return: 0, or -1. */
static int conv_adopt_older(WpeConv *c, WpeRec *mine, const ws_session_in *in)
{
 int i, rc, *role = calloc((size_t)in->n + 1, sizeof *role);

 if (!role) return -1;
 for (i = 0; i < in->n; i++) role[i] = (int)in->role[i];
 rc = wpe_rec_adopt(mine, in->n, role, in->content, wpe_rec_wall_ms(), (unsigned)getpid(), &c->name_count);
 conv_note_legacy_record(c, mine, in);
 free(role);
 return rc;
}

/**
 * conv_join_file - Join this editor's record with a file's judged conversation, by the record's rules.
 * @in: the file's; @file_ms: when it was written; @clearing: this is the save of a clear, so what an older editor wrote
 * before it is not brought back.  Return: 0, or -1 out of memory (the conversation is then as it was).
 */
static int conv_join_file(WpeConv *c, const ws_session_in *in, unsigned long long file_ms, int clearing)
{
 WpeRec mine, theirs;
 int rc = -1;

 if (conv_make_mine(c, &mine) != 0) { wpe_rec_free(&mine); return -1; }
 if (in->has_record) {
  if (conv_theirs(in, file_ms, &theirs) == 0) rc = wpe_rec_join(&mine, &theirs, WS_SESS_MAX);
  wpe_rec_free(&theirs);
 } else if (clearing) {
  rc = 0;                                       /* the clear overwrites what an older editor wrote before it */
 } else {
  rc = conv_adopt_older(c, &mine, in);
 }
 if (rc != 0) { wpe_rec_free(&mine); return -1; }
 conv_take_mine(c, &mine);
 return 0;
}

/**
 * conv_merge_with_file - Join this editor's record with what the file holds now, by the record's rules.
 * @c: the conversation about to be saved; called with the record's lock held; @clearing: it is the save of a clear.
 *
 * What the user gets: two editors on one folder lose neither the other's turns nor what the other read, a clear
 * is not undone by an editor that had not heard of it, and a session that read a file still counts as having read it
 * after a clear.  Every field joins as a greater name or a union (we_ai_record.c); a file that is gone where this
 * editor had seen one was cleared by another, and that is a clear named just after the newest turn it saw there.
 * A file that is not the editor's (not readable, another place) is not used.  The one owner of the saves of every
 * kind of conversation, the built-in one and the hosted one.
 */
static void conv_merge_with_file(WpeConv *c, int clearing)
{
 char path[WPE_PATH_SIZE], *text;
 ws_session_in in;
 WpeRec mine;

 if (ws_state_file_path(WS_SESSION_SUB, c->leaf, path, sizeof path) != 0) return;
 text = ws_read_file(path, WS_SESSION_READ_LIMIT);
 if (!text || ws_session_parse(text, c->place, &in) != WS_SESSION_OK) {
  free(text);
  if (c->file_seen && access(path, F_OK) != 0 && conv_make_mine(c, &mine) == 0) {
   wpe_rec_clear_gone(&mine, c->last_seen[0] ? c->last_seen : NULL);   /* taken away: another editor cleared it */
   conv_take_mine(c, &mine);
   c->file_seen = 0;
  } else if (c->file_seen && access(path, F_OK) != 0) {
   wpe_rec_free(&mine);
  }
  return;
 }
 free(text);
 if (conv_join_file(c, &in, wpe_rec_file_ms(path), clearing) == 0)
  wpe_ai_trace("session joined with the file: n=%d", c->n);
 if (!c->program && in.program && *in.program) c->program = ws_strdup(in.program);
 ws_session_in_free(&in);
}

/**
 * conv_write_locked - Join with the file, keep the written file as small as the reader takes, and write it.
 * @clearing: the save of a clear.  The record's lock is held.  Return: 0, or the write's failure (@wo says).
 */
static int conv_write_locked(WpeConv *c, int clearing, WpeWriteOutcome *wo)
{
 struct json_object *o;
 const char *text;
 int rc;

 conv_record_word(c);                           /* a word the session was given since the last save is recorded, with or without a file yet */
 conv_merge_with_file(c, clearing);
 for (;;) {                                     /* a file is written only as big as the reader takes */
  o = ws_session_json(c);
  text = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
  if (strlen(text) <= WS_SESSION_FILE_MAX || c->n <= 1) break;
  json_object_put(o);
  conv_drop_oldest(c);
 }
 rc = ws_write_state_file(WS_SESSION_SUB, c->leaf, text, wo);
 json_object_put(o);
 if (rc != 0) return rc;
 c->file_seen = 1;                              /* the file holds what this editor holds */
 conv_note_last_seen(c);
 return 0;
}

/**
 * wpe_conv_save - Keep a conversation, in the file of its own place.
 * @c: the conversation; @f: the window, for saying that the save failed.
 *
 * What the user gets: the file of a folder holds that folder's talk, whatever other folder's chat was opened
 * while the run went on, and a window that moved to another folder or project during a run does not move it.
 */
void wpe_conv_save(WpeConv *c, FENSTER *f)
{
 WpeWriteOutcome wo;
 int lock;

 if (!c) return;
 if (ws_cli_owner == c)
  wpe_ai_resume_id_take_last(&c->cli);
 lock = ws_record_lock_take();
 if (lock == WS_LOCK_BUSY) {                    /* another editor is writing: nothing is lost, the next save joins */
  wpe_ai_trace("session save waits: the record is locked by another editor");
  ws_say_locked(c, f);
  c->save_pending = 1;                          /* tried again on the loop's timer, and once more at the editor's end */
  ws_retry_arm();
  return;
 }
 if (conv_write_locked(c, 0, &wo) != 0) {
  ws_record_lock_give(lock);
  ws_session_save_failed(c, f, &wo);
  return;
 }
 ws_record_lock_give(lock);
 c->save_pending = 0;                           /* this save wrote all that waited */
 wpe_ai_trace("session save %s cli=%zu n=%d", wo.path, c->cli ? strlen(c->cli) : (size_t)0, c->n);   /* the word stays out of the trace */
}

/** wpe_conv_clear_failed_file - See we_ai.h. */
const char *wpe_conv_clear_failed_file(void)
{
 return ws_clear_failed_file;
}

/** The record's lock a clear holds from wpe_conv_clear_begin to wpe_conv_clear_end (WS_LOCK_NONE with no state folder). */
static int ws_clear_lock = WS_LOCK_NONE;

/** wpe_conv_clear_begin - See we_ai.h. */
int wpe_conv_clear_begin(void)
{
 int lock;

 if (ws_clear_holds) return 1;
 lock = ws_record_lock_take();                /* one try, no wait: a save holds the record for milliseconds, so the next press finds it free */
 if (lock == WS_LOCK_BUSY) return 0;
 ws_clear_lock = lock;
 ws_clear_holds = 1;
 return 1;
}

/** wpe_conv_clear_end - See we_ai.h. */
void wpe_conv_clear_end(void)
{
 if (!ws_clear_holds) return;
 ws_record_lock_give(ws_clear_lock);
 ws_clear_lock = WS_LOCK_NONE;
 ws_clear_holds = 0;
}

/**
 * wpe_conv_reset - Clear a conversation, and write the clear to the disk at once.
 * @c: the conversation.
 *
 * What the user gets: a clear is never left for a later save: the file holds a clear with a name of its own (and no
 * turns), so an editor that had not heard of it cannot write the old talk back.  It is made with the record's lock
 * the clear holds (wpe_conv_clear_begin, which the menu takes first).  The file first, then the memory: a clear that
 * finds the record held or cannot write the file changes nothing (the talk stays whole, here and on the disk), and
 * wpe_conv_clear_failed_file names the file it could not write.
 * Return: 1 when it was cleared, 0 when it was not.
 */
int wpe_conv_reset(WpeConv *c)
{
 char name[WPE_REC_NAME_MAX], path[WPE_PATH_SIZE];
 int mine = !ws_clear_holds;

 if (!c) return 1;
 if (mine && !wpe_conv_clear_begin()) {                 /* held: nothing is changed */
  ws_clear_failed_file[0] = '\0';
  return 0;
 }
 if (ws_clear_file(c->leaf) < 0) {                      /* the file first: one that cannot be written leaves the talk whole */
  if (ws_state_file_path(WS_SESSION_SUB, c->leaf, path, sizeof path) != 0) path[0] = '\0';
  if (wpe_path_copy(ws_clear_failed_file, sizeof ws_clear_failed_file, path) != 0) ws_clear_failed_file[0] = '\0';
  if (mine) wpe_conv_clear_end();
  wpe_ai_trace("session reset: not cleared, the file cannot be written");
  return 0;
 }
 conv_name_new(c, name, sizeof name);   /* before the record is let go: it must be greater than every name this editor saw */
 conv_empty(c);                         /* the long results the model could read back and the folders granted go with it */
 wpe_rec_clear(&c->rec, name);
 c->save_pending = 0;                   /* what waited to be saved was cleared with the rest */
 if (ws_cli_owner == c) wpe_conv_arm_cli(c);
 if (mine) wpe_conv_clear_end();
 wpe_ai_trace("session reset");
 return 1;
}

/* ---- what waits for the record's lock: one try on the loop's timer, never a wait ---- */

/** How long the loop leaves what waits for the record before it tries again (milliseconds). */
#define WS_RETRY_MS 250

static int ws_retry_timer = WPE_TIMER_NONE;

/**
 * ws_try_waiting - Save, once, each conversation whose save waited for the record's lock, when the lock is free.
 * Return: how many wait because the record is held (the timer tries those again).  A write that fails is not counted:
 * the timer does not try it again (a read-only folder would be tried for ever); the next save and the editor's end do.
 *
 * The last state of a conversation wins: what is written is joined with the file by the names of its turns.  A write
 * that fails after the lock is free is said once, in a notice, and the save stays waiting.
 */
static int ws_try_waiting(void)
{
 WpeWriteOutcome wo;
 int i, lock, held = 0;

 for (i = 0; i < WS_CONV_MAX; i++) {
  WpeConv *c = &ws_convs[i];
  if (!c->in_use || !c->save_pending) continue;
  lock = ws_record_lock_take();
  if (lock == WS_LOCK_BUSY) { held++; continue; }
  if (conv_write_locked(c, 0, &wo) != 0) {
   if (!c->fail_told)
    (void)wpe_paint_notice_keep("the conversation with the assistant could not be written to the state folder: it is kept here and tried again with the next save",
                                E_NOTICE_OK_BOX);
   c->fail_told = 1;
  } else {
   c->save_pending = c->fail_told = 0;
  }
  ws_record_lock_give(lock);
 }
 return held;
}

/** ws_retry_fire - The loop's timer for what waits: try, and wait for the next turn when the record is still held. */
static void ws_retry_fire(void *data)
{
 (void)data;
 ws_retry_timer = WPE_TIMER_NONE;               /* a one-shot is gone once it has run */
 if (ws_try_waiting() > 0)
  ws_retry_arm();
}

/** ws_retry_arm - Arm the loop's timer for what waits, once. */
static void ws_retry_arm(void)
{
 if (ws_retry_timer != WPE_TIMER_NONE) return;
 ws_retry_timer = wpe_timer_add(WS_RETRY_MS, 0, ws_retry_fire, NULL);
 if (ws_retry_timer < 0) ws_retry_timer = WPE_TIMER_NONE;
}

/** wpe_conv_flush_pending - See we_ai.h. */
int wpe_conv_flush_pending(void)
{
 int i, kept_not = 0;

 (void)ws_try_waiting();
 for (i = 0; i < WS_CONV_MAX; i++)
  if (ws_convs[i].in_use && ws_convs[i].save_pending) kept_not++;
 if (kept_not > 0)                               /* a clear never waits, so the only thing not done at the end is a save */
  (void)wpe_paint_notice_keep("the conversation with the assistant could not be kept: its record was held by another editor or could not be written",
                              E_NOTICE_OK_BOX);
 return kept_not;
}

#endif /* WPE_AI */

typedef int wpe_ai_ws_translation_unit;
