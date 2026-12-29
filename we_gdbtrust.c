/* we_gdbtrust.c -- which folders of the user's own gdb set-up are trusted in the editor too.
 *
 * See we_gdbtrust.h.  Three parts: the question to gdb (what does the user's
 * own set-up trust?), the ground a project's files may lie in, and the judge
 * of one entry against that ground.
 */
#include "we_gdbtrust.h"
#include "we_fmt.h"
#include "we_places.h"
#include "we_seen.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- the ground ------------------------------------------------------------- */

/* A folder that holds one of these is the top of a checkout. */
static const char *const gdbtrust_marks[] = { ".git", ".hg", ".svn", NULL };

/** gdbtrust_same_place - Are two paths one file or folder, by name or by what they are? */
static int gdbtrust_same_place(const char *a, const char *b)
{
 struct stat sa, sb;
 WpeSeenIdent ia, ib;

 if (!strcmp(a, b))
  return 1;
 if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
  return 0;
 wpe_seen_ident_of(&sa, &ia);
 wpe_seen_ident_of(&sb, &ib);
 return wpe_seen_ident_same(&ia, &ib);
}

/**
 * gdbtrust_cut - Cut a resolved path to the folder above it.
 * Return: 1, or 0 when it is the root already.
 */
static int gdbtrust_cut(char *path)
{
 char *slash = strrchr(path, '/');

 if (!slash || !path[1])
  return 0;
 if (slash == path)
  slash++;
 *slash = '\0';
 return 1;
}

/**
 * gdbtrust_holds - Is @inner the place @outer, or below it?
 * @outer, @inner: resolved paths.
 *
 * Each folder on the way is compared by what it is as well as by its name, so
 * a folder mounted at a second place, or written in other letters where the
 * file system takes both, is not taken for another one.
 */
static int gdbtrust_holds(const char *outer, const char *inner)
{
 char walk[WPE_PATH_SIZE];

 if (wpe_path_copy(walk, sizeof walk, inner) != 0)
  return 1;                    /* cannot be told: the careful answer */
 do
 {
  if (gdbtrust_same_place(outer, walk))
   return 1;
 } while (gdbtrust_cut(walk));
 return 0;
}

/**
 * wpe_gdbtrust_ground_start - Begin the ground.
 * @g: the ground; @home: the user's HOME, or NULL.
 *
 * Without a home nobody can tell which files are the user's: nothing is admitted.
 */
void wpe_gdbtrust_ground_start(WpeGdbGround *g, const char *home)
{
 memset(g, 0, sizeof *g);
 if (!home || home[0] != '/' || wpe_path_copy(g->home, sizeof g->home, home) != 0 ||
     !realpath(home, g->home_real))
 {
  g->home[0] = '\0';
  g->home_real[0] = '\0';
  g->unsure = 1;
 }
}

/** gdbtrust_ground_keep - Keep one resolved folder, once. */
static void gdbtrust_ground_keep(WpeGdbGround *g, const char *real)
{
 int i;

 for (i = 0; i < g->n; i++)
  if (!strcmp(g->folder[i], real))
   return;
 if (g->n >= WPE_GDBTRUST_GROUND_MAX || !(g->folder[g->n] = strdup(real)))
 {
  g->unsure = 1;
  return;
 }
 g->n++;
}

/** gdbtrust_is_checkout - Does this folder hold the mark of a checkout's top? */
static int gdbtrust_is_checkout(const char *folder)
{
 char mark[WPE_PATH_SIZE];
 struct stat st;
 int i;

 for (i = 0; gdbtrust_marks[i]; i++)
  if (wpe_path_join(mark, sizeof mark, folder, gdbtrust_marks[i]) == 0 && lstat(mark, &st) == 0)
   return 1;
 return 0;
}

/**
 * wpe_gdbtrust_ground_add - A folder the project's files may lie in, and the
 * top of every checkout that holds it.
 * @g: the ground; @folder: the folder, or NULL for none.
 *
 * A folder that is gone, or that cannot be reached, may have been the one an
 * entry lies in: in doubt nothing is admitted.
 */
void wpe_gdbtrust_ground_add(WpeGdbGround *g, const char *folder)
{
 char real[WPE_PATH_SIZE];

 if (!folder || !folder[0])
  return;
 if (!realpath(folder, real))
 {
  g->unsure = 1;
  return;
 }
 gdbtrust_ground_keep(g, real);
 while (gdbtrust_cut(real))
  if (gdbtrust_is_checkout(real))
   gdbtrust_ground_keep(g, real);
}

/**
 * wpe_gdbtrust_ground_add_file - The folder a file really lies in, its links followed.
 * @g: the ground; @file: the program, or NULL for none; @dir: the folder a
 * relative name is read from.
 *
 * A program that is not built yet lies in the folder its name gives.
 */
void wpe_gdbtrust_ground_add_file(WpeGdbGround *g, const char *file, const char *dir)
{
 char real[WPE_PATH_SIZE];

 if (!file || !file[0])
  return;
 if (wpe_startplan_resolve(file, dir, real, sizeof real) < 0 || !gdbtrust_cut(real))
 {
  g->unsure = 1;
  return;
 }
 wpe_gdbtrust_ground_add(g, real);
}

/** wpe_gdbtrust_ground_free - Give back what the ground keeps. */
void wpe_gdbtrust_ground_free(WpeGdbGround *g)
{
 while (g->n > 0)
  free(g->folder[--g->n]);
}

/**
 * gdbtrust_ground_refusal - Why does this resolved entry reach the project?
 * Return: NULL when it does not.
 *
 * An entry may never hold a folder of the ground.  It may not lie in one
 * either, but for the user's home and the folders above it: an editor started
 * at home would else drop ~/printers.
 */
static const char *gdbtrust_ground_refusal(const WpeGdbGround *g, const char *real)
{
 int i;

 if (g->unsure)
  return "the project's folders could not all be compared with it";
 for (i = 0; i < g->n; i++)
 {
  if (gdbtrust_holds(real, g->folder[i]))
   return "it holds the project";
  if (g->home_real[0] && gdbtrust_holds(g->folder[i], g->home_real))
   continue;
  if (gdbtrust_holds(g->folder[i], real))
   return "it is in the project";
 }
 return NULL;
}

/* ---- one entry -------------------------------------------------------------- */

/* The entries the pin has already. */
#define GDBTRUST_DEBUGDIR "$debugdir"
#define GDBTRUST_DATADIR  "$datadir/auto-load"

/**
 * gdbtrust_expand - The path an entry means, as gdb reads it: "~" and "~/" are
 * the user's HOME.
 * Return: 0, or -1 when it does not fit or there is no HOME.
 */
static int gdbtrust_expand(const WpeGdbGround *g, const char *entry, char *out, size_t n)
{
 if (entry[0] != '~')
  return wpe_path_copy(out, n, entry);
 if (!g->home[0] || wpe_path_copy(out, n, g->home) != 0)
  return -1;
 return wpe_path_cat(out, n, entry + 1);
}

/**
 * wpe_gdbtrust_judge - May gdb, started by the editor, trust this entry of the user's?
 * @g: the ground; @entry: as gdb's safe-path holds it; @real/@n: receive the
 * place to give gdb, links resolved; @why: receives the reason of a refusal,
 * worded to follow "because ".
 * Return: WPE_GDBTRUST_*.
 */
int wpe_gdbtrust_judge(const WpeGdbGround *g, const char *entry, char *real, size_t n,
                       const char **why)
{
 char path[WPE_PATH_SIZE], resolved[WPE_PATH_SIZE], arg[E_D_REQ_CMD_MAX];

 *why = NULL;
 if (!entry[0] || !strcmp(entry, GDBTRUST_DEBUGDIR) || !strcmp(entry, GDBTRUST_DATADIR))
  return WPE_GDBTRUST_NOTHING;
 if (entry[0] != '/' && strcmp(entry, "~") != 0 && strncmp(entry, "~/", 2) != 0)
 {
  *why = "it is not a whole path";
  return WPE_GDBTRUST_LEFT_OUT;
 }
 if (gdbtrust_expand(g, entry, path, sizeof path) != 0)
 {
  *why = "the editor cannot hold its whole path";
  return WPE_GDBTRUST_LEFT_OUT;
 }
 if (!realpath(path, resolved))
 {
  if (!strpbrk(entry, "*?["))
   return WPE_GDBTRUST_NOTHING;
  *why = "it is a pattern, not a folder";
  return WPE_GDBTRUST_LEFT_OUT;
 }
 *why = gdbtrust_ground_refusal(g, resolved);
 if (!*why && wpe_startplan_gdb_safe_path_arg(arg, sizeof arg, resolved) < 0)
  *why = "gdb cannot be given its name";
 if (!*why)
  *why = wpe_places_planting_refusal(resolved);
 if (!*why && wpe_path_copy(real, n, resolved) != 0)
  *why = "the editor cannot hold its whole path";
 return *why ? WPE_GDBTRUST_LEFT_OUT : WPE_GDBTRUST_ADMITTED;
}

/**
 * wpe_gdbtrust_admit - Put into a start plan which of the user's entries gdb is given.
 * @p: the plan; @g: the ground; @list: gdb's safe-path, or NULL when gdb did not say it.
 */
void wpe_gdbtrust_admit(WpeStartPlan *p, const WpeGdbGround *g, const char *list)
{
 char real[WPE_PATH_SIZE];
 const char *why;
 char *copy, *entry, *next;
 int given = 0, said;

 if (!g->home_real[0])
 {
  wpe_startplan_trust_left(p, "", "HOME names no folder");
  return;
 }
 if (!list)
 {
  wpe_startplan_trust_left(p, "", "gdb did not say which they are");
  return;
 }
 if (!(copy = strdup(list)))
  return;
 for (entry = copy; entry; entry = next)
 {
  if ((next = strchr(entry, ':')) != NULL)
   *next++ = '\0';
  said = wpe_gdbtrust_judge(g, entry, real, sizeof real, &why);
  if (said == WPE_GDBTRUST_ADMITTED && given >= WPE_GDBTRUST_MAX)
  {
   said = WPE_GDBTRUST_LEFT_OUT;
   why = "the editor gives gdb 16 entries at most";
  }
  if (said == WPE_GDBTRUST_ADMITTED && wpe_startplan_trust(p, real) == 0)
   given++;
  if (said == WPE_GDBTRUST_LEFT_OUT)
   wpe_startplan_trust_left(p, entry, why);
 }
 free(copy);
}

/**
 * wpe_gdbtrust_first_time - Is this the first time an entry left out is told?
 * @entry: as the plan holds it.
 *
 * The user reads the reason once while the editor runs, not at every start.
 * Return: 1 the first time (or without memory to remember it), else 0.
 */
int wpe_gdbtrust_first_time(const char *entry)
{
 static char **told;
 static size_t n;
 char **grown;
 size_t i;

 for (i = 0; i < n; i++)
  if (!strcmp(told[i], entry))
   return 0;
 if (!(grown = realloc(told, (n + 1) * sizeof *grown)))
  return 1;
 told = grown;
 if ((told[n] = strdup(entry)) != NULL)
  n++;
 return 1;
}

/* ---- the question ----------------------------------------------------------- */

#define GDBTRUST_LIMIT_MS 5000L
#define GDBTRUST_SAID_MAX 65536
#define GDBTRUST_VALUE    "^done,value=\""

/** gdbtrust_octal - Is this an octal digit? */
static int gdbtrust_octal(char c)
{
 return c >= '0' && c <= '7';
}

/**
 * gdbtrust_unescape - One character of an MI c-string.
 * @at: moved past it; Return: the byte it stands for.
 */
static char gdbtrust_unescape(const char **at)
{
 const char *s = *at;
 int byte = 0, i;

 if (*s != '\\' || !s[1])
 {
  *at = s + 1;
  return *s;
 }
 s++;
 if (!gdbtrust_octal(*s))
 {
  *at = s + 1;
  return *s;
 }
 for (i = 0; i < 3 && gdbtrust_octal(*s); i++)
  byte = byte * 8 + (*s++ - '0');
 *at = s;
 return (char)byte;
}

/**
 * wpe_gdbtrust_answer - The safe-path in what gdb printed.
 * @said: gdb's whole output; @list/@n: receive the list, entries cut at ':'.
 *
 * The last answer counts: what the user's own init file prints comes before it.
 * Return: 0, or -1 when there is no whole answer.
 */
int wpe_gdbtrust_answer(const char *said, char *list, size_t n)
{
 const char *at = NULL, *look = said;
 size_t len = 0;

 while ((look = strstr(look, GDBTRUST_VALUE)) != NULL)
  at = look += strlen(GDBTRUST_VALUE);
 if (!at)
  return -1;
 while (*at && *at != '"' && *at != '\n')
 {
  if (len + 1 >= n)
   return -1;
  list[len++] = gdbtrust_unescape(&at);
 }
 list[len] = '\0';
 return *at == '"' ? 0 : -1;
}

/* The init files of the user's, whose change makes the answer old. */
#define GDBTRUST_INITS 3

/** gdbtrust_look - What the user's init files are now. */
static void gdbtrust_look(const char *home, WpeSeen seen[GDBTRUST_INITS], int there[GDBTRUST_INITS])
{
 static const char *const name[GDBTRUST_INITS] = { ".gdbinit", "gdb/gdbinit", "gdb/gdbinit" };
 char chosen[WPE_PATH_SIZE], usual[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
 const char *folder[GDBTRUST_INITS] = { home, chosen, usual };
 struct stat st;
 int i;

 if (wpe_xdg_base(WPE_XDG_CONFIG, home, 1, chosen, sizeof chosen) != 0)
  chosen[0] = '\0';
 if (wpe_xdg_base(WPE_XDG_CONFIG, home, 0, usual, sizeof usual) != 0)
  usual[0] = '\0';
 for (i = 0; i < GDBTRUST_INITS; i++)
 {
  there[i] = folder[i][0] == '/' && wpe_path_join(path, sizeof path, folder[i], name[i]) == 0 &&
             stat(path, &st) == 0;
  if (there[i])
   wpe_seen_from_stat(&seen[i], &st);
 }
}

/** gdbtrust_unchanged - Are the init files what they were at the last question? */
static int gdbtrust_unchanged(const WpeSeen *then, const int *was, const WpeSeen *now, const int *is)
{
 int i;

 for (i = 0; i < GDBTRUST_INITS; i++)
  if (was[i] != is[i] || (is[i] && wpe_seen_judge_untouched(&then[i], &now[i]) != WPE_SEEN_SAME))
   return 0;
 return 1;
}

/**
 * wpe_gdbtrust_list - The safe-path of the user's own gdb set-up.
 * @home: the user's HOME, or NULL: then there is nothing of the user's to ask for.
 *
 * gdb is asked, outside the project's folder and with that folder's init file
 * off, since only gdb knows what an init file and the files it sources set.
 * The answer, also none, is kept until an init file of the user's changes, so
 * a slow init file is waited for once.
 * Return: the list, kept here, or NULL when gdb gave no answer.
 */
const char *wpe_gdbtrust_list(const char *home)
{
 static char list[GDBTRUST_SAID_MAX], said[GDBTRUST_SAID_MAX];
 static WpeSeen then[GDBTRUST_INITS];
 static int was[GDBTRUST_INITS], asked, answered;
 WpeSeen now[GDBTRUST_INITS];
 int is[GDBTRUST_INITS], status = 0;

 if (!home || home[0] != '/')
  return NULL;
 gdbtrust_look(home, now, is);
 if (asked && gdbtrust_unchanged(then, was, now, is))
  return answered ? list : NULL;
 memcpy(then, now, sizeof then);
 memcpy(was, is, sizeof was);
 asked = 1;
 answered = wpe_startplan_ask_gdb_trust(said, sizeof said, GDBTRUST_LIMIT_MS, &status) ==
             WPE_CAPTURE_ENDED &&
            wpe_gdbtrust_answer(said, list, sizeof list) == 0;
 return answered ? list : NULL;
}
