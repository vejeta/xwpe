/* we_startplan.c -- what the editor decided about a program, before it starts.
 *
 * See we_startplan.h.  The owner of one object, the start plan, and of the
 * rules that judge it: a folder value is never an option, every path is
 * resolved with its links followed, a removal outside the folder of the
 * file that supplied it is never done, a write or a read outside it asks,
 * a plan with nothing a folder chose runs without a question, and any other
 * plan runs only when it is the user's own in effect or he said yes to that
 * very plan in that folder.  The children of a planned action are started
 * here and nowhere else.
 */
#include "we_startplan.h"
#include "we_startcmd.h"
#include "we_places.h"
#include "we_fmt.h"
#include "we_read.h"
#include "we_testseam.h"
#include "we_utf8.h"
#include "we_path.h"
#include "we_platform.h"

/* The nouns of a refusal; the plan says nothing of one, it reads less. */
#define STARTPLAN_STARTUP_WHAT "start-up file"
/* What a file that is gone stamps as: it runs nothing, so it is no change to refuse. */
#define STARTPLAN_STAMP_ABSENT "absent"
/* What a stamp is when the text or the section is longer than what is kept. */
#define STARTPLAN_STAMP_TOO_LONG "too long"
#define STARTPLAN_PRODUCT_WHAT "build product"
#define STARTPLAN_PROGRAM_WHAT "program"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* What a path joined from a value is given in front when it would start
   with '-' (an option) or '@' (a response file of options). */
#define STARTPLAN_OPERAND_PREFIX "./"

/* The folder separator, and the root folder that is never a root. */
#define STARTPLAN_SEP       '/'
#define STARTPLAN_SEP_TEXT  "/"

/* Growth of the plan's arrays. */
#define STARTPLAN_GROW 16

/* Room for one trace line. */
#define STARTPLAN_TRACE_MAX 1024

/* How many links to a missing target a path may pass through before it
   counts as one that never ends; past it the path is judged outside. */
#define STARTPLAN_LINKS_MAX 20

/* The environment names a folder's value may expand: where the user is,
   never what he holds. */
static const char *const startplan_env_allowed[] = {
 "HOME", "USER", "LOGNAME", "PWD", "TMPDIR", NULL
};

/* Endings of names that hold a secret: never expanded into a folder's value,
   whatever the list above says. */
static const char *const startplan_env_secret_end[] = {
 "_KEY", "_TOKEN", "_SECRET", "_PASSWORD", NULL
};

static void (*startplan_trace_hook)(const char *line);

/**
 * wpe_startplan_trace_set - Where the owner's trace lines go.
 * @trace: the editor's trace, or NULL (the C tests).
 */
void wpe_startplan_trace_set(void (*trace)(const char *line))
{
 startplan_trace_hook = trace;
}

/** startplan_trace - Write one trace line, when the editor traces. */
static void startplan_trace(const char *fmt, ...) WPE_FMT_PRINTF(1, 2);
static void startplan_trace(const char *fmt, ...)
{
 char line[STARTPLAN_TRACE_MAX];
 va_list ap;

 if (!startplan_trace_hook)
  return;
 va_start(ap, fmt);
 wpe_fmt_vshown(line, sizeof line, fmt, ap);
 va_end(ap);
 startplan_trace_hook(line);
}

/** startplan_or_empty - The text, or "" for none. */
static const char *startplan_or_empty(const char *s)
{
 if (!s)
  return "";
 return s;
}

/** startplan_dup - A malloc'd copy of a text (NULL stays NULL). */
static char *startplan_dup(const char *s)
{
 size_t n;
 char *p;

 if (!s)
  return NULL;
 n = strlen(s) + 1;
 p = malloc(n);
 if (p)
  memcpy(p, s, n);
 return p;
}

/**
 * startplan_grow_to - Make room for one more element of an array.
 * @arr: the array; @n: its length; @size: one element's size; @max: the
 * most elements it takes.
 * Return: 0, or -1 out of memory or past @max.
 */
static int startplan_grow_to(void **arr, int n, size_t size, int max)
{
 void *grown;

 if (n >= max)
  return -1;
 if (n % STARTPLAN_GROW)
  return 0;
 grown = realloc(*arr, (size_t)(n + STARTPLAN_GROW) * size);
 if (!grown)
  return -1;
 *arr = grown;
 return 0;
}

/** startplan_grow - startplan_grow_to, to WPE_STARTPLAN_WORDS_MAX elements. */
static int startplan_grow(void **arr, int n, size_t size)
{
 return startplan_grow_to(arr, n, size, WPE_STARTPLAN_WORDS_MAX);
}

/**
 * startplan_debug_kind_name - The name of a debug session's kind of start.
 * @kind: WPE_START_*.
 * Return: "debug", "debuggee", "debug-compile", "setup-ide", "bsp",
 * "adapter", or "start" for a kind this owner does not know.
 */
static const char *startplan_debug_kind_name(int kind)
{
 if (kind == WPE_START_DEBUGGER)
  return "debug";
 if (kind == WPE_START_DEBUGGEE)
  return "debuggee";
 if (kind == WPE_START_DEBUG_COMPILE)
  return "debug-compile";
 if (kind == WPE_START_SETUP_IDE)
  return "setup-ide";
 if (kind == WPE_START_BUILD_SERVER)
  return "bsp";
 if (kind == WPE_START_DEBUG_ADAPTER)
  return "adapter";
 return "start";
}

/**
 * startplan_user_kind_name - The name of a start the user asks for by a key
 * of the Run menu, File > Shell or opening a file.
 * @kind: WPE_START_*.
 * Return: "run", "script", "make", "shell", "install", "lsp", or the
 * debug session's name for any other kind.
 */
static const char *startplan_user_kind_name(int kind)
{
 if (kind == WPE_START_RUN)
  return "run";
 if (kind == WPE_START_SCRIPT)
  return "script";
 if (kind == WPE_START_MAKE)
  return "make";
 if (kind == WPE_START_SHELL)
  return "shell";
 if (kind == WPE_START_INSTALL)
  return "install";
 if (kind == WPE_START_LANGUAGE_SERVER)
  return "lsp";
 return startplan_debug_kind_name(kind);
}

/**
 * wpe_startplan_kind_name - The name of a kind, as the store's key names it.
 * Return: "build", "project", ..., or "start" for a kind this owner does
 * not know.
 */
const char *wpe_startplan_kind_name(int kind)
{
 if (kind == WPE_START_BUILD)
  return "build";
 if (kind == WPE_START_PROJECT)
  return "project";
 if (kind == WPE_START_PRINT)
  return "print";
 if (kind == WPE_START_MAN)
  return "man";
 if (kind == WPE_START_UNPACK)
  return "unpack";
 if (kind == WPE_START_PROBE)
  return "probe";
 return startplan_user_kind_name(kind);
}

/**
 * wpe_startplan_new - Begin the plan of one user action.
 * @kind: WPE_START_*; @name: the key's second part (the language of a
 * build, the project file's name).
 *
 * One plan per key the user pressed: F9 on a file is one plan for its
 * compile and its link, F9 on a project one plan for every compile, the
 * library and the link.  So the user is asked once per action, never once
 * per file.
 * Return: the empty plan, or NULL out of memory.
 */
WpeStartPlan *wpe_startplan_new(int kind, const char *name)
{
 WpeStartPlan *p = calloc(1, sizeof *p);

 if (!p)
  return NULL;
 p->kind = kind;
 p->origin = WPE_CHILD_ORIGIN_USER;
 p->program_from = WPE_FROM_USER;
 p->name = startplan_dup(startplan_or_empty(name));
 if (!p->name)
 {
  free(p);
  return NULL;
 }
 return p;
}

/** startplan_admit_free - Free the files a path of the plan admits, and what each was. */
static void startplan_admit_free(WpeStartPath *path)
{
 int a;

 for (a = 0; a < path->nadmit; a++)
 {
  free(path->admit[a]);
  free(path->admit_stamp[a]);
 }
 free(path->admit_stamp);
 free(path->admit);
}

/** startplan_trust_free - Free what the plan holds of the user's own gdb trust. */
static void startplan_trust_free(WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->ntrust; i++)
  free(p->trust[i]);
 free(p->trust);
 for (i = 0; i < p->nleft; i++)
  free(p->left[i].entry);
 free(p->left);
}

/**
 * wpe_startplan_free - Free a plan, and the user's own plan it holds.
 * @p: the plan, or NULL.
 */
void wpe_startplan_free(WpeStartPlan *p)
{
 int i;

 if (!p)
  return;
 startplan_trust_free(p);
 for (i = 0; i < p->nword; i++)
 {
  free(p->word[i].text);
  free(p->word[i].source);
 }
 for (i = 0; i < p->npath; i++)
 {
  free(p->path[i].path);
  free(p->path[i].root);
  free(p->path[i].source);
  free(p->path[i].content);
  startplan_admit_free(&p->path[i]);
 }
 for (i = 0; i < p->ninput; i++)
 {
  free(p->input[i].text);
  free(p->input[i].source);
  free(p->input[i].file);
 }
 free(p->input);
 for (i = 0; i < p->ninit; i++)
 {
  free(p->init[i].text);
  free(p->init[i].source);
 }
 free(p->init);
 free(p->program_dir);
 free(p->program_source);
 if (p->debug_dir)
  wpe_startplan_debug_dir_end(p->debug_dir);
 free(p->debug_dir);
 free(p->launch_cwd);
 free(p->chose);
 for (i = 0; i < p->nvalue; i++)
 {
  free(p->value[i].file);
  free(p->value[i].key);
  free(p->value[i].raw);
  free(p->value[i].expanded);
 }
 free(p->word);
 for (i = 0; i < p->nenv; i++)
  free(p->env[i]);
 free(p->env);
 free(p->path);
 free(p->value);
 free(p->name);
 free(p->file);
 free(p->folder);
 free(p->cwd);
 free(p->text);
 wpe_startplan_free(p->own);
 free(p);
}

/**
 * wpe_startplan_key - The store's key of a plan: "<kind>/<name>".
 * @p: the plan; @out/@sz: receive it.
 * Return: 0, or -1 when it does not fit.
 */
int wpe_startplan_key(const WpeStartPlan *p, char *out, size_t sz)
{
 if (wpe_fmt_whole(out, sz, "%s/%s", wpe_startplan_kind_name(p->kind), p->name) != WPE_FMT_OK)
  return -1;
 return 0;
}

/**
 * startplan_realpath_dup - A folder resolved, links followed, malloc'd.
 * Return: the resolved folder, or NULL when it cannot be followed.
 */
static char *startplan_realpath_dup(const char *dir)
{
 char real[WPE_PATH_SIZE];

 if (!dir || !*dir || !realpath(dir, real))
  return NULL;
 return startplan_dup(real);
}

/**
 * wpe_startplan_set_file - Name the folder file that supplied the plan's values.
 * @p: the plan; @file: the file as the user knows it ("./xwperc", "demo.prj");
 * @folder: the folder that holds it.
 *
 * The answer the user gives is kept for that folder, and the box's title
 * names the file.
 * Return: 0, or -1 when the folder cannot be followed (the plan then asks
 * and remembers nothing).
 */
int wpe_startplan_set_file(WpeStartPlan *p, const char *file, const char *folder)
{
 free(p->file);
 free(p->folder);
 p->file = startplan_dup(file);
 p->folder = startplan_realpath_dup(folder);
 return p->folder ? 0 : -1;
}

/**
 * startplan_base - The folder a relative path of the plan means, and the
 * start-up files are listed from: the program's folder when the debugger
 * starts apart from it, else the working folder.
 * @p: the plan.
 * Return: the folder, or NULL when the plan has none.
 */
static const char *startplan_base(const WpeStartPlan *p)
{
 if (p->program_dir)
  return p->program_dir;
 return p->cwd;
}

/**
 * wpe_startplan_set_cwd - The folder the plan's children run in.
 * @p: the plan; @dir: the folder.
 * Return: 0, or -1 when it cannot be followed.
 */
int wpe_startplan_set_cwd(WpeStartPlan *p, const char *dir)
{
 free(p->cwd);
 p->cwd = startplan_realpath_dup(dir);
 return p->cwd ? 0 : -1;
}

/**
 * wpe_startplan_word - Add a word the plan's command lines may hold.
 * @p: the plan; @text: the word as execvp gets it; @role: WPE_WORD_*;
 * @from: WPE_FROM_*; @source: where it came from, for the box, or NULL.
 *
 * Every word a child of this action is started with must be one of these
 * (or one of its paths): wpe_startplan_start refuses any other.
 * Return: 0, or -1 out of memory or past the plan's size.
 */
int wpe_startplan_word(WpeStartPlan *p, const char *text, int role, int from,
                       const char *source)
{
 WpeStartWord *w;

 if (!text || startplan_grow((void **)&p->word, p->nword, sizeof *p->word) < 0)
  return -1;
 w = &p->word[p->nword];
 memset(w, 0, sizeof *w);               /* a word is the box's to show unless it is made a guard */
 w->text = startplan_dup(text);
 w->source = startplan_dup(startplan_or_empty(source));
 w->role = role;
 w->from = from;
 w->on_refusal = WPE_REFUSAL_STOPS;
 w->file = NULL;
 if (!w->text || !w->source)
 {
  free(w->text);
  free(w->source);
  return -1;
 }
 p->nword++;
 return 0;
}

/**
 * wpe_startplan_words - Add the words of a value as the build splits it.
 * @p: the plan; @text: the value (an option string, a library list);
 * @role/@from/@source: as wpe_startplan_word, for every word.
 *
 * The value is cut at each single blank, as the build's own split does, so
 * the plan holds exactly the words the command line gets, an empty one
 * between two blanks included.
 * Return: 0, or -1 as wpe_startplan_word.
 */
int wpe_startplan_words(WpeStartPlan *p, const char *text, int role, int from,
                        const char *source)
{
 char *copy, *start, *blank;
 int rc = 0;

 if (!text || !*text)
  return 0;
 if (!(copy = startplan_dup(text)))
  return -1;
 start = copy;
 while (*start && rc == 0)
 {
  blank = strchr(start, ' ');
  if (blank)
   *blank = '\0';
  if (*start)                  /* several blanks part two words as one does */
   rc = wpe_startplan_word(p, start, role, from, source);
  if (!blank)
   break;
  start = blank + 1;
 }
 free(copy);
 return rc;
}

/**
 * wpe_startplan_path - Add a path the start writes, removes or is handed.
 * @p: the plan; @path: as the tool gets it, relative to the plan's working
 * folder or absolute; @role: WPE_PATH_*; @from: WPE_FROM_*; @source: where
 * it came from, for the box; @root: the folder of the file that supplied
 * the value, or NULL (a folder value is then judged against the plan's
 * file's folder, the user's own against the working folder).
 * Return: 0, or -1 out of memory or past the plan's size.
 */
int wpe_startplan_path(WpeStartPlan *p, const char *path, int role, int from,
                       const char *source, const char *root)
{
 WpeStartPath *s;
 char real[WPE_PATH_SIZE];
 int resolved;

 if (!path || startplan_grow_to((void **)&p->path, p->npath, sizeof *p->path,
                                WPE_STARTPLAN_PATHS_MAX) < 0)
  return -1;
 s = &p->path[p->npath];
 memset(s, 0, sizeof *s);
 s->path = startplan_dup(path);
 s->source = startplan_dup(startplan_or_empty(source));
 resolved = root && *root && realpath(root, real);
 s->root = resolved ? startplan_dup(real) : NULL;
 s->role = role;
 s->from = from;
 /* A root that does not resolve is no root; one that resolved and could
    not be kept is out of memory, and the path is refused, not judged
    against another folder. */
 if (!s->path || !s->source || (resolved && !s->root))
 {
  free(s->path);
  free(s->source);
  free(s->root);
  return -1;
 }
 p->npath++;
 return 0;
}

/**
 * wpe_startplan_mark_output - Say what the last path added is to the build.
 * @p: the plan; @output: WPE_OUTPUT_*.
 *
 * A project kept in the home folder builds beside its own file only what
 * is plainly its own (its objects, its sources, a program or library it
 * made before); the sites say which paths those are.
 */
void wpe_startplan_mark_output(WpeStartPlan *p, int output)
{
 if (p && p->npath > 0)
  p->path[p->npath - 1].output = output;
}

/**
 * wpe_startplan_relabel - Correct whose a word of the plan is.
 * @p: the plan; @index: the word; @role/@from: what it is and whose.
 *
 * For a short command built with wpe_startplan_fixed whose words are not
 * all the editor's: the print command a folder's xwperc names is the
 * folder's, and the plan must say so.  The plan is judged again.
 * Return: 0, or -1 for a word the plan does not have.
 */
int wpe_startplan_relabel(WpeStartPlan *p, int index, int role, int from)
{
 if (!p || index < 0 || index >= p->nword)
  return -1;
 p->word[index].role = role;
 p->word[index].from = from;
 wpe_startplan_judge(p);
 return 0;
}

/**
 * wpe_startplan_answered - Record the answer the user gave another question
 * about this very command.
 * @p: the plan; @verdict: WPE_PLAN_RUN.
 *
 * The print command is still asked about by its own question, keyed by the
 * command; its "Run it" (now or remembered) is the plan's, so the plan does
 * not ask a second time.  "Use mine" there puts the user's own command in
 * the plan instead, which is his and needs no answer.
 */
void wpe_startplan_answered(WpeStartPlan *p, int verdict)
{
 if (!p || p->verdict == WPE_PLAN_REFUSED)
  return;
 if (verdict == WPE_PLAN_RUN)
  p->verdict = verdict;
}

/**
 * wpe_startplan_value - Note a value a folder file set, for the box.
 * @p: the plan; @file: the file ("./xwperc", "p.prj"); @key: the key;
 * @raw: the value as the file writes it; @expanded: as the build uses it,
 * or NULL when that is the same.
 *
 * The box lists each one as "From <file>: KEY = value", so the user sees
 * which words of the command are not his, and what $(HOME) became.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_value(WpeStartPlan *p, const char *file, const char *key,
                        const char *raw, const char *expanded)
{
 WpeStartValue *v;

 if (!file || !key || !raw)
  return -1;
 if (startplan_grow((void **)&p->value, p->nvalue, sizeof *p->value) < 0)
  return -1;
 v = &p->value[p->nvalue];
 v->file = startplan_dup(file);
 v->key = startplan_dup(key);
 v->raw = startplan_dup(raw);
 v->expanded = (expanded && strcmp(expanded, raw) != 0) ? startplan_dup(expanded) : NULL;
 if (!v->file || !v->key || !v->raw)
 {
  free(v->file);
  free(v->key);
  free(v->raw);
  free(v->expanded);
  return -1;
 }
 p->nvalue++;
 return 0;
}

/**
 * wpe_startplan_set_own - The plan "Use mine" starts instead.
 * @p: the plan; @own: the same action with the user's own values (taken),
 * or NULL when he has none.
 */
void wpe_startplan_set_own(WpeStartPlan *p, WpeStartPlan *own)
{
 wpe_startplan_free(p->own);
 p->own = own;
}

/**
 * startplan_needs_prefix - Would a program take this word for something else?
 * Return: 1 when it starts with '-' (an option) or '@' (a response file).
 */
static int startplan_needs_prefix(const char *word)
{
 return word[0] == '-' || word[0] == '@';
}

/**
 * wpe_startplan_operand - The one way a path reaches a command line.
 * @out/@n: receive the path; @dir: a folder, with or without its trailing
 * separator, or NULL (or "") for a word that is a path already;
 * @name: the file's name.
 *
 * A path built from a value a folder sets (Exedir, the object and program
 * names, FILES, LIBNAME) that would start with '-' or '@' gets "./" in
 * front, so it is only ever the file it names, never an option or a
 * response file a compiler reads more options out of.  A path that does
 * not fit is refused, never cut: a cut path is another file.
 * Return: 0, or -1 when it does not fit.
 */
int wpe_startplan_operand(char *out, size_t n, const char *dir, const char *name)
{
 size_t len = dir ? strlen(dir) : 0;
 const char *prefix = "", *first;
 int how;

 if (!out || !n || !name)
  return -1;
 if (len > 0)
  first = dir;
 else
  first = name;
 if (startplan_needs_prefix(first))
  prefix = STARTPLAN_OPERAND_PREFIX;
 if (len == 0)
  how = wpe_fmt_whole(out, n, "%s%s", prefix, name);
 else if (dir[len - 1] == STARTPLAN_SEP)
  how = wpe_fmt_whole(out, n, "%s%s%s", prefix, dir, name);
 else
  how = wpe_fmt_whole(out, n, "%s%s%c%s", prefix, dir, STARTPLAN_SEP, name);
 if (how != WPE_FMT_OK)
  return -1;
 return 0;
}

/**
 * wpe_startplan_operand_in - The path of a file the user named, as the
 * program that runs it gets it.
 * @out/@n: receive the path; @dir: the folder a bare or relative name is
 * in; @name: the name as picked or typed.
 *
 * A name typed with its folder ("/usr/bin/id") is kept as typed.  Any other
 * is a file of @dir, so it gets the folder in front ("./name") and is never
 * looked up on PATH.
 * Return: 0, or -1 when it does not fit.
 */
int wpe_startplan_operand_in(char *out, size_t n, const char *dir, const char *name)
{
 if (name && name[0] == STARTPLAN_SEP)
  return wpe_startplan_operand(out, n, NULL, name);
 return wpe_startplan_operand(out, n, dir, name);
}

/**
 * startplan_append - Append one component to a resolved path.
 * @out/@sz: the path so far ("/" or "/a/b"); @comp: the component.
 * Return: 0, or -1 when it does not fit, with errno ENAMETOOLONG.
 */
static int startplan_append(char *out, size_t sz, const char *comp)
{
 size_t len = strlen(out), clen = strlen(comp);
 size_t sep = (len > 0 && out[len - 1] == STARTPLAN_SEP) ? 0 : 1;

 if (len + sep + clen + 1 > sz)
 {
  errno = ENAMETOOLONG;
  return -1;
 }
 if (sep)
  out[len++] = STARTPLAN_SEP;
 memcpy(out + len, comp, clen + 1);
 return 0;
}

/** startplan_up - Go to the parent of a resolved path ("/" stays "/"). */
static void startplan_up(char *out)
{
 char *slash = strrchr(out, STARTPLAN_SEP);

 if (!slash || slash == out)
  out[1] = '\0';
 else
  *slash = '\0';
}

static int startplan_resolve_at(const char *path, const char *cwd, char *out, size_t sz,
                                int depth);

/**
 * startplan_system_refused_path - Did the system itself say the path is too long?
 *
 * Called right after realpath or lstat failed.  The system's limit is its
 * own (4096 on Linux, 1024 on macOS and the BSDs) and may be lower than the
 * editor's buffers, so a program path the buffers hold can still be one the
 * system will not take.  That answer, ENAMETOOLONG, is a refusal with its
 * own reason ("longer than the system allows"), never a component that is
 * "not made yet": taking it for missing would let a path through that the
 * debugger then cannot open.
 * Return: 1 when the last failure was ENAMETOOLONG (errno is left as it is).
 */
static int startplan_system_refused_path(void)
{
 return errno == ENAMETOOLONG;
}

/**
 * startplan_follow_dangling - Follow a link whose target is not there yet.
 * @out/@sz: the resolved path so far, ending in the missing component;
 * @depth: how many links were followed to get here.
 *
 * A linker or a compiler told to write a link that points nowhere writes
 * through it and creates the target, so a project that ships "demo ->
 * ~/.local/bin/git" would put the program there while the path still looks
 * like one inside its folder.  The plan takes the link's target instead.
 * Return: 0 (@out is the target, or unchanged when it is no link), or -1
 * for a link that cannot be read or that never ends.
 */
static int startplan_follow_dangling(char *out, size_t sz, int depth)
{
 char target[WPE_STARTPLAN_PATH_MAX], parent[WPE_STARTPLAN_PATH_MAX];
 struct stat st;
 ssize_t n;

 if (lstat(out, &st) != 0)
  return startplan_system_refused_path() ? -1 : 0;
 if (!S_ISLNK(st.st_mode))
  return 0;
 if (depth >= STARTPLAN_LINKS_MAX)
  return -1;
 if (strlen(out) + 1 > sizeof parent)
 {
  errno = ENAMETOOLONG;
  return -1;
 }
 n = readlink(out, target, sizeof target - 1);
 if (n <= 0)
  return -1;
 target[n] = '\0';
 memcpy(parent, out, strlen(out) + 1);
 startplan_up(parent);
 return startplan_resolve_at(target, parent, out, sz, depth + 1);
}

/**
 * startplan_step - Take one component of a path being resolved.
 * @out/@sz: the resolved path so far; @comp: the component;
 * @exists: 1 while every component so far exists, kept up to date;
 * @depth: how many links were followed to get here.
 *
 * While the path exists each component is followed through its link, so a
 * folder that is a link to elsewhere resolves to elsewhere; a link that
 * points nowhere yet is followed to where it points.  From the first
 * missing component on, the rest is taken as written, ".." going up.
 * Return: 0, or -1 when it does not fit or a link cannot be followed.
 */
static int startplan_step(char *out, size_t sz, const char *comp, int *exists, int depth)
{
 char real[WPE_PATH_SIZE];

 if (strcmp(comp, ".") == 0 || !*comp)
  return 0;
 if (strcmp(comp, "..") == 0)
 {
  startplan_up(out);
  return 0;
 }
 if (startplan_append(out, sz, comp) < 0)
  return -1;
 if (!*exists)
  return 0;
 if (!realpath(out, real))
 {
  if (startplan_system_refused_path())
   return -1;
  *exists = 0;
  return startplan_follow_dangling(out, sz, depth);
 }
 if (strlen(real) + 1 > sz)
 {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(out, real, strlen(real) + 1);
 return 0;
}

/**
 * wpe_startplan_resolve - Where a path really is.
 * @path: the path, absolute or relative to @cwd; @cwd: the folder the tool
 * runs in (resolved), or NULL for the editor's own; @out/@sz: receive it.
 *
 * Every link in the path is followed, the last component's too, so a
 * folder or an object that is a link out of the tree resolves outside it,
 * and so does a link whose target is not made yet; a missing tail (an
 * output not made yet) is kept as written.
 * Return: 0, or -1 when it cannot be resolved; errno is ENAMETOOLONG when
 * the reason is that the path does not fit E_D_REQ_PATH_MAX.
 */
int wpe_startplan_resolve(const char *path, const char *cwd, char *out, size_t sz)
{
 return startplan_resolve_at(path, cwd, out, sz, 0);
}

/**
 * startplan_resolve_at - wpe_startplan_resolve, @depth links in.
 * Return: as wpe_startplan_resolve.
 */
static int startplan_resolve_at(const char *path, const char *cwd, char *out, size_t sz,
                                int depth)
{
 char work[WPE_STARTPLAN_PATH_MAX], here[WPE_PATH_SIZE];
 char *comp, *save = NULL;
 int exists = 1;

 if (!path || !*path || sz < 2)
  return -1;
 if (path[0] == STARTPLAN_SEP)
  snprintf(out, sz, "%s", STARTPLAN_SEP_TEXT);
 else if (cwd && *cwd)
 {
  if (strlen(cwd) + 1 > sz)
  {
   errno = ENAMETOOLONG;
   return -1;
  }
  memcpy(out, cwd, strlen(cwd) + 1);
 }
 else if (getcwd(here, sizeof here) && strlen(here) + 1 <= sz)
  memcpy(out, here, strlen(here) + 1);
 else
  return -1;
 if (strlen(path) + 1 > sizeof work)
 {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(work, path, strlen(path) + 1);
 for (comp = strtok_r(work, STARTPLAN_SEP_TEXT, &save); comp;
      comp = strtok_r(NULL, STARTPLAN_SEP_TEXT, &save))
  if (startplan_step(out, sz, comp, &exists, depth) < 0)
   return -1;
 return 0;
}

/**
 * startplan_under - Does a resolved path lie in a resolved folder?
 * Return: 1 when @path is @dir or below it.
 */
static int startplan_under(const char *path, const char *dir)
{
 size_t n = strlen(dir);

 if (n == 0)
  return 0;
 if (n == 1 && dir[0] == STARTPLAN_SEP)
  return 1;
 if (strncmp(path, dir, n) != 0)
  return 0;
 return path[n] == '\0' || path[n] == STARTPLAN_SEP;
}

/**
 * startplan_home - The home folder, resolved.
 * @out: receives it (WPE_PATH_SIZE bytes).
 *
 * The user's home as we_places.c gives it ($HOME when absolute, else the user
 * database's entry): an editor started without $HOME must still never take
 * the home folder for a project's own, or ~/.local/bin would be "inside" it.
 * Return: 1 when it is known.
 */
static int startplan_home(char *out)
{
 char home[WPE_PATH_SIZE];

 return wpe_user_home(home, sizeof home) == 0 && realpath(home, out) != NULL;
}

/**
 * wpe_startplan_root_usable - May this folder be what "inside" means?
 * @root: a resolved folder.
 *
 * Not "/", not the home folder and not any folder above it: a project that
 * lives in the home folder, or an editor started there, must not make
 * ~/.local/bin or ~/.ssh "inside the folder".
 * Return: 1 when it may.
 */
int wpe_startplan_root_usable(const char *root)
{
 char home[WPE_PATH_SIZE];

 if (!root || !*root || strcmp(root, STARTPLAN_SEP_TEXT) == 0)
  return 0;
 if (startplan_home(home) && startplan_under(home, root))
  return 0;
 return 1;
}

/**
 * startplan_is_home - Is this resolved folder the home folder itself?
 * Return: 1 when it is.
 */
static int startplan_is_home(const char *dir)
{
 char home[WPE_PATH_SIZE];

 return startplan_home(home) && strcmp(home, dir) == 0;
}

/* The first bytes of what a compile or a link writes on a system.
   ELF: elf(5), Linux and the BSDs.  ar: ar(5), a static library.
   Mach-O: <mach-o/loader.h> and <mach-o/fat.h>, macOS; a thin file starts
   with MH_MAGIC (0xfeedface), MH_MAGIC_64 (0xfeedfacf) or the same
   numbers byte-swapped (MH_CIGAM, MH_CIGAM_64), a universal file with
   FAT_MAGIC (0xcafebabe) or FAT_MAGIC_64 (0xcafebabf), always big-endian.
   0xcafebabe also starts a Java class file, which a compile of Java
   writes too; both are build output, so the plan need not tell them apart. */
#define STARTPLAN_ELF_MAGIC "\177ELF"
#define STARTPLAN_AR_MAGIC  "!<arch>\n"
#define STARTPLAN_MACHO_MAGIC_32     "\xfe\xed\xfa\xce"
#define STARTPLAN_MACHO_MAGIC_32_SW  "\xce\xfa\xed\xfe"
#define STARTPLAN_MACHO_MAGIC_64     "\xfe\xed\xfa\xcf"
#define STARTPLAN_MACHO_MAGIC_64_SW  "\xcf\xfa\xed\xfe"
#define STARTPLAN_FAT_MAGIC          "\xca\xfe\xba\xbe"
#define STARTPLAN_FAT_MAGIC_64       "\xca\xfe\xba\xbf"
#define STARTPLAN_MAGIC_MAX 8
#define STARTPLAN_LIB_SUFFIX ".a"
#define STARTPLAN_LIB_SUFFIX_LEN 2

/**
 * startplan_beside - Is a path a file directly in a folder, not a dot file?
 * @path: the resolved path; @root: the folder, resolved.
 * Return: 1 for such a file.
 */
static int startplan_beside(const char *path, const char *root)
{
 size_t n = strlen(root);
 const char *name;

 if (strncmp(path, root, n) != 0 || path[n] != STARTPLAN_SEP)
  return 0;
 name = path + n + 1;
 return *name && *name != '.' && !strchr(name, STARTPLAN_SEP);
}

/**
 * startplan_starts_with - Does an open file begin with these bytes?
 * @fd: the file; @magic: the bytes.
 * Return: 1 when it does.
 */
static int startplan_starts_with(int fd, const char *magic)
{
 char head[STARTPLAN_MAGIC_MAX];
 size_t n = strlen(magic);

 if (lseek(fd, 0, SEEK_SET) != 0 || read(fd, head, n) != (ssize_t)n)
  return 0;
 return memcmp(head, magic, n) == 0;
}

/**
 * startplan_is_program_or_object - Is an open file a program or an object
 * that a compiler or a linker writes on this system?
 * @fd: the file.
 *
 * ELF on Linux and the BSDs, Mach-O on macOS (thin, either byte order, 32
 * or 64 bit, or universal).  This is why a second F9 on any of them does
 * not ask about the program and the objects the first F9 wrote.
 * Return: 1 when it starts like one.
 */
static int startplan_is_program_or_object(int fd)
{
 return startplan_starts_with(fd, STARTPLAN_ELF_MAGIC) ||
        startplan_starts_with(fd, STARTPLAN_MACHO_MAGIC_32) ||
        startplan_starts_with(fd, STARTPLAN_MACHO_MAGIC_32_SW) ||
        startplan_starts_with(fd, STARTPLAN_MACHO_MAGIC_64) ||
        startplan_starts_with(fd, STARTPLAN_MACHO_MAGIC_64_SW) ||
        startplan_starts_with(fd, STARTPLAN_FAT_MAGIC) ||
        startplan_starts_with(fd, STARTPLAN_FAT_MAGIC_64);
}

/**
 * startplan_is_build_output - May a compile or a link write this path over
 * what is there?
 * @path: the resolved path.
 *
 * Only when nothing is there yet, or a regular file (not a link) that a
 * compile or a link made before: a program or object (ELF or Mach-O), or,
 * for a library named `*.a`, an ar archive.  A text, a script, a downloaded
 * package (a .deb is an ar archive too) or anything else the user keeps
 * there is not the build's to overwrite, so only that is asked about.
 * @library: 1 when the path is a library the build makes, named `*.a`.
 * Return: 1 when it may.
 */
static int startplan_is_build_output(const char *path, int library)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN_NOFOLLOW(STARTPLAN_PRODUCT_WHAT);
 WpeReadOutcome o;
 int fd, ok;

 fd = wpe_read_open(path, &ask, &o);
 if (fd < 0)
  return wpe_read_outcome_missing(&o);   /* nothing there yet: the build may make it */
 ok = startplan_is_program_or_object(fd);
 if (!ok && library)
  ok = startplan_starts_with(fd, STARTPLAN_AR_MAGIC);
 close(fd);
 return ok;
}

/**
 * startplan_is_static_library - Is a build product a static library?
 * @path: the resolved path.
 *
 * Only a product named `*.a` may be found as an ar archive: a program
 * named like a package (`tool.deb`) or anything else must be a program or
 * an object (ELF or Mach-O), so a
 * project can never overwrite a downloaded archive the user keeps beside it.
 * Return: 1 for a name ending in ".a".
 */
static int startplan_is_static_library(const char *path)
{
 size_t n = strlen(path);

 return n > STARTPLAN_LIB_SUFFIX_LEN &&
        strcmp(path + n - STARTPLAN_LIB_SUFFIX_LEN, STARTPLAN_LIB_SUFFIX) == 0;
}

/**
 * startplan_flat_in_home - Is a path a project in the home folder names its own?
 * @s: the path, resolved; @root: the home folder, resolved.
 *
 * The home folder is never a root: a project kept there does not make
 * ~/.local/bin, ~/.ssh or ~/notes.txt "inside".  Right beside its own file
 * it still builds what is plainly its own: its FILES themselves, read, and
 * the objects of its FILES and its program or library when that path is
 * new or holds what a compile or a link made.  Everything else there (a
 * text that happens to be named like an object, a script, a dot file) is
 * asked about, and not removed.
 * Return: 1 when it is the project's own.
 */
static int startplan_flat_in_home(const WpeStartPath *s, const char *root)
{
 if (!startplan_beside(s->resolved, root))
  return 0;
 if (s->output == WPE_OUTPUT_SOURCE)
  return 1;
 if (s->output == WPE_OUTPUT_OBJECT)
  return startplan_is_build_output(s->resolved, 0);
 if (s->output == WPE_OUTPUT_PRODUCT)
  return startplan_is_build_output(s->resolved,
                                   startplan_is_static_library(s->resolved));
 return 0;
}

/**
 * startplan_root_of - The folder a path is judged against.
 * @p: the plan; @s: the path.
 * Return: the path's own root, else the plan's file's folder for a folder
 * value, else the working folder; NULL when there is none.
 */
static const char *startplan_root_of(const WpeStartPlan *p, const WpeStartPath *s)
{
 if (s->root)
  return s->root;
 if (s->from == WPE_FROM_FOLDER)
  return p->folder;
 return startplan_base(p);
}

/**
 * startplan_inside - Is a resolved path inside the folder it is judged against?
 * @p: the plan; @s: the path, resolved.
 *
 * A folder's value is inside only under a usable root (not "/", not the
 * home folder or above); for a file kept in the home folder itself, only
 * what it writes right beside it (startplan_flat_in_home).  The user's own
 * value is judged against the folder his file is in, whatever that is:
 * his setting, his folder.
 * Return: 1 when inside.
 */
static int startplan_inside(const WpeStartPlan *p, const WpeStartPath *s)
{
 const char *root = startplan_root_of(p, s);

 if (!root)
  return 0;
 if (s->from == WPE_FROM_FOLDER && startplan_is_home(root))
  return startplan_flat_in_home(s, root);
 if (s->from == WPE_FROM_FOLDER && !wpe_startplan_root_usable(root))
  return 0;
 return startplan_under(s->resolved, root);
}

/**
 * plan_option_origin - Rule 2: a folder value is never an option.
 * @p: the plan.
 *
 * Folder text a tool reads as options (CompilerOptions, CMPFLAGS) is a
 * WPE_WORD_TEXT and is asked about; a site that marks such a value an
 * option is a mistake this rule turns into a refusal.
 * Return: 0, or -1 with the plan refused.
 */
static int plan_option_origin(WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->nword; i++)
 {
  if (p->word[i].from != WPE_FROM_FOLDER)
   continue;
  if (p->word[i].role == WPE_WORD_OPTION)
   p->refused = WPE_STARTPLAN_REFUSE_OPTION;
  else if (p->word[i].role == WPE_WORD_CARRIER)
   p->refused = WPE_STARTPLAN_REFUSE_CARRIER;
  else
   continue;
  p->verdict = WPE_PLAN_REFUSED;
  return -1;
 }
 return 0;
}

/**
 * wpe_startplan_line_ok - May this value go into a command the editor
 * writes to a tool's input?
 * @value: a value (a program's arguments, a file name, a watch expression).
 *
 * A debugger reads its input a line at a time, so a value holding a line
 * break (or any other control character) would end the editor's command
 * and start one of the value's own: a watch "x" followed by "shell rm ..."
 * on the next line.  Such a value is never sent.
 * Return: 1 when it holds no control character.
 */
int wpe_startplan_line_ok(const char *value)
{
 const unsigned char *s = (const unsigned char *)value;

 if (!s)
  return 1;
 for (; *s; s++)
  if (*s < ' ' || *s == 0x7f)
   return 0;
 return 1;
}

static int plan_debugger_apart(WpeStartPlan *p);

/**
 * plan_input_lines - Rule 2b: no value the editor writes to the tool's
 * input after the start may hold a line break.
 * @p: the plan.
 * Return: 0, or -1 with the plan refused.
 */
static int plan_input_lines(WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->ninput; i++)
  if (!wpe_startplan_line_ok(p->input[i].text))
  {
   p->verdict = WPE_PLAN_REFUSED;
   p->refused = WPE_STARTPLAN_REFUSE_INPUT;
   return -1;
  }
 return 0;
}

/**
 * plan_resolve_paths - Rule 3: every path resolved, and judged inside or not.
 * @p: the plan.
 *
 * A path that cannot be resolved is taken as outside.
 */
static void plan_resolve_paths(WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->npath; i++)
 {
  WpeStartPath *s = &p->path[i];
  if (wpe_startplan_resolve(s->path, startplan_base(p), s->resolved, sizeof s->resolved) < 0)
  {
   snprintf(s->resolved, sizeof s->resolved, "%s", s->path);
   s->inside = 0;
   continue;
  }
  s->inside = startplan_inside(p, s);
 }
}

/**
 * plan_remove_inside_only - Rule 4: a removal outside the folder is dropped.
 * @p: the plan.
 *
 * The editor removes an object only to force its rebuild, and the
 * compiler's "-o" writes it anyway; there is no reason for the editor to
 * delete a file a folder's value put outside that folder.  The drop is
 * traced and said on the status row when the build reaches it.  A removal
 * the user's own values alone decide (his own Exedir) is his, and is done
 * as it always was.
 */
static void plan_remove_inside_only(WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->npath; i++)
  if (p->path[i].role == WPE_PATH_REMOVE && p->path[i].from == WPE_FROM_FOLDER &&
      !p->path[i].inside)
   p->path[i].dropped = 1;
}

/** plan_trace_dropped - Trace each removal the judge dropped. */
static void plan_trace_dropped(const WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->npath; i++)
  if (p->path[i].dropped)
   startplan_trace("startplan dropped-remove %s", p->path[i].resolved);
}

/**
 * plan_path_asks - Rule 5: does this path make the plan ask?
 * Return: 1 for a folder value the tool writes or is handed outside the
 * folder of the file that supplied it.
 */
static int plan_path_asks(const WpeStartPath *s)
{
 if (s->from != WPE_FROM_FOLDER || s->inside)
  return 0;
 return s->role == WPE_PATH_WRITE || s->role == WPE_PATH_INPUT;
}

/**
 * plan_path_runs_at_start - Rule 7: is this a file the tool runs from its
 * folder on its own?
 * Return: 1 for a start-up file the folder holds (wpe_startplan_tool_reads).
 */
static int plan_path_runs_at_start(const WpeStartPath *s)
{
 return s->role == WPE_PATH_READS && s->from == WPE_FROM_FOLDER;
}

/**
 * plan_from_folder - Rule 8: did a folder choose anything the user must see?
 * @p: the plan.
 *
 * A folder's program, option text or a path it puts outside counts; a path
 * a folder puts inside its own folder does not (a project names its own
 * files and its program inside it), nor does a value equal to the user's
 * own or empty, which the sites mark as his.  A start-up file the tool will
 * run from the folder counts, and so does a folder's value the editor will
 * write to the tool's input (a folder's Arguments in the debugger's run).
 * A program that runs the folder's own code as it starts (a language server
 * that runs build scripts) counts too: the box is its only notice.
 * Return: 1 when the plan must be compared with the store.
 */
static int plan_from_folder(const WpeStartPlan *p)
{
 int i;

 if (p->runs_code || p->chose)
  return 1;
 for (i = 0; i < p->nword; i++)
  if (p->word[i].from == WPE_FROM_FOLDER && p->word[i].role != WPE_WORD_OPERAND)
   return 1;
 for (i = 0; i < p->npath; i++)
  if (plan_path_asks(&p->path[i]) || plan_path_runs_at_start(&p->path[i]))
   return 1;
 for (i = 0; i < p->ninput; i++)
  if (p->input[i].from == WPE_FROM_FOLDER)
   return 1;
 return 0;
}

/* A growing text, for the canonical form. */
typedef struct {
 WpeFmtText text;
 int bad;
} startplan_buf;

/**
 * startplan_put - Append a line part to the canonical text.
 *
 * A plan whose text would pass WPE_STARTPLAN_TEXT_MAX is refused before the
 * part is added, so the store never holds a text of no bound.
 */
static void startplan_put(startplan_buf *b, const char *a, const char *c)
{
 size_t need = strlen(a) + (c ? strlen(c) : 0) + 2;

 if (b->bad)
  return;
 if (wpe_fmt_len(&b->text) + need > WPE_STARTPLAN_TEXT_MAX)
 {
  b->bad = 1;
  return;
 }
 wpe_fmt_add(&b->text, "%s%s\n", a, startplan_or_empty(c));
 if (wpe_fmt_failed(&b->text))
  b->bad = 1;
}

/** startplan_cmp_str - qsort's comparison of two texts. */
static int startplan_cmp_str(const void *a, const void *b)
{
 return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/**
 * startplan_put_inside - The inside operands, sorted, for a project.
 * @p: the plan; @b: the text.
 */
static void startplan_put_inside(const WpeStartPlan *p, startplan_buf *b)
{
 const char **list;
 int i, n = 0;

 if (!p->list_inside || p->npath == 0)
  return;
 if (!(list = malloc((size_t)p->npath * sizeof *list)))
 {
  b->bad = 1;
  return;
 }
 for (i = 0; i < p->npath; i++)
  if (p->path[i].inside && p->path[i].from == WPE_FROM_FOLDER &&
      p->path[i].role != WPE_PATH_REMOVE)
   list[n++] = p->path[i].path;
 qsort(list, (size_t)n, sizeof *list, startplan_cmp_str);
 for (i = 0; i < n; i++)
  startplan_put(b, "inside ", list[i]);
 free(list);
}

/**
 * startplan_put_reads - Each start-up file the tool runs, with its text.
 * @p: the plan; @b: the text.
 *
 * The file's size and its text are part of the plan's effect: a changed
 * .pdbrc is a changed plan, and asks again.
 */
static void startplan_put_reads(const WpeStartPlan *p, startplan_buf *b)
{
 char head[WPE_STARTPLAN_PATH_MAX + 32];
 int i;

 for (i = 0; i < p->npath; i++)
 {
  const WpeStartPath *s = &p->path[i];
  if (s->role != WPE_PATH_READS)
   continue;
  snprintf(head, sizeof head, "%s %ld", s->resolved, s->length);
  startplan_put(b, "reads ", head);
  startplan_put(b, startplan_or_empty(s->content), NULL);
 }
}

/** startplan_path_word - The canonical text's word for an outside path. */
static const char *startplan_path_word(int role)
{
 if (role == WPE_PATH_WRITE)
  return "write ";
 if (role == WPE_PATH_READS)
  return "reads ";
 return "input ";
}

/**
 * startplan_build_text - The plan's effect as one text.
 * @p: the plan, its paths resolved.
 *
 * The working folder, the words a folder or the user chose (programs,
 * options, text), and every path that lies outside; never where a value
 * came from, so a folder's plan equal in effect to the user's own compares
 * equal to it.  The file the user pressed the key in is not part of it:
 * one answer covers every file of the folder built the same way.
 * Return: the malloc'd text, or NULL when it is too large or out of memory.
 */
static char *startplan_build_text(const WpeStartPlan *p)
{
 startplan_buf b;
 char *text;
 size_t len;
 int i;

 wpe_fmt_begin_heap(&b.text);
 b.bad = 0;
 startplan_put(&b, WPE_STARTPLAN_TEXT_MAGIC, NULL);
 startplan_put(&b, "kind ", wpe_startplan_kind_name(p->kind));
 startplan_put(&b, "cwd ", startplan_or_empty(startplan_base(p)));
 for (i = 0; i < p->nword; i++)
  if (p->word[i].role != WPE_WORD_OPERAND && p->word[i].role != WPE_WORD_CARRIER && !p->word[i].once)
   startplan_put(&b, "argv ", p->word[i].text);
 for (i = 0; i < p->npath; i++)
  if (!p->path[i].inside && p->path[i].role != WPE_PATH_REMOVE &&
      p->path[i].role != WPE_PATH_READS)
   startplan_put(&b, startplan_path_word(p->path[i].role), p->path[i].resolved);
 startplan_put_inside(p, &b);
 startplan_put_reads(p, &b);
 for (i = 0; i < p->ninput; i++)
  startplan_put(&b, "then ", p->input[i].text);
 for (i = 0; i < p->nenv; i++)
  startplan_put(&b, "env ", p->env[i]);
 for (i = 0; i < p->ninit; i++)
  startplan_put(&b, "init ", p->init[i].text);
 if (p->runs_code)
  startplan_put(&b, "runs ", p->runs_code);
 if (p->chose)
  startplan_put(&b, "chose ", p->chose);
 text = wpe_fmt_end_heap(&b.text, &len);
 if (b.bad)
 {
  free(text);
  return NULL;
 }
 if (text && len > 0)
  text[len - 1] = '\0';                /* no newline after the last line */
 return text;
}

/**
 * wpe_startplan_text - The canonical text: shown, compared, remembered.
 * @p: the plan, judged.
 * Return: the text, or NULL when it could not be made.
 */
const char *wpe_startplan_text(WpeStartPlan *p)
{
 if (!p->text)
  p->text = startplan_build_text(p);
 return p->text;
}

/**
 * startplan_judge_paths - Rules 2 to 4 on one plan, without the store.
 * Return: 0, or -1 when the plan is refused.
 */
static int startplan_judge_paths(WpeStartPlan *p)
{
 if (plan_option_origin(p) < 0)
  return -1;
 if (plan_debugger_apart(p) < 0)
  return -1;
 if (plan_input_lines(p) < 0)
  return -1;
 plan_resolve_paths(p);
 plan_remove_inside_only(p);
 return 0;
}

/**
 * plan_note_own - The user's own plan's text counts as his for the key.
 * @p: the plan; @key: its key.
 *
 * So a folder's plan that does exactly what his own does runs without a
 * question, whichever file named it.
 */
static void plan_note_own(WpeStartPlan *p, const char *key)
{
 const char *own;

 if (!wpe_startplan_own_usable(p))
  return;                /* his plan still puts a folder's path outside: not his to run unasked */
 own = wpe_startplan_text(p->own);
 if (own)
  wpe_startcmd_note_own(key, own);
}

/**
 * plan_compare - Rule 9: the store's answer for this folder, key and plan.
 * @p: the plan; @key: its key.
 * Return: WPE_PLAN_RUN, WPE_PLAN_USE_OWN or WPE_PLAN_ASK.
 */
static int plan_compare(WpeStartPlan *p, const char *key)
{
 const char *text = wpe_startplan_text(p);
 int verdict;

 if (!text)
  return WPE_PLAN_ASK;
 plan_note_own(p, key);
 verdict = wpe_startcmd_check(p->folder, key, text);
 if (verdict == WPE_STARTCMD_RUN)
  return WPE_PLAN_RUN;
 if (verdict == WPE_STARTCMD_USE_OWN)
  return WPE_PLAN_USE_OWN;
 return WPE_PLAN_ASK;
}

/**
 * wpe_startplan_judge - Apply the rules, in order, and stop at a refusal.
 * @p: the plan, whole.
 *
 * A folder value made an option is refused; every path is resolved; a
 * removal outside is dropped; a plan in which no folder chose a program,
 * an option text or a path outside runs (CLEAN) without looking at the
 * store; any other runs when it is the user's own in effect or he said yes
 * to it in this folder, starts his own when he said "Use mine", and asks
 * otherwise.
 * Return: the verdict, WPE_PLAN_*.
 */
int wpe_startplan_judge(WpeStartPlan *p)
{
 char key[WPE_STARTPLAN_KEY_MAX];

 free(p->text);
 p->text = NULL;
 p->refused = NULL;
 if (startplan_judge_paths(p) < 0)
  return p->verdict;
 plan_trace_dropped(p);
 if (!plan_from_folder(p))
  p->verdict = WPE_PLAN_CLEAN;
 else if (wpe_startplan_key(p, key, sizeof key) < 0)
  p->verdict = WPE_PLAN_ASK;
 else
  p->verdict = plan_compare(p, key);
 startplan_trace("startplan judge %s/%s %d", wpe_startplan_kind_name(p->kind), p->name,
                 p->verdict);
 return p->verdict;
}

/**
 * wpe_startplan_own_usable - May "Use mine" be offered for this plan?
 * @p: the plan.
 *
 * Only when the user has his own plan for the action and it puts nothing a
 * folder chose outside: "Use mine" must start a plan he can run without
 * being asked about it, or the button would be a promise the editor cannot
 * keep.
 * Return: 1 when it may.
 */
int wpe_startplan_own_usable(WpeStartPlan *p)
{
 int i;

 if (!p->own || startplan_judge_paths(p->own) < 0)
  return 0;
 for (i = 0; i < p->own->npath; i++)
  if (plan_path_asks(&p->own->path[i]))
   return 0;
 return 1;
}

/**
 * wpe_startplan_counts - What the box summarises.
 * @p: the plan, judged; @outside: receives the paths that ask; @dropped:
 * the removals dropped; @inside: the folder's operands inside its folder.
 * Return: 0.
 */
int wpe_startplan_counts(const WpeStartPlan *p, int *outside, int *dropped, int *inside)
{
 int i;

 *outside = *dropped = *inside = 0;
 for (i = 0; i < p->npath; i++)
 {
  const WpeStartPath *s = &p->path[i];
  if (plan_path_asks(s))
   (*outside)++;
  if (s->dropped)
   (*dropped)++;
  if (s->inside && s->from == WPE_FROM_FOLDER && s->role == WPE_PATH_INPUT)
   (*inside)++;
 }
 return 0;
}

/**
 * wpe_startplan_remember - Keep the user's answer about this very plan.
 * @p: the plan, judged; @verdict: WPE_PLAN_RUN (Run it) or
 * WPE_PLAN_USE_OWN (Use mine).
 *
 * Kept for the plan's folder, its key and its text, beside every other
 * answer for that folder and key: a second program debugged, or a file in
 * a subfolder, adds its own answer and never pushes the first one out.
 * Return: 0, or -1 when it could not be kept.
 */
int wpe_startplan_remember(WpeStartPlan *p, int verdict)
{
 char key[WPE_STARTPLAN_KEY_MAX];
 const char *text = wpe_startplan_text(p);
 int answer = WPE_STARTCMD_NO;

 if (!text || !p->folder || wpe_startplan_key(p, key, sizeof key) < 0)
  return -1;
 if (verdict == WPE_PLAN_RUN)
  answer = WPE_STARTCMD_YES;
 return wpe_startcmd_remember(p->folder, key, text, answer);
}

/**
 * startplan_holds - Is this word one the plan holds?
 * @p: the plan; @word: a word of a child's command line.
 * Return: the plan's own copy of it, or NULL.
 */
static char *startplan_holds(const WpeStartPlan *p, const char *word)
{
 int i;

 for (i = 0; i < p->nword; i++)
  if (strcmp(p->word[i].text, word) == 0)
   return p->word[i].text;
 for (i = 0; i < p->npath; i++)
  if (p->path[i].role != WPE_PATH_REMOVE && strcmp(p->path[i].path, word) == 0)
   return p->path[i].path;
 return NULL;
}

/**
 * startplan_running - The plan whose words a child of this action takes.
 * @p: the plan, answered.
 * Return: the user's own after "Use mine", the plan after a yes or when it
 * is clean, NULL when nothing may run.
 */
static const WpeStartPlan *startplan_running(const WpeStartPlan *p)
{
 return wpe_startplan_running((WpeStartPlan *)p);
}

/**
 * wpe_startplan_running - The plan that runs for a judged and answered plan.
 * @p: the plan.
 *
 * A site whose child is carried by a program of the editor's own (the
 * graphical editors' debugger script) adds the carrier's words to this one.
 * Return: the user's own after "Use mine", @p after a yes or when clean,
 * NULL when nothing may run.
 */
WpeStartPlan *wpe_startplan_running(WpeStartPlan *p)
{
 if (!p)
  return NULL;
 if (p->verdict == WPE_PLAN_USE_OWN)
  return p->own;
 if (p->verdict == WPE_PLAN_RUN || p->verdict == WPE_PLAN_CLEAN)
  return p;
 return NULL;
}

/**
 * wpe_startplan_argv - The command line of a plan whose words are in order.
 * @p: the plan, answered.
 *
 * For the starts that build their plan word by word in the order the
 * program gets them (a debugger, an adapter, a build server): the words of
 * the plan that runs, its carriers left out.
 * Return: a malloc'd NULL-ended list of the plan's own words (free the list,
 * not the words), or NULL when nothing may run or out of memory.
 */
char **wpe_startplan_argv(WpeStartPlan *p)
{
 const WpeStartPlan *run = startplan_running(p);
 char **argv;
 int i, n = 0;

 if (!run || run->nword == 0)
  return NULL;
 if (!(argv = calloc((size_t)run->nword + 1, sizeof *argv)))
  return NULL;
 for (i = 0; i < run->nword; i++)
  if (run->word[i].role != WPE_WORD_CARRIER)
   argv[n++] = run->word[i].text;
 return argv;
}

/**
 * wpe_startplan_covers - Does the plan hold every word of a command line?
 * @p: the plan that runs; @argv: the command line, NULL-ended; @bad:
 * receives the first word it does not hold.
 * Return: 1 when it holds them all.
 */
int wpe_startplan_covers(const WpeStartPlan *p, char *const argv[], const char **bad)
{
 int i;

 *bad = NULL;
 if (!argv || !argv[0])
 {
  *bad = "";
  return 0;
 }
 for (i = 0; argv[i]; i++)
  if (!startplan_holds(p, argv[i]))
  {
   *bad = argv[i];
   return 0;
  }
 return 1;
}

/* What becomes of what a start leaves running, and how far an end of it
   goes, by the kind of start: who chose the program decides.  The user's own
   programs leave what they leave to the user; a helper the editor runs for
   its own use leaves nothing behind; the build server is shared with other
   editors and is never signalled.  A kind with no row here (0) says nothing,
   and the owner refuses its start. */
typedef struct {
 WpeChildRestPolicy rest;
 WpeChildReach reach;
} StartplanRest;

static const StartplanRest startplan_rest_of[] = {
 [WPE_START_BUILD]           = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_PROJECT]         = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_PRINT]           = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_MAN]             = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_UNPACK]          = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_PROBE]           = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_DEBUGGER]        = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_DEBUGGEE]        = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_DEBUG_COMPILE]   = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_SETUP_IDE]       = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_BUILD_SERVER]    = { WPE_CHILD_REST_SHARED,      WPE_CHILD_REACH_GROUP },
 [WPE_START_DEBUG_ADAPTER]   = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_RUN]             = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_SCRIPT]          = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_MAKE]            = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_SHELL]           = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_INSTALL]         = { WPE_CHILD_REST_USERS,       WPE_CHILD_REACH_GROUP },
 [WPE_START_LANGUAGE_SERVER] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
};

/**
 * startplan_rest_say - Name, in the spec, what becomes of what the plan's
 * start leaves running.
 * @spec: the child's spec; @kind: the plan's WPE_START_* kind.
 *
 * The only place a user's start gets its policy: a key that starts a
 * program never names one, so no call site can pick the wrong side.
 */
static void startplan_rest_say(WpeChildSpec *spec, int kind)
{
 if (kind <= 0 || kind >= (int)(sizeof startplan_rest_of / sizeof startplan_rest_of[0]))
  return;
 spec->rest = startplan_rest_of[kind].rest;
 spec->reach = startplan_rest_of[kind].reach;
}

/**
 * startplan_spec - The child's spec: the I/O shape, and what the plan decided.
 * @spec: filled in; @io: the shape; @argv: the plan's copies of the words;
 * @p: the plan.
 */
static void startplan_spec(WpeChildSpec *spec, const WpeStartIo *io, char *const *argv,
                           const WpeStartPlan *p)
{
 memset(spec, 0, sizeof *spec);
 spec->argv = argv;
 spec->cwd = p->cwd;
 spec->plan = p;
 spec->origin = p->origin;
 startplan_rest_say(spec, p->kind);
 spec->io = io->io;
 spec->group = io->group;
 spec->stdin_null = io->stdin_null;
 spec->stdout_to_null = io->stdout_to_null;
 spec->stdout_path = io->stdout_path;
 spec->stderr_to_null = io->stderr_to_null;
 spec->stderr_to_stdout = io->stderr_to_stdout;
 spec->stderr_inherit = io->stderr_inherit;
 spec->pty_raw = io->pty_raw;
 spec->die_with_editor = io->die_with_editor;
 spec->signal_leader_only = io->signal_leader_only;
 spec->stderr_nonblocking = io->stderr_nonblocking;
 spec->side_pty_slave = io->side_pty_slave;
 spec->tty_fd = io->tty_fd;
 spec->tty_or_without = io->tty_or_without;
 spec->terminal_outlives = io->terminal_outlives;
 spec->tty_path = io->tty_path;
 spec->say_failed = io->say_failed;
 spec->echo_argv = io->echo_argv;
 spec->exec_failed = io->exec_failed;
 spec->what = io->what;
 spec->said_cwd = io->said_cwd;
}

extern char **environ;

/* gdb's words are read by the editor in English (the end of the program, a signal, where a line
   starts): gdb answers in its messages' language, which the user's locale names.  Its own
   environment says C for its messages; his program, started by gdb, is given his own values
   back by the debugger's set-up (e_d_gu_env_*), so it keeps his language. */
#define STARTPLAN_LC_ALL        "LC_ALL"
#define STARTPLAN_LC_MESSAGES   "LC_MESSAGES"
#define STARTPLAN_LC_CTYPE      "LC_CTYPE"
#define STARTPLAN_GDB           "gdb"
#define STARTPLAN_MESSAGES_C    "LC_MESSAGES=C"
#define STARTPLAN_ENGLISH_VARS  2    /* LC_MESSAGES and LC_CTYPE */
#define STARTPLAN_LC_CTYPE_MAX  128

static char startplan_lc_ctype_entry[STARTPLAN_LC_CTYPE_MAX];

/**
 * startplan_reads_english - Does the editor read the words of this child?
 * @run: the plan.
 * Return: 1 for gdb, whose answers the editor tells by their English words.
 */
static int startplan_reads_english(const WpeStartPlan *run)
{
 return run->kind == WPE_START_DEBUGGER && run->name &&
        strcmp(run->name, STARTPLAN_GDB) == 0;
}

/**
 * startplan_env_is - Is this environment entry the variable @name?
 */
static int startplan_env_is(const char *entry, const char *name)
{
 size_t len = strlen(name);

 return strncmp(entry, name, len) == 0 && entry[len] == '=';
}

/**
 * startplan_env_drops_a_home - Is the child a debugger, and does the editor's
 * environment name a home that is no whole path?
 *
 * gdb would look for the user's init file in its working folder, so a file the
 * project ships there would run as if it were the user's, and nobody is asked.
 */
static int startplan_env_drops_a_home(const WpeStartPlan *run)
{
 int i;

 if (run->kind != WPE_START_DEBUGGER && run->kind != WPE_START_DEBUG_ADAPTER)
  return 0;
 for (i = 0; environ && environ[i]; i++)
  if (wpe_places_relative_home(environ[i]))
   return 1;
 return 0;
}

/**
 * startplan_env_differs - Is the environment of this plan's child another than the editor's?
 */
static int startplan_env_differs(const WpeStartPlan *run)
{
 return run->nenv > 0 || startplan_reads_english(run) || startplan_env_drops_a_home(run);
}

/**
 * startplan_env_dropped - Is this entry of the editor's environment left out
 * of the child's: one the plan sets, for a debugger a home that is no whole
 * path, and, for gdb, the three that decide the language of its messages
 * (LC_ALL wins over LC_MESSAGES, so it goes too and its value is kept for the
 * character set).
 */
static int startplan_env_dropped(const WpeStartPlan *run, const char *entry)
{
 size_t len;
 int k;

 if (wpe_places_relative_home(entry) && startplan_env_drops_a_home(run))
  return 1;
 for (k = 0; k < run->nenv; k++)
 {
  len = (size_t)(strchr(run->env[k], '=') - run->env[k]) + 1;
  if (strncmp(entry, run->env[k], len) == 0)
   return 1;
 }
 if (!startplan_reads_english(run))
  return 0;
 return startplan_env_is(entry, STARTPLAN_LC_ALL) ||
        startplan_env_is(entry, STARTPLAN_LC_MESSAGES) ||
        startplan_env_is(entry, STARTPLAN_LC_CTYPE);
}

/**
 * startplan_gdb_ctype - The character set gdb is given: the editor's LC_ALL,
 * which decided it, else its LC_CTYPE.
 * Return: the value, or NULL when the editor's locale names none.
 */
static const char *startplan_gdb_ctype(void)
{
 const char *ctype = getenv(STARTPLAN_LC_ALL);

 if (!ctype || !*ctype)
  ctype = getenv(STARTPLAN_LC_CTYPE);
 if (!ctype || !*ctype)
  return NULL;
 return ctype;
}

/**
 * wpe_startplan_gdb_locale_given - What gdb's own environment holds of a locale
 * variable at its start, as the plan gave it.
 * @name: LC_ALL, LC_MESSAGES or LC_CTYPE.
 * Return: the value, or NULL when gdb is given none.
 *
 * The debugger's set-up gives his program his own values back, but only where
 * gdb still holds these: a value his ~/.gdbinit set since is his, and stays.
 */
const char *wpe_startplan_gdb_locale_given(const char *name)
{
 if (!strcmp(name, STARTPLAN_LC_MESSAGES))
  return "C";
 if (!strcmp(name, STARTPLAN_LC_CTYPE))
  return startplan_gdb_ctype();
 return NULL;
}

/**
 * startplan_env_english - Put gdb's messages in C and keep its character set.
 * @out: the child's vector; @n: its length so far.
 * Return: the new length.
 *
 * The character set is the one the editor's locale has (LC_ALL, which decided
 * it, else LC_CTYPE), so what gdb prints of his program's text is written as before.
 */
static size_t startplan_env_english(char **out, size_t n)
{
 const char *ctype = startplan_gdb_ctype();

 out[n++] = (char *)STARTPLAN_MESSAGES_C;
 if (!ctype)
  return n;
 if (WPE_FMT_WHOLE(startplan_lc_ctype_entry, "%s=%s", STARTPLAN_LC_CTYPE, ctype) != WPE_FMT_OK)
  return n;
 out[n++] = startplan_lc_ctype_entry;
 return n;
}

/**
 * startplan_env_make - The environment a plan's child gets: the editor's own
 * with the plan's list put in, a name the plan sets replacing the editor's.
 * @run: the plan that runs.
 * Return: the vector (the caller frees the vector, not its strings), or NULL
 * when it is the editor's own (startplan_env_differs says so), or out of memory.
 */
static char **startplan_env_make(const WpeStartPlan *run)
{
 char **out;
 size_t have = 0, n = 0;
 int i, k;

 if (!startplan_env_differs(run))
  return NULL;
 while (environ && environ[have])
  have++;
 if (!(out = calloc(have + (size_t)run->nenv + STARTPLAN_ENGLISH_VARS + 1, sizeof *out)))
  return NULL;
 for (i = 0; (size_t)i < have; i++)
  if (!startplan_env_dropped(run, environ[i]))
   out[n++] = environ[i];
 for (k = 0; k < run->nenv; k++)
  out[n++] = run->env[k];
 if (startplan_reads_english(run))
  n = startplan_env_english(out, n);
 return out;
}

/**
 * wpe_startplan_env_count - How many variables the plan adds to its child's
 * environment.
 */
int wpe_startplan_env_count(const WpeStartPlan *p)
{
 return p ? p->nenv : 0;
}

/**
 * wpe_startplan_env_at - One variable the plan adds, as "NAME=value".
 * Return: the text, or NULL past the last.
 */
const char *wpe_startplan_env_at(const WpeStartPlan *p, int index)
{
 if (!p || index < 0 || index >= p->nenv)
  return NULL;
 return p->env[index];
}

static const char *startplan_apart_breach(const WpeStartPlan *p);
static const char *startplan_reads_changed(const WpeStartPlan *run);
static char *startplan_stamp(const char *path);
static int startplan_read_whole(const char *content, ssize_t got, off_t size);

#define STARTPLAN_REFUSAL_MAX 1100
#define STARTPLAN_CHANGED_WORDS "changed while the question was open, so the start was not made."
#define STARTPLAN_CHANGED_FMT "%s " STARTPLAN_CHANGED_WORDS
/* What the last refused start said, for the box the site shows. */
static char startplan_last_refusal[STARTPLAN_REFUSAL_MAX];

/**
 * wpe_startplan_last_refusal - The sentence that says why the last start the
 * plan refused did not start, with the file's name.
 * Return: the sentence, or "" when the last start was not refused for a
 * reason the user can act on.
 */
const char *wpe_startplan_last_refusal(void)
{
 return startplan_last_refusal;
}

/* The file the last refusal names, so a site fits it into its box. */
static char startplan_last_refusal_path[WPE_STARTPLAN_PATH_MAX];

/**
 * wpe_startplan_last_refusal_words - What the last refusal says of its file,
 * without the file's name, or "": a site puts the name on a row of its own,
 * fitted to its box, and these words under it.
 */
const char *wpe_startplan_last_refusal_words(void)
{
 return startplan_last_refusal_path[0] ? STARTPLAN_CHANGED_WORDS : "";
}

/** wpe_startplan_last_refusal_file - The file the last refusal names, or "". */
const char *wpe_startplan_last_refusal_file(void)
{
 return startplan_last_refusal_path;
}

/**
 * wpe_startplan_last_refusal_clear - Forget the last refusal: a site calls it
 * where a start begins, so a later failure never shows an old sentence.
 */
void wpe_startplan_last_refusal_clear(void)
{
 startplan_last_refusal[0] = '\0';
 startplan_last_refusal_path[0] = '\0';
}

/**
 * startplan_refuse - Say why a step of a planned action did not start.
 * @p: the plan; @why: the reason; @word: the word, or NULL.
 * Return: -1.
 */
static int startplan_refuse(const WpeStartPlan *p, const char *why, const char *word)
{
 if (word)
  startplan_trace("startplan refused %s/%s: %s: %s", wpe_startplan_kind_name(p->kind),
                  p->name, why, word);
 else
  startplan_trace("startplan refused %s/%s: %s", wpe_startplan_kind_name(p->kind),
                  p->name, why);
 return -1;
}

/**
 * startplan_refuse_capture - A short command whose plan may not run.
 * @p: the plan, or NULL out of memory.
 * Return: WPE_CAPTURE_NOT_STARTED.
 */
static int startplan_refuse_capture(const WpeStartPlan *p)
{
 if (p)
  startplan_refuse(p, WPE_STARTPLAN_REFUSE_JUDGE, NULL);
 return WPE_CAPTURE_NOT_STARTED;
}

/**
 * wpe_startplan_start - Start one child of a planned action.
 * @p: the plan the user's action was judged by; @argv: the step's command
 * line, NULL-ended; @io: its I/O shape; @c/@ended/@data: as wpe_child_start.
 *
 * The only way a child of a planned action starts.  It runs only when the
 * plan was clean or answered for, in the plan's working folder, and only
 * when every word of its command line is one the judged plan holds (the
 * user's own after "Use mine"): a word the box did not show never reaches
 * the program.  The child gets the plan's own copies of the words.
 * Return: 0, or -1 with nothing started.
 */
int wpe_startplan_start(WpeStartPlan *p, char *const argv[], const WpeStartIo *io,
                        WpeChild *c, WpeChildEndedFn ended, void *data)
{
 const WpeStartPlan *run;
 const char *bad;
 WpeChildSpec spec;
 char **words, **env;
 int i, n, rc;

 if (!p || !io)
  return -1;
 if (!(run = startplan_running(p)))
  return startplan_refuse(p, WPE_STARTPLAN_REFUSE_JUDGE, NULL);
 wpe_startplan_last_refusal_clear();
 if (startplan_apart_breach(run))
  return startplan_refuse(p, startplan_apart_breach(run), NULL);
 if (!wpe_startplan_covers(run, argv, &bad))
  return startplan_refuse(p, WPE_STARTPLAN_REFUSE_WORD, bad);
 if ((bad = startplan_reads_changed(run)) != NULL)
 {
  WPE_FMT_SHOWN(startplan_last_refusal, STARTPLAN_CHANGED_FMT, bad);
  WPE_FMT_SHOWN(startplan_last_refusal_path, "%s", bad);
  return startplan_refuse(p, WPE_STARTPLAN_REFUSE_CHANGED, bad);
 }
 for (n = 0; argv[n]; n++)
  ;
 if (!(words = calloc((size_t)n + 1, sizeof *words)))
  return -1;
 env = startplan_env_make(run);
 if (startplan_env_differs(run) && !env)
 {
  free(words);
  return -1;
 }
 for (i = 0; i < n; i++)
  words[i] = startplan_holds(run, argv[i]);
 startplan_spec(&spec, io, words, run);
 spec.cwd = run->cwd ? run->cwd : p->cwd;
 spec.env = env;
 rc = wpe_child_start(&spec, c, ended, data);
 free(env);
 free(words);
 return rc;
}

/**
 * wpe_startplan_start_words - Start the child of a plan whose words are
 * its command line, in order.
 * @p: the plan, judged and answered; @io/@c/@ended/@data: as
 * wpe_startplan_start.
 *
 * A debugger, its program, an adapter, a build server: the child gets
 * exactly the words the user was shown (his own after "Use mine").  When
 * the site added carrier words (the graphical editors' helper script, which
 * holds those very words), the child is the carrier.
 * Return: 0, or -1 with nothing started.
 */
int wpe_startplan_start_words(WpeStartPlan *p, const WpeStartIo *io, WpeChild *c,
                              WpeChildEndedFn ended, void *data)
{
 const WpeStartPlan *run;
 char **argv;
 int i, n = 0, rc;

 if (!p || !io)
  return -1;
 if (!(run = startplan_running(p)))
  return startplan_refuse(p, WPE_STARTPLAN_REFUSE_JUDGE, NULL);
 if (!(argv = calloc((size_t)run->nword + 1, sizeof *argv)))
  return -1;
 for (i = 0; i < run->nword; i++)
  if (run->word[i].role == WPE_WORD_CARRIER)
   argv[n++] = run->word[i].text;
 if (n == 0)
  for (i = 0; i < run->nword; i++)
   argv[n++] = run->word[i].text;
 rc = wpe_startplan_start(p, argv, io, c, ended, data);
 free(argv);
 return rc;
}

/**
 * wpe_startplan_shell - Begin a plan's command line as a shell line.
 * @p: the plan; @script: the line the shell runs; @from: whose it is
 * (WPE_FROM_USER for the user's own text or one the editor wrote,
 * WPE_FROM_FOLDER for a project's install line); @source: for the box.
 *
 * The plan's words become "/bin/sh -c <script> sh", and every file name or
 * folder value the line works on is added after them with
 * wpe_startplan_word: the shell hands them to the line as "$1", "$2" ...,
 * so a file named "a;touch x.c" is only ever that file's name, never shell
 * text.  The script itself holds only the editor's own words and the
 * user's own text, or is the folder's whole line, which the box shows.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_shell(WpeStartPlan *p, const char *script, int from, const char *source)
{
 if (!p || !script)
  return -1;
 if (wpe_startplan_word(p, WPE_STARTPLAN_SHELL, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL) < 0 ||
     wpe_startplan_word(p, WPE_STARTPLAN_SHELL_OPT, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0 ||
     wpe_startplan_word(p, script, WPE_WORD_TEXT, from, source) < 0)
  return -1;
 return wpe_startplan_word(p, WPE_STARTPLAN_SHELL_NAME, WPE_WORD_TEXT, WPE_FROM_EDITOR, NULL);
}

/**
 * wpe_startplan_terminal_carrier - Name the editor's own programs that carry
 * the editor's own helper script in a terminal of its own.
 * @plan: the plan whose command runs in the terminal; @script: the
 * helper script's path; @title: the terminal's title, or NULL.
 *
 * A debugger or a program run in a terminal works whatever the login
 * shell is, and a script path is never parsed again: the interpreter is
 * the pinned /bin/sh, the script is a word of the carrier, and the
 * carrier is the editor's own (never a folder's), never shown and never
 * remembered.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_terminal_carrier(WpeStartPlan *plan, const char *script,
                                   const char *title)
{
 WpeStartPlan *run = wpe_startplan_running(plan);
 int rc = 0;

 if (!run || !script)
  return -1;
 rc |= wpe_startplan_word(run, XTERM_CMD, WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 rc |= wpe_startplan_word(run, "-geometry", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 rc |= wpe_startplan_word(run, "80x25-0-0", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 rc |= wpe_startplan_word(run, "+sb", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 if (title)
 {
  rc |= wpe_startplan_word(run, "-T", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
  rc |= wpe_startplan_word(run, title, WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 }
 rc |= wpe_startplan_word(run, "-e", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 rc |= wpe_startplan_word(run, WPE_STARTPLAN_SHELL, WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 rc |= wpe_startplan_word(run, script, WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);
 return rc;
}

/**
 * wpe_startplan_carry - Name the editor's own program that carries the
 * plan's command to where the user watches it.
 * @p: the plan, answered; @carrier: the carrier's command line, NULL-ended
 * (the terminal the graphical editors open, and the helper script that
 * waits for Return in it); @from: WPE_FROM_EDITOR or WPE_FROM_USER (the
 * user's own shell).
 *
 * The carrier's words go to the plan that runs, in front of its command
 * when wpe_startplan_start_carried starts it; they are neither shown nor
 * remembered, and a folder's value may never be one.
 * Return: 0, or -1 when nothing may run or out of memory.
 */
int wpe_startplan_carry(WpeStartPlan *p, char *const carrier[], int from)
{
 WpeStartPlan *run = wpe_startplan_running(p);
 int i;

 if (!run || !carrier || from == WPE_FROM_FOLDER)
  return -1;
 for (i = 0; carrier[i]; i++)
  if (wpe_startplan_word(run, carrier[i], WPE_WORD_CARRIER, from, NULL) < 0)
   return -1;
 return 0;
}

/**
 * wpe_startplan_start_carried - Start a plan's command inside its carrier.
 * @p: the plan, judged, answered and carried; @io/@c/@ended/@data: as
 * wpe_startplan_start.
 *
 * The child is the carrier's command line followed by the plan's own
 * words, in the order they were added: on the graphical editors a File >
 * Shell command or an executed file runs in a terminal of its own that
 * waits for Return when it ends.
 * Return: 0, or -1 with nothing started.
 */
int wpe_startplan_start_carried(WpeStartPlan *p, const WpeStartIo *io, WpeChild *c,
                                WpeChildEndedFn ended, void *data)
{
 const WpeStartPlan *run;
 char **argv;
 int i, n = 0, rc;

 if (!p || !io)
  return -1;
 if (!(run = startplan_running(p)))
  return startplan_refuse(p, WPE_STARTPLAN_REFUSE_JUDGE, NULL);
 if (!(argv = calloc((size_t)run->nword + 1, sizeof *argv)))
  return -1;
 for (i = 0; i < run->nword; i++)
  if (run->word[i].role == WPE_WORD_CARRIER)
   argv[n++] = run->word[i].text;
 for (i = 0; i < run->nword; i++)
  if (run->word[i].role != WPE_WORD_CARRIER)
   argv[n++] = run->word[i].text;
 rc = wpe_startplan_start(p, argv, io, c, ended, data);
 free(argv);
 return rc;
}

/**
 * wpe_startplan_runs_code - Say what of the folder's own code the program
 * runs on its own as it starts.
 * @p: the plan; @what: the sentence the box shows ("rust-analyzer runs this
 * folder's build scripts and proc macros"), a constant.
 *
 * Opening a file in a cloned folder would otherwise run that folder's build
 * code with no notice at all: the plan now asks once per folder, and the
 * answer is kept.
 */
void wpe_startplan_runs_code(WpeStartPlan *p, const char *what)
{
 if (p)
  p->runs_code = what;
}

/** The text between two keys a folder chose. */
#define WPE_STARTPLAN_CHOSE_JOIN ", "

/**
 * wpe_startplan_folder_chose - Say that a value of a folder's file chose
 * the program the plan starts.
 * @p: the plan; @what: the key and its value ("CompilerSwitch = 1"), copied.
 *
 * The program is then a file the folder may ship: a plan that starts a
 * program inside its own folder is clean, but not when the folder's
 * CompilerSwitch, Run or Executable decided which file that is, since the
 * editor never wrote it.  The plan asks, the box names each key and the
 * answer is kept with the plan's text.  Each call adds a key.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_folder_chose(WpeStartPlan *p, const char *what)
{
 size_t had = p && p->chose ? strlen(p->chose) + strlen(WPE_STARTPLAN_CHOSE_JOIN) : 0;
 char *grown;

 if (!p || !what)
  return -1;
 grown = realloc(p->chose, had + strlen(what) + 1);
 if (!grown)
  return -1;
 if (!p->chose)
  grown[0] = '\0';
 else
  strcat(grown, WPE_STARTPLAN_CHOSE_JOIN);
 strcat(grown, what);
 p->chose = grown;
 return 0;
}

/**
 * wpe_startplan_remove - Remove a build output, as the plan allows.
 * @p: the plan; @path: the output, as the site names it.
 *
 * The only way a planned action removes a file.  A removal outside the
 * folder was dropped by the judge and is never done; a path the plan does
 * not list as a removal is not removed either.
 * Return: WPE_STARTPLAN_REMOVED, _NOT_REMOVED (dropped: the caller says
 * so on the status row) or _NOT_PLANNED.
 */
int wpe_startplan_remove(WpeStartPlan *p, const char *path)
{
 int i;

 if (!p || !path)
  return WPE_STARTPLAN_NOT_PLANNED;
 for (i = 0; i < p->npath; i++)
 {
  WpeStartPath *s = &p->path[i];
  if (s->role != WPE_PATH_REMOVE || strcmp(s->path, path) != 0)
   continue;
  if (s->dropped)
  {
   startplan_trace("startplan not-removed %s", s->resolved);
   return WPE_STARTPLAN_NOT_REMOVED;
  }
  if (remove(path) != 0 && errno != ENOENT)
   startplan_trace("startplan remove-failed %s", s->resolved);
  return WPE_STARTPLAN_REMOVED;
 }
 return WPE_STARTPLAN_NOT_PLANNED;
}

/**
 * startplan_kind_needs_origins - Whether a kind of start builds, runs or
 * debugs a program.
 * @kind: WPE_START_*.
 *
 * Such a start carries words and paths a folder chose, so it is planned
 * word by word and never as a fixed command.
 * Return: 1 for a kind that may not be a fixed plan.
 */
static int startplan_kind_needs_origins(int kind)
{
 switch (kind)
 {
 case WPE_START_BUILD:
 case WPE_START_PROJECT:
 case WPE_START_DEBUGGER:
 case WPE_START_DEBUGGEE:
 case WPE_START_DEBUG_COMPILE:
 case WPE_START_RUN:
 case WPE_START_SCRIPT:
 case WPE_START_MAKE:
 case WPE_START_SHELL:
 case WPE_START_INSTALL:
  return 1;
 default:
  return 0;
 }
}

/**
 * wpe_startplan_fixed - The plan of a short command whose words the editor
 * chose.
 * @kind: WPE_START_*; @name: the key's second part; @argv: the command
 * line, NULL-ended, in the order it runs.
 *
 * gunzip on a help file, man for Help, the version of a Java, the desktop's
 * font, the print command once its question was answered: no word comes
 * from a folder file here, so the plan is clean and runs without a
 * question, and the child still carries a plan like every other start.
 * A start that builds, runs or debugs a program is never a fixed plan: its
 * words come from a folder, so its plan is built word by word with the
 * origin of each.  Those kinds are refused here.
 * Return: the judged plan (the caller frees it), or NULL out of memory or
 * for a kind that builds, runs or debugs a program.
 */
WpeStartPlan *wpe_startplan_fixed(int kind, const char *name, char *const argv[])
{
 WpeStartPlan *p;
 int i, role = WPE_WORD_PROGRAM;

 if (startplan_kind_needs_origins(kind))
  return NULL;
 p = wpe_startplan_new(kind, name);
 if (!p || !argv || !argv[0])
 {
  wpe_startplan_free(p);
  return NULL;
 }
 for (i = 0; argv[i]; i++)
 {
  if (wpe_startplan_word(p, argv[i], role, WPE_FROM_EDITOR, NULL) < 0)
  {
   wpe_startplan_free(p);
   return NULL;
  }
  role = WPE_WORD_TEXT;
 }
 wpe_startplan_judge(p);
 return p;
}

/**
 * wpe_startplan_last_words_lost - Does this system throw away what a program
 * wrote last on its terminal, when it ends before that was read?
 *
 * The system is asked once, by a small program of the editor's on a terminal
 * of its own, and again the next time when it gave no answer.
 * Return: 1 when the text is lost, 0 when it is kept or could not be asked.
 */
int wpe_startplan_last_words_lost(void)
{
 static int kept = -1;
 WpeStartPlan *plan;

 if (kept >= 0)
  return kept == 0;
 plan = wpe_startplan_fixed(WPE_START_PROBE, "last words", wpe_child_last_words_argv);
 if (plan)
  kept = wpe_child_last_words_kept(plan);
 wpe_startplan_free(plan);
 return kept == 0;
}

/**
 * wpe_startplan_terminal_outlives - Is the terminal of a program under Run or
 * jdb to be led by a process of the editor's, which outlives the program?
 *
 * Only where the user would lose the program's last text otherwise; a test
 * asks for it with XWPE_TEST_FAULT=terminal-outlives:1.
 */
int wpe_startplan_terminal_outlives(void)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_TERMINAL_OUTLIVES) != 0)
  return 1;
 return wpe_startplan_last_words_lost();
}

/**
 * startplan_argv - The command line a short command's plan runs.
 * @p: the plan, answered.
 * Return: a malloc'd NULL-ended list of the plan's own words, in order, or
 * NULL when the plan may not run or out of memory.
 */
static char **startplan_argv(const WpeStartPlan *p)
{
 const WpeStartPlan *run;
 char **argv;
 int i;

 if (!p || !(run = startplan_running(p)) || run->nword == 0)
  return NULL;
 if (!(argv = calloc((size_t)run->nword + 1, sizeof *argv)))
  return NULL;
 for (i = 0; i < run->nword; i++)
  argv[i] = run->word[i].text;
 return argv;
}

/**
 * wpe_startplan_capture - Run a short command's plan and read what it prints.
 * @p: the plan; the rest as wpe_child_capture.
 *
 * The only way the editor runs a short command for the user: the plan's
 * words, in order, and the plan in the child's spec.
 * Return: as wpe_child_capture; WPE_CAPTURE_NOT_STARTED when the plan may
 * not run.
 */
int wpe_startplan_capture(WpeStartPlan *p, char *out, size_t max, long deadline_ms,
                          int *status, const char *what)
{
 char **argv = startplan_argv(p);
 int rc;

 if (!argv)
  return startplan_refuse_capture(p);
 rc = wpe_child_capture_plan(p, argv, out, max, deadline_ms, status, what);
 free(argv);
 return rc;
}

/**
 * wpe_startplan_probe - Run a short command's plan without taking Esc.
 * @p: the plan; the rest as wpe_child_probe.
 * Return: as wpe_child_probe.
 */
int wpe_startplan_probe(WpeStartPlan *p, char *out, size_t max, long deadline_ms,
                        int *status, const char *what)
{
 char **argv = startplan_argv(p);
 int rc;

 if (!argv)
  return startplan_refuse_capture(p);
 rc = wpe_child_probe_plan(p, argv, out, max, deadline_ms, status, what);
 free(argv);
 return rc;
}

/* A question the editor asks the user's debugger or interpreter about their own
   set-up before it starts their program.  It is asked here, in a folder that holds
   nothing of a project: a tool that reads the folder it runs in (gdb a .gdbinit,
   python a sysconfig.py) would run a downloaded project's code to answer. */
#define STARTPLAN_QUESTION_FOLDER "/"

/**
 * wpe_startplan_question - Ask a tool about the user's own set-up and wait for the answer.
 * @name: what the status row calls it; @argv: fixed words of the editor's;
 * @limit_ms: the most the user waits for it; the rest as wpe_child_probe.
 * Return: as wpe_child_probe.
 */
int wpe_startplan_question(const char *name, char *const argv[], char *out, size_t max,
                           long limit_ms, int *status)
{
 WpeStartPlan *p = wpe_startplan_fixed(WPE_START_PROBE, name, argv);
 int rc;

 if (!p)
  return WPE_CAPTURE_NOT_STARTED;
 rc = wpe_child_probe_plan_in(p, STARTPLAN_QUESTION_FOLDER, argv, out, max, limit_ms, status, name);
 wpe_startplan_free(p);
 return rc;
}

/* A short fixed command nobody waits for: its plan is kept until its end. */
typedef struct {
 WpeStartPlan *plan;
 WpeChildAsyncFn done;
 void *data;
} StartplanAsync;

/** startplan_async_ended - The command ended: free its plan, then tell the caller. */
static void startplan_async_ended(void *data, int status, const char *out, size_t len)
{
 StartplanAsync *a = data;
 WpeChildAsyncFn done = a->done;
 void *done_data = a->data;

 wpe_startplan_free(a->plan);
 free(a);
 if (done)
  done(done_data, status, out, len);
}

/**
 * startplan_async_start - Start a fixed short command nobody waits for.
 * @cwd: its folder, or NULL for the editor's; @limit_ms: the most time it gets, or
 * WPE_CAPTURE_NO_LIMIT; the rest as wpe_startplan_capture_async.
 */
static int startplan_async_start(int kind, const char *name, const char *cwd, long limit_ms,
                                 char *const argv[], size_t max, WpeChildAsyncFn done, void *data)
{
 StartplanAsync *a = calloc(1, sizeof *a);

 if (!a)
  return -1;
 a->plan = wpe_startplan_fixed(kind, name, argv);
 a->done = done;
 a->data = data;
 if (!a->plan || wpe_child_capture_async(a->plan, cwd, limit_ms, argv, max, name,
                                         startplan_async_ended, a) != 0) {
  wpe_startplan_free(a->plan);
  free(a);
  return -1;
 }
 return 0;
}

/**
 * wpe_startplan_capture_async - Start a fixed short command of the editor's own and go on.
 * @kind: WPE_START_*; @name: its name; @argv: the command line; @max: the most of its output kept;
 * @done: called once from the loop, with its status and output, when it ended; @data: its argument.
 * Return: 0 started, -1 when nothing was started (nothing left running).
 *
 * The sandbox's probe: its plan is clean, as wpe_startplan_fixed says, and the command is
 * not waited for.  It bounds its own steps, so it gets no limit here.
 */
int wpe_startplan_capture_async(int kind, const char *name, char *const argv[], size_t max,
                                WpeChildAsyncFn done, void *data)
{
 return startplan_async_start(kind, name, NULL, WPE_CAPTURE_NO_LIMIT, argv, max, done, data);
}

/**
 * wpe_startplan_question_async - Ask a tool about the user's own set-up and go on.
 * @limit_ms: when it is ended if it has not answered; the rest as wpe_startplan_capture_async.
 *
 * As wpe_startplan_question, for an answer the user need not wait for.
 * Return: as wpe_startplan_capture_async.
 */
int wpe_startplan_question_async(const char *name, char *const argv[], size_t max, long limit_ms,
                                 WpeChildAsyncFn done, void *data)
{
 return startplan_async_start(WPE_START_PROBE, name, STARTPLAN_QUESTION_FOLDER, limit_ms, argv,
                              max, done, data);
}

/**
 * wpe_startplan_run_to_file - Run a short command's plan into a file.
 * @p: the plan; the rest as wpe_child_run_to_file.
 * Return: as wpe_child_run_to_file.
 */
int wpe_startplan_run_to_file(WpeStartPlan *p, const char *path, long deadline_ms,
                              int *status, const char *what)
{
 char **argv = startplan_argv(p);
 int rc;

 if (!argv)
  return startplan_refuse_capture(p);
 rc = wpe_child_run_to_file_plan(p, argv, path, deadline_ms, status, what);
 free(argv);
 return rc;
}

/**
 * startplan_ends_with - Does a name end with a suffix?
 */
static int startplan_ends_with(const char *name, const char *end)
{
 size_t n = strlen(name), e = strlen(end);

 return n >= e && strcmp(name + n - e, end) == 0;
}

/**
 * wpe_startplan_env_name_allowed - May a folder's value expand this name
 * from the editor's environment?
 * @name: the variable's name.
 *
 * A project file is the folder's; what it may take from the editor's
 * environment is where the user is (HOME, USER, LOGNAME, PWD, TMPDIR),
 * never a key or a token he holds, which would otherwise reach the
 * compiler's command line, the box and the object file.
 * Return: 1 when it may.
 */
int wpe_startplan_env_name_allowed(const char *name)
{
 int i;

 if (!name || !*name)
  return 0;
 for (i = 0; startplan_env_secret_end[i]; i++)
  if (startplan_ends_with(name, startplan_env_secret_end[i]))
   return 0;
 for (i = 0; startplan_env_allowed[i]; i++)
  if (strcmp(name, startplan_env_allowed[i]) == 0)
   return 1;
 return 0;
}

/**
 * wpe_startplan_input - Add a value the editor will write to the tool's
 * input once it runs.
 * @p: the plan; @text: the command as it will be written, without its line
 * end ("r --verbose"); @from: WPE_FROM_*; @source: where the value came
 * from, for the box.
 *
 * A debugger's run command carries the program's Arguments: a folder's
 * Arguments are shown ("Then runs: r ...") and asked about like a word of
 * the command line, and no such value may hold a line break (rule 2b).
 * Return: 0, or -1 out of memory or past the plan's size.
 */
int wpe_startplan_input(WpeStartPlan *p, const char *text, int from, const char *source)
{
 WpeStartWord *w;

 if (!p || !text || startplan_grow((void **)&p->input, p->ninput, sizeof *p->input) < 0)
  return -1;
 w = &p->input[p->ninput];
 memset(w, 0, sizeof *w);
 w->text = startplan_dup(text);
 w->source = startplan_dup(startplan_or_empty(source));
 w->role = WPE_WORD_TEXT;
 w->from = from;
 w->on_refusal = WPE_REFUSAL_STOPS;
 w->file = NULL;
 if (!w->text || !w->source)
 {
  free(w->text);
  free(w->source);
  return -1;
 }
 p->ninput++;
 return 0;
}

/**
 * wpe_startplan_reads_too_long - Does the plan run a start-up file the box
 * cannot show whole?
 * @p: the plan.
 * Return: 1 when one is too long (or not a plain file), or the system would
 * not let the editor read it: Run it is not offered, since a file nobody saw
 * is never run.
 */
int wpe_startplan_reads_too_long(const WpeStartPlan *p)
{
 int i;

 if (p && p->load_refused)
  return 1;
 for (i = 0; p && i < p->npath; i++)
  if (p->path[i].role == WPE_PATH_READS && (p->path[i].too_long || p->path[i].refused))
   return 1;
 return 0;
}

/* What a tool reads and runs from the folder it starts in, on its own,
   before the editor sends it anything.  One row per file; a measured
   correction is one row.
   - pdb: https://docs.python.org/3/library/pdb.html -- ".pdbrc" in the home
     folder and in the current folder, the home one first, each line run as
     if typed; there is no switch that turns it off (only Pdb(readrc=False)).
     Measured with Python 3.14: ./.pdbrc is read once, when the debugger is
     built, from the folder it starts in, and not again on restart.
   - jdb: OpenJDK test/jdk/com/sun/jdi/JdbReadTwiceTest.sh -- "jdb.ini",
     else ".jdbrc", in user.home and in the working folder, both read, the
     same file through a link once.  Measured with JDK 25: the working
     folder's jdb.ini is read ("Reading commands from ...").  Measured with
     JDK 26: its read command takes one word and an absolute path.
   - gdb: gdb manual, "Init File in the Current Directory" -- ./.gdbinit is
     read only when the auto-load safe-path admits the folder, and only from
     the folder gdb starts in (measured).
     gdb manual, "Auto-loading extensions" ("objfile-gdb.ext file") -- a
     script named after the program, <program>-gdb.gdb, -gdb.py or
     -gdb.scm, beside it (its real path first, then the name it was given)
     runs under the same safe-path rule.
     gdb manual, "The .debug_gdb_scripts section" -- scripts carried inside
     the program, under the same safe-path rule (measured on gdb 18.1: a
     file entry is looked up in gdb's working folder).
     The rows of gdb (console and MI), pdb and jdb start apart
     (startplan_debugger_rows), so for them these rows only say what the box
     shows and what Run it loads; the notes below stay for gdb as a Rust
     adapter, which still starts in the folder.
   - lldb: lldb(1) -- ./.lldbinit only with target.load-cwd-lldbinit true;
     lldb-dap reads init files the same way (to be measured on lldb-dap).
   - dbx: IBM AIX 7.2, "Customizing the dbx debugging environment" --
     .dbxinit in the home and the current folder.  To be measured on AIX.
   - xdb: .xdbrc in the current folder (HP-UX manual).  To be measured.
   - sdb, a68g --monitor, dlv: nothing known in the working folder.
   - perl -d: .perldb; no perl debugger is started by the editor, so the
     row is off until one is. */
typedef struct {
 const char *tool;           /* the tool, as the site names it                      */
 const char *file;           /* the file it reads in its working folder             */
 int alternative;            /* read only when the row before found no file          */
 int always;                 /* 1: runs it at every start; 0: only under a setting
                                of the user's the editor cannot see                 */
 int enabled;                /* 0: a tool the editor does not start                 */
 const char *note;           /* the box's sentence for a conditional file           */
 int of_program;             /* STARTPLAN_BESIDE: file is a suffix to the program's own
                                name, and the script lies beside the program;
                                STARTPLAN_INSIDE: file is a section of the program */
} startplan_startup_file;

/* Where a start-up file of the program lies (startplan_startup_file.of_program). */
#define STARTPLAN_IN_FOLDER 0   /* the working folder                                 */
#define STARTPLAN_BESIDE    1   /* beside the program, named after it                 */
#define STARTPLAN_INSIDE    2   /* inside the program, in a section of it             */

/* The box's sentences for the files gdb runs only under the user's settings. */
#define STARTPLAN_GDB_AUTOLOAD_NOTE \
 "gdb runs it only if your gdb settings allow auto-load from this folder"
#define STARTPLAN_GDB_GUILE_NOTE \
 "gdb runs it only if it has Guile and your gdb settings allow auto-load from this folder"

static const startplan_startup_file startplan_startup_files[] = {
 { "pdb",  ".pdbrc",    0, 1, 1, NULL, 0 },
 { "jdb",  "jdb.ini",   0, 1, 1, NULL, 0 },
 { "jdb",  ".jdbrc",    1, 1, 1, NULL, 0 },
 { "gdb",  ".gdbinit",  0, 0, 1, STARTPLAN_GDB_AUTOLOAD_NOTE, 0 },
 { "gdb",  "-gdb.gdb",  0, 0, 1, STARTPLAN_GDB_AUTOLOAD_NOTE, 1 },
 { "gdb",  "-gdb.py",   0, 0, 1, STARTPLAN_GDB_AUTOLOAD_NOTE, 1 },
 { "gdb",  "-gdb.scm",  0, 0, 1, STARTPLAN_GDB_GUILE_NOTE, 1 },
 { "gdb",  WPE_STARTPLAN_GDB_SECTION, 0, 0, 1, STARTPLAN_GDB_AUTOLOAD_NOTE, STARTPLAN_INSIDE },
 { "lldb", ".lldbinit", 0, 0, 1,
   "lldb runs it only if your ~/.lldbinit says load-cwd-lldbinit", 0 },
 { "dbx",  ".dbxinit",  0, 1, 1, NULL, 0 },
 { "xdb",  ".xdbrc",    0, 1, 1, NULL, 0 },
 { "perl", ".perldb",   0, 1, 0, NULL, 0 },
 { NULL,   NULL,        0, 0, 0, NULL, 0 }
};

/**
 * startplan_note_of - The sentence the box adds to a listed start-up file.
 * @p: the plan; @row: the file's row.
 *
 * A file the debugger would read only under the user's own settings carries
 * a condition.  When the debugger starts apart the condition no longer
 * exists: the file runs only when the user chose Run it.
 * Return: the sentence, or NULL.
 */
static const char *startplan_note_of(const WpeStartPlan *p, const startplan_startup_file *row)
{
 return wpe_startplan_is_apart(p) ? NULL : row->note;
}

/**
 * startplan_same_file_as_in - Is @st the file of that name in @dir?
 * @dir: a folder, or NULL; @name: the start-up file's name; @st: the file.
 * Return: 1 when @dir/@name is that very file (links followed).
 */
static int startplan_same_file_as_in(const char *dir, const char *name, const struct stat *st)
{
 char path[WPE_STARTPLAN_PATH_MAX];
 struct stat other;

 if (!dir || !*dir)
  return 0;
 if (WPE_FMT_WHOLE(path, "%s%c%s", dir, STARTPLAN_SEP, name) != WPE_FMT_OK)
  return 0;
 if (stat(path, &other) != 0)
  return 0;
 return other.st_dev == st->st_dev && other.st_ino == st->st_ino;
}

/**
 * startplan_is_users_startup - Is the folder's start-up file the user's own?
 * @name: the file's name; @st: the file in the working folder.
 *
 * Started in the home folder, ./.pdbrc is ~/.pdbrc: the user's own, which
 * the box does not list.  Java's home is the user database's, whatever
 * $HOME says, so both are compared.
 * Return: 1 when it is the user's.
 */
static int startplan_is_users_startup(const char *name, const struct stat *st)
{
 char home[WPE_PATH_SIZE];

 if (wpe_user_home(home, sizeof home) == 0 && startplan_same_file_as_in(home, name, st))
  return 1;
 return wpe_user_database_home(home, sizeof home) == 0 &&
        startplan_same_file_as_in(home, name, st);
}

/**
 * startplan_read_whole - Is the start-up file's text all the box can show?
 * @content: what was read; @got: its bytes, or -1; @size: the file's size.
 *
 * The box shows the text up to its first NUL; the tool reads past it.
 * Return: 1 when the whole file was read and holds no NUL byte.
 */
static int startplan_read_whole(const char *content, ssize_t got, off_t size)
{
 if (got < 0 || size > WPE_STARTPLAN_READS_MAX || (off_t)got != size)
  return 0;
 return memchr(content, '\0', (size_t)got) == NULL;
}

/**
 * startplan_startup_unread - Give a start-up file that was not read its marks.
 * @s: the path; @o: why the read owner refused it.
 *
 * The box shows an empty text.  A file the system will not let the editor
 * open keeps the system's reason (and Run it is still withheld); anything
 * else (a pipe, a terminal, a folder) is marked too long, as is a file the
 * editor had no memory for.
 */
static void startplan_startup_unread(WpeStartPath *s, const WpeReadOutcome *o)
{
 s->content = calloc(1, 1);
 if (s->content == NULL)
 {
  s->too_long = 1;
  return;
 }
 if (o->why == WPE_READ_REFUSED_BY_SYSTEM)
  s->refused = o->err;
 else
  s->too_long = 1;
}

/**
 * startplan_read_startup - Take a start-up file's text into its path.
 * @s: the path, its length set; @full: the file's path.
 *
 * At most WPE_STARTPLAN_READS_MAX bytes; a longer file, one that is not
 * a plain file (a pipe would hold the tool forever), or one with a NUL
 * byte in it is marked too long, so the box shows it in part and does not
 * offer to run it.  The box shows text up to its first NUL, while the tool
 * reads every line after it: a folder could hide its real commands behind
 * one harmless line.
 *
 * A file the system will not let the editor open (closed to reading) is not
 * "too long": its errno is kept in @s->refused, so the box says the system's
 * reason and Run it is still withheld.
 */
static void startplan_read_startup(WpeStartPath *s, const char *full)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(STARTPLAN_STARTUP_WHAT, (size_t)WPE_STARTPLAN_READS_MAX);
 WpeReadOutcome o;
 size_t got = 0;
 char *text = wpe_read_text(full, &ask, &got, &o);

 if (text == NULL)
 {
  startplan_startup_unread(s, &o);
  return;
 }
 s->content = text;
 s->length = (long)o.size;
 s->too_long = !startplan_read_whole(text, (ssize_t)got, o.size);
}

/**
 * startplan_reads_changed - Does a start-up file the box showed read
 * differently now?
 * @run: the plan that runs.
 *
 * gdb is given the path of a file the box showed (an admit of its path
 * and, for a .gdbinit, its own reading of it), never the text, so a file
 * edited while the box was open would run in its new form, unseen.  Every
 * start passes here: a file shown whole is compared by its text, and each
 * script a program carries inside itself by what it was when the box
 * showed it.
 * Return: the file's path, or NULL when every one is as it was shown.
 */
static const char *startplan_reads_changed(const WpeStartPlan *run)
{
 WpeStartPath now;
 const WpeStartPath *s;
 char *stamp;
 int i, a, changed;

 for (i = 0; i < run->npath; i++)
 {
  s = &run->path[i];
  if (s->role != WPE_PATH_READS)
   continue;
  for (a = 0; s->embedded && a < s->nadmit; a++)
  {
   stamp = startplan_stamp(s->admit[a]);
   changed = !stamp || (strcmp(stamp, STARTPLAN_STAMP_ABSENT) != 0 &&
                        strcmp(stamp, s->admit_stamp[a]) != 0);   /* too long never equals a text */
   free(stamp);
   if (changed)
    return s->admit[a];
  }
  if (s->embedded || s->too_long || s->refused || !s->content)
   continue;
  if (access(s->resolved, F_OK) != 0)
   continue;                    /* gone: it runs nothing, and the debugger says so itself */
  memset(&now, 0, sizeof now);
  startplan_read_startup(&now, s->resolved);
  changed = !now.content || now.refused || now.too_long || strcmp(now.content, s->content) != 0;
  free(now.content);
  if (changed)
   return s->resolved;
 }
 return NULL;
}

/**
 * startplan_add_startup_at - List one start-up file, when it exists.
 * @p: the plan; @row: the table's row; @full: the file's path; @given: the
 * path the box shows; @name: its name, to tell the user's own by; @st:
 * receives the file's identity.
 * Return: 1 when the file exists (listed, or the user's own), 0 when it
 * does not, -1 out of memory.
 */
static int startplan_add_startup_at(WpeStartPlan *p, const startplan_startup_file *row,
                                    const char *full, const char *given, const char *name,
                                    struct stat *st)
{
 WpeStartPath *s;

 if (stat(full, st) != 0)
  return 0;
 if (startplan_is_users_startup(name, st))
  return 1;
 if (wpe_startplan_path(p, given, WPE_PATH_READS, WPE_FROM_FOLDER, name, startplan_base(p)) < 0)
  return -1;
 s = &p->path[p->npath - 1];
 s->note = startplan_note_of(p, row);
 startplan_read_startup(s, full);
 startplan_trace("startplan reads %s %ld", full, s->length);
 return 1;
}

/**
 * startplan_add_startup - List one start-up file the working folder holds.
 * @p: the plan; @row: the table's row.
 * Return: 1 when the folder holds it (listed, or the user's own),
 * 0 when it does not, -1 out of memory.
 */
static int startplan_add_startup(WpeStartPlan *p, const startplan_startup_file *row)
{
 char full[WPE_STARTPLAN_PATH_MAX], given[WPE_STARTPLAN_PATH_MAX];
 struct stat st;

 if (WPE_FMT_WHOLE(full, "%s%c%s", startplan_base(p), STARTPLAN_SEP, row->file) != WPE_FMT_OK)
  return 0;
 if (WPE_FMT_WHOLE(given, ".%c%s", STARTPLAN_SEP, row->file) != WPE_FMT_OK)
  return 0;
 return startplan_add_startup_at(p, row, full, given, row->file, &st);
}

/**
 * startplan_last_name - The last component of a path.
 */
static const char *startplan_last_name(const char *path)
{
 const char *slash = strrchr(path, STARTPLAN_SEP);

 if (slash)
  return slash + 1;
 return path;
}

/**
 * startplan_program_paths - Where a program's own script would lie, as the
 * working folder names the program and as the box shows it.
 * @p: the plan, its working folder set; @program: the program as the tool
 * gets it; @suffix: the script's ending; @full/@given: receive the paths.
 * Return: 0, or -1 when they do not fit.
 */
static int startplan_program_paths(const WpeStartPlan *p, const char *program, const char *suffix,
                                   char *full, char *given, size_t sz)
{
 int n, m;

 if (program[0] == STARTPLAN_SEP)
 {
  n = wpe_fmt_whole(full, sz, "%s%s", program, suffix);
  m = wpe_fmt_whole(given, sz, "%s%s", program, suffix);
 }
 else if (strncmp(program, "." STARTPLAN_SEP_TEXT, 2) == 0)
 {
  n = wpe_fmt_whole(full, sz, "%s%c%s%s", startplan_base(p), STARTPLAN_SEP, program + 2, suffix);
  m = wpe_fmt_whole(given, sz, "%s%s", program, suffix);
 }
 else
 {
  n = wpe_fmt_whole(full, sz, "%s%c%s%s", startplan_base(p), STARTPLAN_SEP, program, suffix);
  m = wpe_fmt_whole(given, sz, ".%c%s%s", STARTPLAN_SEP, program, suffix);
 }
 if (n != WPE_FMT_OK || m != WPE_FMT_OK)
  return -1;
 return 0;
}

/**
 * startplan_program_real - The script beside the program's real file, when
 * the program is reached through a link.
 * @full: the script as the program was named; @suffix: its ending; @out:
 * receives the script beside the program's real path.
 * Return: 1 when that is another path, else 0.
 */
static int startplan_program_real(const char *full, const char *suffix, char *out, size_t sz)
{
 char program[WPE_STARTPLAN_PATH_MAX], real[WPE_PATH_SIZE];
 size_t len = strlen(full) - strlen(suffix);

 if (len >= sizeof program)
  return 0;
 memcpy(program, full, len);
 program[len] = '\0';
 if (!realpath(program, real) || strcmp(real, program) == 0)
  return 0;
 return wpe_fmt_whole(out, sz, "%s%s", real, suffix) == WPE_FMT_OK;
}

/**
 * startplan_add_program_startup - List a script named after the program
 * that the tool runs from beside it (gdb's <program>-gdb.py).
 * @p: the plan; @row: the table's row; @program: the program as the tool
 * gets it, or NULL.
 *
 * gdb looks beside the program's real file first, then beside the name it
 * was given, so a program reached through a link has two places; the same
 * file in both is listed once.
 * Return: 1 when one was found, 0 when none, -1 out of memory.
 */
static int startplan_add_program_startup(WpeStartPlan *p, const startplan_startup_file *row,
                                         const char *program)
{
 char full[WPE_STARTPLAN_PATH_MAX], given[WPE_STARTPLAN_PATH_MAX];
 char real[WPE_STARTPLAN_PATH_MAX];
 struct stat st, real_st;
 int rc, rc_real;

 if (!program || !*program)
  return 0;
 if (startplan_program_paths(p, program, row->file, full, given, sizeof given) < 0)
  return 0;
 rc = startplan_add_startup_at(p, row, full, given, startplan_last_name(full), &st);
 if (rc < 0 || !startplan_program_real(full, row->file, real, sizeof real))
  return rc;
 if (stat(real, &real_st) == 0 && rc > 0 &&
     real_st.st_dev == st.st_dev && real_st.st_ino == st.st_ino)
  return rc;
 rc_real = startplan_add_startup_at(p, row, real, real, startplan_last_name(real), &real_st);
 if (rc_real < 0)
  return -1;
 return rc || rc_real;
}

/* The parts of an ELF file the section reader reads (elf(5)).  Both classes,
   both byte orders; a number is read byte by byte, never through a cast.
   It decides which names a program carries, so it reads ELF only (the magic
   is the one defined above); a Mach-O file is not parsed here. */
#define STARTPLAN_ELF_MAGIC_LEN   4
#define STARTPLAN_ELF_IDENT_LEN   16
#define STARTPLAN_ELF_CLASS_AT    4
#define STARTPLAN_ELF_DATA_AT     5
#define STARTPLAN_ELF_CLASS_32    1
#define STARTPLAN_ELF_CLASS_64    2
#define STARTPLAN_ELF_LSB         1
#define STARTPLAN_ELF_MSB         2
#define STARTPLAN_ELF32_HEADER    52
#define STARTPLAN_ELF64_HEADER    64
#define STARTPLAN_ELF32_SECTION   40
#define STARTPLAN_ELF64_SECTION   64
#define STARTPLAN_ELF_NOBITS      8        /* a section with no bytes in the file */
/* The section names' table is read whole: a program's is a few hundred bytes. */
#define STARTPLAN_ELF_NAMES_MAX   1048576

/* What the section reader knows of the file it reads. */
typedef struct {
 int wide;                   /* 64-bit class                                        */
 int big;                    /* big-endian                                          */
 uint64_t file_size;
 uint64_t table;             /* where the section headers start                     */
 unsigned entsize;           /* the size of one section header                      */
 unsigned count;             /* how many there are                                  */
 unsigned names;             /* the index of the section that holds their names    */
} startplan_elf;

/* One section header: what the reader needs of it. */
typedef struct {
 uint64_t name;              /* offset of its name in the names' table              */
 uint64_t type;
 uint64_t offset;
 uint64_t size;
} startplan_elf_section;

/**
 * startplan_elf_num - A number of an ELF file.
 * @b: its bytes; @size: how many; @big: 1 when the first is the most significant.
 */
static uint64_t startplan_elf_num(const unsigned char *b, unsigned size, int big)
{
 uint64_t v = 0;
 unsigned i;

 for (i = 0; i < size; i++)
 {
  if (big)
   v = (v << 8) | b[i];
  else
   v |= (uint64_t)b[i] << (8 * i);
 }
 return v;
}

/**
 * startplan_elf_fits - Do @n bytes at @off lie inside the file?
 * Return: 1 when they do (no sum can overflow), else 0.
 */
static int startplan_elf_fits(const startplan_elf *e, uint64_t off, uint64_t n)
{
 return n <= e->file_size && off <= e->file_size - n;
}

/**
 * startplan_pread - Read exactly @n bytes of the file at @off.
 * Return: 0, or -1 when the file ends or fails before they are all read.
 */
static int startplan_pread(int fd, uint64_t off, void *buf, size_t n)
{
 size_t done = 0;
 ssize_t got;

 while (done < n)
 {
  got = pread(fd, (char *)buf + done, n - done, (off_t)(off + done));
  if (got <= 0)
   return -1;
  done += (size_t)got;
 }
 return 0;
}

/**
 * startplan_elf_read - Read @n bytes of the file at @off.
 * Return: 0, or -1 when they are not all inside the file.
 */
static int startplan_elf_read(int fd, const startplan_elf *e, uint64_t off, void *buf, size_t n)
{
 if (!startplan_elf_fits(e, off, n))
  return -1;
 return startplan_pread(fd, off, buf, n);
}

/**
 * startplan_elf_fields - Take the section table's place from the file header.
 * @h: the header; @e: its class and byte order set, receives the fields.
 * Return: 1 when the table is whole inside the file, else 0.
 */
static int startplan_elf_fields(const unsigned char *h, startplan_elf *e)
{
 unsigned least;

 if (e->wide)
 {
  e->table = startplan_elf_num(h + 0x28, 8, e->big);
  e->entsize = (unsigned)startplan_elf_num(h + 0x3A, 2, e->big);
  e->count = (unsigned)startplan_elf_num(h + 0x3C, 2, e->big);
  e->names = (unsigned)startplan_elf_num(h + 0x3E, 2, e->big);
  least = STARTPLAN_ELF64_SECTION;
 }
 else
 {
  e->table = startplan_elf_num(h + 0x20, 4, e->big);
  e->entsize = (unsigned)startplan_elf_num(h + 0x2E, 2, e->big);
  e->count = (unsigned)startplan_elf_num(h + 0x30, 2, e->big);
  e->names = (unsigned)startplan_elf_num(h + 0x32, 2, e->big);
  least = STARTPLAN_ELF32_SECTION;
 }
 if (e->count == 0 || e->names >= e->count || e->entsize < least)
  return 0;
 return startplan_elf_fits(e, e->table, (uint64_t)e->count * e->entsize);
}

/**
 * startplan_elf_open_header - Read the header of an ELF file.
 * @fd: the file; @e: receives what the reader needs.
 * Return: 1 when it is an ELF file with a whole section table, else 0 (not
 * ELF, another class, cut short, a table that does not fit the file).
 */
static int startplan_elf_open_header(int fd, startplan_elf *e)
{
 unsigned char h[STARTPLAN_ELF64_HEADER];
 struct stat st;
 size_t len;

 if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
  return 0;
 e->file_size = (uint64_t)st.st_size;
 if (startplan_elf_read(fd, e, 0, h, STARTPLAN_ELF_IDENT_LEN) != 0 ||
     memcmp(h, STARTPLAN_ELF_MAGIC, STARTPLAN_ELF_MAGIC_LEN) != 0)
  return 0;
 if (h[STARTPLAN_ELF_CLASS_AT] != STARTPLAN_ELF_CLASS_32 &&
     h[STARTPLAN_ELF_CLASS_AT] != STARTPLAN_ELF_CLASS_64)
  return 0;
 if (h[STARTPLAN_ELF_DATA_AT] != STARTPLAN_ELF_LSB && h[STARTPLAN_ELF_DATA_AT] != STARTPLAN_ELF_MSB)
  return 0;
 e->wide = h[STARTPLAN_ELF_CLASS_AT] == STARTPLAN_ELF_CLASS_64;
 e->big = h[STARTPLAN_ELF_DATA_AT] == STARTPLAN_ELF_MSB;
 len = e->wide ? STARTPLAN_ELF64_HEADER : STARTPLAN_ELF32_HEADER;
 if (startplan_elf_read(fd, e, 0, h, len) != 0)
  return 0;
 return startplan_elf_fields(h, e);
}

/**
 * startplan_elf_section_at - Read the @i'th section header.
 * Return: 0, or -1 when it cannot be read.
 */
static int startplan_elf_section_at(int fd, const startplan_elf *e, unsigned i,
                                    startplan_elf_section *s)
{
 unsigned char b[STARTPLAN_ELF64_SECTION];
 size_t len = e->wide ? STARTPLAN_ELF64_SECTION : STARTPLAN_ELF32_SECTION;

 if (startplan_elf_read(fd, e, e->table + (uint64_t)i * e->entsize, b, len) != 0)
  return -1;
 s->name = startplan_elf_num(b, 4, e->big);
 s->type = startplan_elf_num(b + 4, 4, e->big);
 if (e->wide)
 {
  s->offset = startplan_elf_num(b + 24, 8, e->big);
  s->size = startplan_elf_num(b + 32, 8, e->big);
 }
 else
 {
  s->offset = startplan_elf_num(b + 16, 4, e->big);
  s->size = startplan_elf_num(b + 20, 4, e->big);
 }
 return 0;
}

/**
 * startplan_elf_has_bytes - Does the section hold bytes that lie in the file?
 */
static int startplan_elf_has_bytes(const startplan_elf *e, const startplan_elf_section *s)
{
 return s->type != STARTPLAN_ELF_NOBITS && startplan_elf_fits(e, s->offset, s->size);
}

/**
 * startplan_elf_names - Read the table of the sections' names.
 * Return: the names, malloc'd and ended by a NUL, with their size in @len,
 * or NULL when there is no such table in the file.
 */
static char *startplan_elf_names(int fd, const startplan_elf *e, size_t *len)
{
 startplan_elf_section s;
 char *names;

 if (startplan_elf_section_at(fd, e, e->names, &s) != 0 || !startplan_elf_has_bytes(e, &s) ||
     s.size > STARTPLAN_ELF_NAMES_MAX)
  return NULL;
 if (!(names = malloc((size_t)s.size + 1)))
  return NULL;
 if (startplan_elf_read(fd, e, s.offset, names, (size_t)s.size) != 0)
 {
  free(names);
  return NULL;
 }
 names[s.size] = '\0';
 *len = (size_t)s.size;
 return names;
}

/**
 * startplan_elf_find - Find a section by its name.
 * @names/@len: the names' table; @name: the section's name; @s: receives it.
 * Return: 1 when found with its bytes in the file, else 0.
 */
static int startplan_elf_find(int fd, const startplan_elf *e, const char *names, size_t len,
                              const char *name, startplan_elf_section *s)
{
 unsigned i;

 for (i = 0; i < e->count; i++)
 {
  if (startplan_elf_section_at(fd, e, i, s) != 0)
   return 0;
  if (s->name < len && strcmp(names + s->name, name) == 0)
   return startplan_elf_has_bytes(e, s);
 }
 return 0;
}

/* The parts of a Mach-O file the section reader reads (<mach-o/loader.h>,
   <mach-o/fat.h>).  A thin file is a header, then load commands; the
   segment commands list sections, each with the offset and size of its
   bytes from the start of the image.  A universal file is a table of
   slices, each a thin image, always big-endian.  Every number is read byte
   by byte and checked against the bytes the file (or the slice) has.  A
   Mach-O section's name holds 16 characters, so gdb's ".debug_gdb_scripts"
   is "__debug_gdb_scri". */
#define STARTPLAN_MACHO_NAME_LEN        16
#define STARTPLAN_MACHO_HEADER_32       28
#define STARTPLAN_MACHO_HEADER_64       32
#define STARTPLAN_MACHO_NCMDS_AT        16
#define STARTPLAN_MACHO_SIZEOFCMDS_AT   20
#define STARTPLAN_MACHO_CMD_LEN         8
#define STARTPLAN_MACHO_CMDS_MAX        65536
#define STARTPLAN_MACHO_LC_SEGMENT      0x1
#define STARTPLAN_MACHO_LC_SEGMENT_64   0x19
#define STARTPLAN_MACHO_SEG_32          56
#define STARTPLAN_MACHO_SEG_64          72
#define STARTPLAN_MACHO_NSECTS_AT_32    48
#define STARTPLAN_MACHO_NSECTS_AT_64    64
#define STARTPLAN_MACHO_SECT_32         68
#define STARTPLAN_MACHO_SECT_64         80
#define STARTPLAN_MACHO_SECT_SIZE_AT_32 36
#define STARTPLAN_MACHO_SECT_SIZE_AT_64 40
#define STARTPLAN_MACHO_SECT_OFF_AT_32  40
#define STARTPLAN_MACHO_SECT_OFF_AT_64  48
#define STARTPLAN_MACHO_SECT_FLAGS_32   56
#define STARTPLAN_MACHO_SECT_FLAGS_64   64
#define STARTPLAN_MACHO_TYPE_MASK       0xff
#define STARTPLAN_MACHO_ZEROFILL        0x1     /* S_ZEROFILL: no bytes in the file */
#define STARTPLAN_MACHO_GB_ZEROFILL     0xc
#define STARTPLAN_MACHO_TLS_ZEROFILL    0x12
#define STARTPLAN_FAT_NARCH_AT          4
#define STARTPLAN_FAT_TABLE_AT          8
#define STARTPLAN_FAT_ARCH_32           20
#define STARTPLAN_FAT_ARCH_64           32
#define STARTPLAN_FAT_OFFSET_AT         8
#define STARTPLAN_FAT_SIZE_AT_32        12
#define STARTPLAN_FAT_SIZE_AT_64        16
/* No universal file has more slices than this; a Java class file, which
   starts with the same four bytes, has its version in the next four, 45 or
   more, so a count from here up is a class file. */
#define STARTPLAN_FAT_ARCH_MAX          44
#define STARTPLAN_MAGIC_LEN             4
#define STARTPLAN_COMPARE_CHUNK         4096

#define STARTPLAN_SECTION_NONE   WPE_STARTPLAN_SECTION_NONE
#define STARTPLAN_SECTION_FOUND  WPE_STARTPLAN_SECTION_FOUND

/* The command's number without the bit that says a loader that does not know
   the command must refuse the file (LC_REQ_DYLD): gdb compares without it. */
#define STARTPLAN_MACHO_CMD_MASK        0x7fffffffu
#define STARTPLAN_MACHO_CPU_AT          4
/* The work one file may cost, whatever it claims: the commands and sections
   looked at, over all its slices.  A real program has a few hundred; past
   this the file could not be read.  A universal file may name one image in
   every slice, so the budget is the file's, not the image's. */
#define STARTPLAN_MACHO_STEPS_MAX       16384

/* One Mach-O image: a whole thin file, or one slice of a universal one. */
typedef struct {
 int wide;                   /* 64-bit                                              */
 int big;                    /* big-endian                                          */
 uint64_t base;              /* where the image starts in the file                  */
 uint64_t size;              /* how many bytes it has                               */
 uint64_t ncmds;
 uint64_t cmds_size;
 long cpu;                   /* its cputype, as the header gives it                 */
} startplan_macho;

/* The section being collected, over every slice of the file. */
typedef struct {
 char want[STARTPLAN_MACHO_NAME_LEN + 1];   /* its name as a Mach-O writes it    */
 unsigned char *out;
 size_t max;
 uint64_t total;                            /* the bytes of every distinct copy  */
 uint64_t at[STARTPLAN_FAT_ARCH_MAX];       /* where each copy lies in the file  */
 uint64_t len[STARTPLAN_FAT_ARCH_MAX];
 long cpus[STARTPLAN_FAT_ARCH_MAX][STARTPLAN_FAT_ARCH_MAX];   /* every image a copy is in */
 int ncpus[STARTPLAN_FAT_ARCH_MAX];
 uint64_t out_at[STARTPLAN_FAT_ARCH_MAX];   /* where each copy lies in @out      */
 int copies;
 int found;                                 /* a section of the name was taken   */
 unsigned steps;                            /* the work done so far              */
} startplan_macho_take;

/**
 * startplan_macho_read - Read @n bytes of an image at @off.
 * Return: 0, or -1 when they are not all inside the image.
 */
static int startplan_macho_read(int fd, const startplan_macho *m, uint64_t off, void *buf, size_t n)
{
 if (n > m->size || off > m->size - n)
  return -1;
 return startplan_pread(fd, m->base + off, buf, n);
}

/**
 * startplan_macho_kind - Say what the first four bytes of a file are.
 * @magic: them; @m: receives the class and the byte order of a thin file.
 * Return: 1 for a thin Mach-O file, 2 for a universal one, 0 for neither.
 */
static int startplan_macho_kind(const unsigned char *magic, startplan_macho *m)
{
 if (memcmp(magic, STARTPLAN_FAT_MAGIC, STARTPLAN_MAGIC_LEN) == 0 ||
     memcmp(magic, STARTPLAN_FAT_MAGIC_64, STARTPLAN_MAGIC_LEN) == 0)
  return 2;
 m->wide = memcmp(magic, STARTPLAN_MACHO_MAGIC_64, STARTPLAN_MAGIC_LEN) == 0 ||
           memcmp(magic, STARTPLAN_MACHO_MAGIC_64_SW, STARTPLAN_MAGIC_LEN) == 0;
 m->big = memcmp(magic, STARTPLAN_MACHO_MAGIC_32, STARTPLAN_MAGIC_LEN) == 0 ||
          memcmp(magic, STARTPLAN_MACHO_MAGIC_64, STARTPLAN_MAGIC_LEN) == 0;
 return m->wide || m->big || memcmp(magic, STARTPLAN_MACHO_MAGIC_32_SW, STARTPLAN_MAGIC_LEN) == 0;
}

/**
 * startplan_macho_open_image - Read the header of a thin image.
 * @fd: the file; @m: its base and size set, receives the rest.
 * Return: 0, or -1 when the header is not whole or its load commands claim
 * more room or more commands than the image has.
 */
static int startplan_macho_open_image(int fd, startplan_macho *m)
{
 unsigned char h[STARTPLAN_MACHO_HEADER_64];
 size_t len;

 if (startplan_macho_read(fd, m, 0, h, STARTPLAN_MAGIC_LEN) != 0 ||
     startplan_macho_kind(h, m) != 1)
  return -1;
 len = m->wide ? STARTPLAN_MACHO_HEADER_64 : STARTPLAN_MACHO_HEADER_32;
 if (startplan_macho_read(fd, m, 0, h, len) != 0)
  return -1;
 m->cpu = (long)(int32_t)startplan_elf_num(h + STARTPLAN_MACHO_CPU_AT, 4, m->big);
 m->ncmds = startplan_elf_num(h + STARTPLAN_MACHO_NCMDS_AT, 4, m->big);
 m->cmds_size = startplan_elf_num(h + STARTPLAN_MACHO_SIZEOFCMDS_AT, 4, m->big);
 if (m->cmds_size > m->size - len || m->ncmds > STARTPLAN_MACHO_CMDS_MAX ||
     m->ncmds * STARTPLAN_MACHO_CMD_LEN > m->cmds_size)
  return -1;
 return 0;
}

/**
 * startplan_macho_is_zerofill - Does a section of this type have no bytes in the file?
 */
static int startplan_macho_is_zerofill(unsigned long flags)
{
 unsigned long type = flags & STARTPLAN_MACHO_TYPE_MASK;

 return type == STARTPLAN_MACHO_ZEROFILL || type == STARTPLAN_MACHO_GB_ZEROFILL ||
        type == STARTPLAN_MACHO_TLS_ZEROFILL;
}

/**
 * startplan_macho_same - Do two places of the file hold the same @n bytes?
 * Return: 1 when they do, 0 when they differ, -1 when one cannot be read.
 */
static int startplan_macho_same(int fd, uint64_t a, uint64_t b, uint64_t n)
{
 unsigned char x[STARTPLAN_COMPARE_CHUNK], y[STARTPLAN_COMPARE_CHUNK];
 size_t step;

 while (n > 0)
 {
  step = n < sizeof x ? (size_t)n : sizeof x;
  if (startplan_pread(fd, a, x, step) != 0 || startplan_pread(fd, b, y, step) != 0)
   return -1;
  if (memcmp(x, y, step) != 0)
   return 0;
  a += step;
  b += step;
  n -= step;
 }
 return 1;
}

/**
 * startplan_macho_copy_known - Is a section's text already taken from another slice?
 * @which: receives the copy it equals.
 * Return: 1 when it is, 0 when it is new, -1 when the file cannot be read.
 */
static int startplan_macho_copy_known(int fd, const startplan_macho_take *t, uint64_t at,
                                      uint64_t len, int *which)
{
 int i, same;

 for (i = 0; i < t->copies; i++)
 {
  if (t->len[i] != len)
   continue;
  if ((same = startplan_macho_same(fd, t->at[i], at, len)) != 0)
  {
   *which = i;
   return same;
  }
 }
 return 0;
}

/**
 * startplan_macho_add_cpu - Say that a copy is also in the image of @cpu.
 * @which: the copy.
 *
 * A script two processors share is named for both, so a user of either
 * knows it is his.
 */
static void startplan_macho_add_cpu(startplan_macho_take *t, int which, long cpu)
{
 int i;

 for (i = 0; i < t->ncpus[which]; i++)
  if (t->cpus[which][i] == cpu)
   return;
 if (t->ncpus[which] < STARTPLAN_FAT_ARCH_MAX)
  t->cpus[which][t->ncpus[which]++] = cpu;
}

/**
 * startplan_macho_ends_in_nul - Does a copy of the section end in a NUL?
 * @bytes/@len: the copy, read.
 *
 * The scripts of a copy are entries that each end in a NUL.  A copy that
 * does not would join the first entry of the next copy into one name that
 * nothing loads, while the debugger loads the next copy's entry on its own.
 * So the copy cannot be read, and is never taken for one that carries none.
 */
static int startplan_macho_ends_in_nul(const unsigned char *bytes, uint64_t len)
{
 return len == 0 || bytes[len - 1] == '\0';
}

/**
 * startplan_macho_record_copy - Remember a copy of the section, where it
 * lies in the file, in the output and in which image.
 */
static void startplan_macho_record_copy(startplan_macho_take *t, const startplan_macho *m,
                                        uint64_t off, uint64_t len)
{
 t->at[t->copies] = m->base + off;
 t->len[t->copies] = len;
 t->ncpus[t->copies] = 0;
 startplan_macho_add_cpu(t, t->copies, m->cpu);
 t->out_at[t->copies++] = t->total;
 t->total += len;
}

/**
 * startplan_macho_take_bytes - Take a section's bytes, once for each distinct text.
 * @m: the image; @off/@len: the section's place in it.
 * Return: 1 when taken or already taken from a slice, -1 when the bytes are
 * not all in the file.
 */
static int startplan_macho_take_bytes(int fd, const startplan_macho *m, startplan_macho_take *t,
                                      uint64_t off, uint64_t len)
{
 uint64_t room = t->total < t->max ? t->max - t->total : 0;
 size_t put = t->total < t->max ? (size_t)t->total : t->max;
 int known = 0, which = 0;

 if (len > m->size || off > m->size - len)
  return -1;
 t->found = 1;
 /* A copy longer than the room is never read nor compared: the caller
    shows it as too long, and the work stays bounded by the room. */
 if (len <= t->max && (known = startplan_macho_copy_known(fd, t, m->base + off, len, &which)) != 0)
 {
  if (known > 0)
   startplan_macho_add_cpu(t, which, m->cpu);
  return known;
 }
 if (t->copies >= STARTPLAN_FAT_ARCH_MAX)
  return -1;
 if (len <= room)
 {
  if (startplan_pread(fd, m->base + off, t->out + put, (size_t)len) != 0)
   return -1;
  if (!startplan_macho_ends_in_nul(t->out + put, len))
   return -1;
 }
 startplan_macho_record_copy(t, m, off, len);
 return 1;
}

/**
 * startplan_macho_section_is - Is a section header's name the one wanted?
 */
static int startplan_macho_section_is(const unsigned char *name, const char *want)
{
 size_t len = strlen(want);

 return memcmp(name, want, len) == 0 &&
        (len == STARTPLAN_MACHO_NAME_LEN || name[len] == '\0');
}

/**
 * startplan_macho_section_at - Look at one section header of a segment.
 * @wide: the form of the segment command (64-bit sections), whatever the
 * file's class; @pos: where the header starts in the image.
 * Return: 0 when it is another section, has no bytes in the file, or was
 * taken, -1 when it cannot be read or the work of the file is spent.
 */
static int startplan_macho_section_at(int fd, const startplan_macho *m, startplan_macho_take *t,
                                      int wide, uint64_t pos)
{
 unsigned char b[STARTPLAN_MACHO_SECT_64];
 size_t len = wide ? STARTPLAN_MACHO_SECT_64 : STARTPLAN_MACHO_SECT_32;
 unsigned size_at = wide ? STARTPLAN_MACHO_SECT_SIZE_AT_64 : STARTPLAN_MACHO_SECT_SIZE_AT_32;
 unsigned off_at = wide ? STARTPLAN_MACHO_SECT_OFF_AT_64 : STARTPLAN_MACHO_SECT_OFF_AT_32;
 unsigned flags_at = wide ? STARTPLAN_MACHO_SECT_FLAGS_64 : STARTPLAN_MACHO_SECT_FLAGS_32;
 unsigned size_len = wide ? 8 : 4;

 if (++t->steps > STARTPLAN_MACHO_STEPS_MAX)
  return -1;
 if (startplan_macho_read(fd, m, pos, b, len) != 0)
  return -1;
 if (!startplan_macho_section_is(b, t->want))
  return 0;
 if (startplan_macho_is_zerofill(startplan_elf_num(b + flags_at, 4, m->big)))
  return 0;
 return startplan_macho_take_bytes(fd, m, t, startplan_elf_num(b + off_at, 4, m->big),
                                   startplan_elf_num(b + size_at, size_len, m->big)) < 0 ? -1 : 0;
}

/**
 * startplan_macho_segment - Look through the sections of one segment command.
 * @wide: its form, LC_SEGMENT_64 or LC_SEGMENT, whatever the file's class;
 * @pos/@cmdsize: where the command starts in the image and what it claims.
 * Return: 0, or -1 when the command claims more than it holds or cannot be
 * read.  Every section of the name is taken, not the first.
 */
static int startplan_macho_segment(int fd, const startplan_macho *m, startplan_macho_take *t,
                                   int wide, uint64_t pos, uint64_t cmdsize)
{
 unsigned char b[STARTPLAN_MACHO_SEG_64];
 uint64_t seg = wide ? STARTPLAN_MACHO_SEG_64 : STARTPLAN_MACHO_SEG_32;
 uint64_t sect = wide ? STARTPLAN_MACHO_SECT_64 : STARTPLAN_MACHO_SECT_32;
 uint64_t nsects, i;

 if (cmdsize < seg || startplan_macho_read(fd, m, pos, b, (size_t)seg) != 0)
  return -1;
 nsects = startplan_elf_num(b + (wide ? STARTPLAN_MACHO_NSECTS_AT_64 : STARTPLAN_MACHO_NSECTS_AT_32),
                            4, m->big);
 if (nsects > (cmdsize - seg) / sect)
  return -1;
 for (i = 0; i < nsects; i++)
 {
  if (startplan_macho_section_at(fd, m, t, wide, pos + seg + i * sect) != 0)
   return -1;
 }
 return 0;
}

/**
 * startplan_macho_image - Look through the load commands of a thin image.
 *
 * Both forms of the segment command are read in either class, without the
 * bit a loader that does not know it refuses on, as gdb's reader takes them:
 * what the reader does not read must never be what hides a script.  Every
 * section of the name in the image is taken.
 * Return: 0, or -1 when its commands lie about their size or count, it is
 * cut short, or the work of the file is spent.
 */
static int startplan_macho_image(int fd, startplan_macho *m, startplan_macho_take *t)
{
 unsigned char c[STARTPLAN_MACHO_CMD_LEN];
 uint64_t pos, end, cmd, cmdsize, i;

 if (startplan_macho_open_image(fd, m) != 0)
  return -1;
 pos = m->wide ? STARTPLAN_MACHO_HEADER_64 : STARTPLAN_MACHO_HEADER_32;
 end = pos + m->cmds_size;
 for (i = 0; i < m->ncmds; i++)
 {
  if (++t->steps > STARTPLAN_MACHO_STEPS_MAX || startplan_macho_read(fd, m, pos, c, sizeof c) != 0)
   return -1;
  cmd = startplan_elf_num(c, 4, m->big) & STARTPLAN_MACHO_CMD_MASK;
  cmdsize = startplan_elf_num(c + 4, 4, m->big);
  if (cmdsize < sizeof c || cmdsize > end - pos)
   return -1;
  if (cmd == STARTPLAN_MACHO_LC_SEGMENT_64 &&
      startplan_macho_segment(fd, m, t, 1, pos, cmdsize) != 0)
   return -1;
  if (cmd == STARTPLAN_MACHO_LC_SEGMENT &&
      startplan_macho_segment(fd, m, t, 0, pos, cmdsize) != 0)
   return -1;
  pos += cmdsize;
 }
 return 0;
}

/**
 * startplan_macho_slice - Look through one slice of a universal file.
 * @off/@len: where it lies in the file.
 * Return: 0, or -1 when the slice cannot be read; a slice that is a static
 * library has no section, and one that is nothing known cannot be read.
 */
static int startplan_macho_slice(int fd, uint64_t file_size, startplan_macho_take *t, uint64_t off,
                                 uint64_t len)
{
 startplan_macho m;
 unsigned char magic[sizeof STARTPLAN_AR_MAGIC - 1];

 if (len < sizeof magic || len > file_size || off > file_size - len)
  return -1;
 if (startplan_pread(fd, off, magic, sizeof magic) != 0)
  return -1;
 if (memcmp(magic, STARTPLAN_AR_MAGIC, sizeof magic) == 0)
  return 0;
 memset(&m, 0, sizeof m);
 m.base = off;
 m.size = len;
 return startplan_macho_image(fd, &m, t);
}

/**
 * startplan_macho_universal - Look through every slice of a universal file.
 * @file_size: the file's size.
 * Return: 0 (the sections taken are in @t; none when no slice has it, or
 * the file is a Java class file), or -1 when the table or any slice cannot
 * be read whole.
 */
static int startplan_macho_universal(int fd, uint64_t file_size, startplan_macho_take *t)
{
 unsigned char h[STARTPLAN_FAT_TABLE_AT], a[STARTPLAN_FAT_ARCH_64];
 uint64_t count, ent, off, len, i;
 int wide;

 if (startplan_pread(fd, 0, h, sizeof h) != 0)
  return -1;
 wide = memcmp(h, STARTPLAN_FAT_MAGIC_64, STARTPLAN_MAGIC_LEN) == 0;
 count = startplan_elf_num(h + STARTPLAN_FAT_NARCH_AT, 4, 1);
 if (!wide && count > STARTPLAN_FAT_ARCH_MAX)
  return 0;
 ent = wide ? STARTPLAN_FAT_ARCH_64 : STARTPLAN_FAT_ARCH_32;
 if (count == 0 || count > STARTPLAN_FAT_ARCH_MAX || file_size < sizeof h ||
     count * ent > file_size - sizeof h)
  return -1;
 for (i = 0; i < count; i++)
 {
  if (startplan_pread(fd, sizeof h + i * ent, a, (size_t)ent) != 0)
   return -1;
  off = startplan_elf_num(a + STARTPLAN_FAT_OFFSET_AT, wide ? 8 : 4, 1);
  len = startplan_elf_num(a + (wide ? STARTPLAN_FAT_SIZE_AT_64 : STARTPLAN_FAT_SIZE_AT_32),
                          wide ? 8 : 4, 1);
  if (startplan_macho_slice(fd, file_size, t, off, len) != 0)
   return -1;
 }
 return 0;
}

/**
 * startplan_macho_want - Write a section's name as a Mach-O file spells it.
 * @name: gdb's name for it (".debug_gdb_scripts"); @t: receives it.
 *
 * A leading dot becomes two underscores and the name is cut at 16 characters.
 */
static void startplan_macho_want(const char *name, startplan_macho_take *t)
{
 size_t n = 0;

 if (*name == '.')
 {
  t->want[n++] = '_';
  t->want[n++] = '_';
  name++;
 }
 while (*name && n < STARTPLAN_MACHO_NAME_LEN)
  t->want[n++] = *name++;
 t->want[n] = '\0';
}

/**
 * startplan_size_of - A size of the file as the host's size type, never
 * wrapped: a size the host cannot hold is the largest it can.
 */
static size_t startplan_size_of(uint64_t n)
{
 if (n > (uint64_t)SIZE_MAX)
  return SIZE_MAX;
 return (size_t)n;
}

/**
 * startplan_macho_section - Read a named section of a Mach-O program.
 * @fd: the file, which starts with a Mach-O magic; @kind: 1 thin, 2 universal;
 * @size: receives the whole size of the section's bytes, every distinct
 * copy's; @copies/@ncopies: receive where each copy lies in @out and which
 * image it is from, or NULL.
 * Return: STARTPLAN_SECTION_FOUND, STARTPLAN_SECTION_NONE, or
 * WPE_STARTPLAN_SECTION_UNREAD.
 */
static int startplan_macho_section(int fd, int kind, const char *name, unsigned char *out,
                                   size_t max, size_t *size, WpeStartplanCopy *copies, int *ncopies)
{
 startplan_macho_take t;
 startplan_macho m;
 struct stat st;
 int rc, i;

 if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
  return WPE_STARTPLAN_SECTION_UNREAD;
 memset(&t, 0, sizeof t);
 startplan_macho_want(name, &t);
 t.out = out;
 t.max = max;
 if (kind == 2)
  rc = startplan_macho_universal(fd, (uint64_t)st.st_size, &t);
 else
 {
  memset(&m, 0, sizeof m);
  m.size = (uint64_t)st.st_size;
  rc = startplan_macho_image(fd, &m, &t);
 }
 if (rc < 0)
  return WPE_STARTPLAN_SECTION_UNREAD;
 if (!t.found)
  return STARTPLAN_SECTION_NONE;
 *size = startplan_size_of(t.total);
 for (i = 0; copies && i < t.copies; i++)
 {
  memcpy(copies[i].cpus, t.cpus[i], sizeof copies[i].cpus);
  copies[i].ncpus = t.ncpus[i];
  copies[i].at = startplan_size_of(t.out_at[i]);
  copies[i].len = startplan_size_of(t.len[i]);
 }
 if (ncopies)
  *ncopies = t.copies;
 return STARTPLAN_SECTION_FOUND;
}

/**
 * startplan_elf_scan - Read a named section of an open ELF program.
 * @fd: the file; the rest as wpe_startplan_program_section.
 * Return: 1 when the section is there, else 0.
 */
static int startplan_elf_scan(int fd, const char *name, unsigned char *out, size_t max, size_t *size)
{
 startplan_elf e;
 startplan_elf_section s;
 char *names;
 size_t len = 0, take;
 int found = 0;

 if (startplan_elf_open_header(fd, &e) && (names = startplan_elf_names(fd, &e, &len)) != NULL)
 {
  if (startplan_elf_find(fd, &e, names, len, name, &s))
  {
   take = s.size < max ? (size_t)s.size : max;
   if (startplan_elf_read(fd, &e, s.offset, out, take) == 0)
   {
    *size = (size_t)s.size;
    found = 1;
   }
  }
  free(names);
 }
 return found;
}

/**
 * wpe_startplan_program_section - Read a named section of a program.
 * @file: the program; @name: the section (".debug_gdb_scripts"); @out/@max:
 * receive its first bytes; @size: receives its whole size.
 *
 * The user is shown what gdb would run out of the program before it starts,
 * so the debug box can name a script that travels inside the executable and
 * not only one that lies beside it.  The program is ELF (Linux, the BSDs) or
 * Mach-O (macOS: thin in either byte order and class, or universal, every
 * slice read; the section's bytes of slices that differ follow each other).
 * The file is read with its own header's numbers only after each is checked
 * against the file's size.  An ELF program that is cut short, or whose
 * headers point past its end, has no such section.  A Mach-O file that
 * begins as one but whose commands or slices lie or are cut short could not
 * be read, which is not the same as carrying none: the section may be in the
 * part nobody could read.
 * Return: STARTPLAN_SECTION_FOUND, STARTPLAN_SECTION_NONE (not a program, or
 * it carries none) or WPE_STARTPLAN_SECTION_UNREAD.
 */
int wpe_startplan_program_section(const char *file, const char *name, unsigned char *out,
                                  size_t max, size_t *size)
{
 return wpe_startplan_program_copies(file, name, out, max, size, NULL, NULL);
}

/**
 * startplan_open_unread - Did the program's open fail for a reason that
 * leaves what it carries unknown?
 * @o: what the read owner found.
 * Return: 1 for a refusal of the system (a program closed to reading, a
 * folder it cannot pass), 0 for a file that is not there or is not a file.
 */
static int startplan_open_unread(const WpeReadOutcome *o)
{
 return o->why == WPE_READ_REFUSED_BY_SYSTEM && o->err != ENOENT && o->err != ENOTDIR;
}

/**
 * startplan_magic_read - Read the first bytes of a program.
 * @magic: receives STARTPLAN_MAGIC_LEN bytes.
 * Return: 1 when they were read, 0 when the file is shorter than a magic
 * (not a program), -1 when the system failed the read.
 */
static int startplan_magic_read(int fd, unsigned char *magic)
{
 ssize_t got;

 do
  got = pread(fd, magic, STARTPLAN_MAGIC_LEN, 0);
 while (got < 0 && errno == EINTR);
 if (got < 0)
  return -1;
 return got == STARTPLAN_MAGIC_LEN;
}

/**
 * wpe_startplan_program_copies - Read a named section of a program, copy
 * by copy.
 * @file/@name/@out/@max/@size: as wpe_startplan_program_section;
 * @copies: room for WPE_STARTPLAN_COPIES_MAX, or NULL; @ncopies: receives
 * how many.
 *
 * A universal Mach-O file carries one copy of the section for each slice
 * whose text differs; each copy says which processor it is for, and where
 * its bytes lie in @out.  A copy that does not end its last entry is a file
 * that could not be read.  What the reader does not understand is never
 * "carries none": a program the system will not open for reading, a read
 * that fails, a Mach-O file that lies or runs past its end, or one that costs
 * more work than any program does, is WPE_STARTPLAN_SECTION_UNREAD.
 * Return: as wpe_startplan_program_section.
 */
int wpe_startplan_program_copies(const char *file, const char *name, unsigned char *out,
                                 size_t max, size_t *size, WpeStartplanCopy *copies, int *ncopies)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN(STARTPLAN_PROGRAM_WHAT);
 WpeReadOutcome o;
 startplan_macho probe;
 unsigned char magic[STARTPLAN_MAGIC_LEN];
 int fd, kind, got, found = STARTPLAN_SECTION_NONE;

 if (ncopies)
  *ncopies = 0;
 if (!file || !name || !out || !size)
  return STARTPLAN_SECTION_NONE;
 if ((fd = wpe_read_open(file, &ask, &o)) < 0)
  return startplan_open_unread(&o) ? WPE_STARTPLAN_SECTION_UNREAD : STARTPLAN_SECTION_NONE;
 memset(&probe, 0, sizeof probe);
 got = startplan_magic_read(fd, magic);
 if (got < 0)
  found = WPE_STARTPLAN_SECTION_UNREAD;
 else if (got > 0 && memcmp(magic, STARTPLAN_ELF_MAGIC, STARTPLAN_MAGIC_LEN) == 0)
 {
  found = startplan_elf_scan(fd, name, out, max, size);
  if (found && copies && ncopies)
  {
   copies[0].cpus[0] = 0;
   copies[0].ncpus = 1;
   copies[0].at = 0;
   copies[0].len = *size;
   *ncopies = 1;
  }
 }
 else if (got > 0 && (kind = startplan_macho_kind(magic, &probe)) != 0)
  found = startplan_macho_section(fd, kind, name, out, max, size, copies, ncopies);
 close(fd);
 return found;
}

/* The kinds of entry of gdb's .debug_gdb_scripts section (gdb manual,
   "The .debug_gdb_scripts section"): the first byte of each, followed by
   one NUL-ended string.  A file entry's string is a name gdb looks for in
   its working folder; a text entry's string is the script itself, its
   first line the script's name (measured on gdb 18.1). */
#define STARTPLAN_SCRIPT_PYTHON_FILE 1
#define STARTPLAN_SCRIPT_SCHEME_FILE 3
#define STARTPLAN_SCRIPT_PYTHON_TEXT 4
#define STARTPLAN_SCRIPT_SCHEME_TEXT 6

/**
 * startplan_script_is_file - Does this kind of entry name a file?
 */
static int startplan_script_is_file(int kind)
{
 return kind == STARTPLAN_SCRIPT_PYTHON_FILE || kind == STARTPLAN_SCRIPT_SCHEME_FILE;
}

/**
 * startplan_script_is_text - Does this kind of entry hold the script?
 */
static int startplan_script_is_text(int kind)
{
 return kind == STARTPLAN_SCRIPT_PYTHON_TEXT || kind == STARTPLAN_SCRIPT_SCHEME_TEXT;
}

/**
 * startplan_embedded_put - Add text to what the box shows of a program's
 * own scripts, ending its last line.
 * @s: the path; @text/@n: the text.
 *
 * When it does not all fit in what the box can show, the path is marked
 * too long, so Run it is not offered.
 */
static void startplan_embedded_put(WpeStartPath *s, const char *text, size_t n)
{
 size_t have = strlen(s->content);

 if (have + n + 1 > WPE_STARTPLAN_READS_MAX)
 {
  s->too_long = 1;
  return;
 }
 memcpy(s->content + have, text, n);
 have += n;
 if (n == 0 || text[n - 1] != '\n')
  s->content[have++] = '\n';
 s->content[have] = '\0';
}

/**
 * startplan_embedded_put_reason - Add the system's reason a script file could
 * not be read to what the box shows, in parentheses on a line of its own.
 * @s: the path; @err: the errno of the refusal.
 *
 * A script that is not there says "(not found)" and costs nothing; any other
 * refusal (a script closed to reading) says its reason and keeps Run it
 * withheld, since a script nobody could read is never run unseen.
 */
static void startplan_embedded_put_reason(WpeStartPath *s, int err)
{
 char note[WPE_PATH_MSG_MAX];

 WPE_FMT_SHOWN(note, "(%s)", wpe_path_refused_reason(err));
 startplan_embedded_put(s, note, strlen(note));
 if (err != ENOENT)
  s->refused = err;
}

/** What the box shows of a program whose scripts could not be looked for. */
#define STARTPLAN_PROGRAM_UNREAD "(the program could not be read whole, so what it carries is unknown)"

/**
 * startplan_embedded_unread - Say that a program could not be read whole.
 * @s: the path, its content allocated and empty.
 *
 * Not the same as a program that carries no scripts: it may carry some in the
 * part nobody could read.  The path is listed with that sentence, so the
 * plan asks and Run it is withheld, since a script nobody saw is never run.
 */
static void startplan_embedded_unread(WpeStartPath *s)
{
 startplan_embedded_put(s, STARTPLAN_PROGRAM_UNREAD, strlen(STARTPLAN_PROGRAM_UNREAD));
 s->refused = EIO;
}

/* Content hashed into a file's stamp when it is no longer than this. */
#define STARTPLAN_STAMP_HASH_MAX 65536
#define STARTPLAN_GDB_SCRIPTS_SECTION ".debug_gdb_scripts"

/**
 * startplan_hex - The bytes as hexadecimal text, malloc'd.
 * @bytes/@n: what to write.
 * Return: the text, or NULL out of memory.
 */
static char *startplan_hex(const unsigned char *bytes, size_t n)
{
 static const char digits[] = "0123456789abcdef";
 char *out = malloc(2 * n + 1);
 size_t i;

 if (!out)
  return NULL;
 for (i = 0; i < n; i++)
 {
  out[2 * i] = digits[bytes[i] >> 4];
  out[2 * i + 1] = digits[bytes[i] & 15];
 }
 out[2 * n] = '\0';
 return out;
}

/**
 * startplan_stamp - What a file is now, by its text itself: a script's text,
 * or the section a program carries, never a time and never a digest, so a
 * stamp holds the file to what was shown.
 * @path: the file.
 *
 * A time that changed with the same text is no change.  A text or a section
 * longer than what is kept is STARTPLAN_STAMP_TOO_LONG, which never equals
 * what was shown, so it is refused and not compared by its first part.
 * Return: the stamp (malloc'd), or NULL out of memory.
 */
static char *startplan_stamp(const char *path)
{
 char *body, *stamp;
 unsigned char raw[WPE_STARTPLAN_READS_MAX];
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(STARTPLAN_STARTUP_WHAT, (size_t)STARTPLAN_STAMP_HASH_MAX);
 WpeReadOutcome o;
 size_t got = 0, size = 0;
 int found;

 if (access(path, F_OK) != 0)
  return startplan_dup(STARTPLAN_STAMP_ABSENT);
 found = wpe_startplan_program_section(path, STARTPLAN_GDB_SCRIPTS_SECTION, raw, sizeof raw, &size);
 if (found == WPE_STARTPLAN_SECTION_UNREAD)
  return startplan_dup(STARTPLAN_STAMP_TOO_LONG);
 if (found == WPE_STARTPLAN_SECTION_FOUND)
 {
  if (size > sizeof raw)
   return startplan_dup(STARTPLAN_STAMP_TOO_LONG);
  return startplan_hex(raw, size);
 }
 body = wpe_read_text(path, &ask, &got, &o);
 if (!body)
  return startplan_dup(STARTPLAN_STAMP_TOO_LONG);
 if (!startplan_read_whole(body, (ssize_t)got, o.size))
 {
  free(body);
  return startplan_dup(STARTPLAN_STAMP_TOO_LONG);
 }
 stamp = startplan_hex((const unsigned char *)body, got);
 free(body);
 return stamp;
}

/**
 * startplan_admit_add - Note a path gdb will check against its safe-path for
 * the scripts a program carries.
 * @s: the path; @what: the path to admit.
 *
 * Kept once.  A path that cannot be kept is left out: Run it then has one
 * script fewer to admit, and gdb refuses that script with its own warning.
 */
static void startplan_admit_add(WpeStartPath *s, const char *what)
{
 char **grown, **grown_stamp;
 int i;

 for (i = 0; i < s->nadmit; i++)
  if (strcmp(s->admit[i], what) == 0)
   return;
 grown = realloc(s->admit, (size_t)(s->nadmit + 1) * sizeof *grown);
 if (grown)
  s->admit = grown;
 grown_stamp = realloc(s->admit_stamp, (size_t)(s->nadmit + 1) * sizeof *grown_stamp);
 if (grown_stamp)
  s->admit_stamp = grown_stamp;
 if (!grown || !grown_stamp || !(s->admit[s->nadmit] = startplan_dup(what)) ||
     !(s->admit_stamp[s->nadmit] = startplan_stamp(what)))
 {
  s->refused = ENOMEM;     /* a script that is there is never taken for absent */
  return;
 }
 s->nadmit++;
}

/**
 * startplan_embedded_file - Add the text of the script file an entry names.
 * @s: the path; @cwd: the folder gdb runs in; @name: the file's name.
 *
 * gdb looks for a relative name in its working folder, so that is where the
 * file is read; an absolute name is read where it lies.  A file that is not
 * there is not run, and the box says so.
 */
static void startplan_embedded_file(WpeStartPath *s, const char *cwd, const char *name)
{
 char full[WPE_STARTPLAN_PATH_MAX];
 WpeStartPath file;
 char real[WPE_PATH_SIZE];
 int how;

 if (name[0] == STARTPLAN_SEP)
  how = WPE_FMT_WHOLE(full, "%s", name);
 else
  how = WPE_FMT_WHOLE(full, "%s%c%s", cwd, STARTPLAN_SEP, name);
 if (how != WPE_FMT_OK)
 {
  s->too_long = 1;
  return;
 }
 memset(&file, 0, sizeof file);
 if (access(full, F_OK) != 0)
 {
  startplan_embedded_put_reason(s, errno);
  return;
 }
 if (realpath(full, real))
  startplan_admit_add(s, real);
 startplan_read_startup(&file, full);
 if (file.too_long)
  s->too_long = 1;
 if (file.refused)
  startplan_embedded_put_reason(s, file.refused);
 if (file.content && !file.refused)
  startplan_embedded_put(s, file.content, strlen(file.content));
 free(file.content);
}

/**
 * startplan_embedded_entry - Add one entry of the section to what the box shows.
 * @s: the path; @cwd: gdb's working folder; @raw/@n: the section; @at: where
 * the entry starts.
 * Return: where the next one starts, or @n when the rest cannot be read
 * (the path is then marked too long).
 */
static size_t startplan_embedded_entry(WpeStartPath *s, const char *cwd, const char *program,
                                       const unsigned char *raw, size_t n, size_t at)
{
 int kind = raw[at++];
 const char *text = (const char *)raw + at;
 const unsigned char *end = memchr(raw + at, '\0', n - at);
 size_t len;

 if (!end || (!startplan_script_is_file(kind) && !startplan_script_is_text(kind)))
 {
  s->too_long = 1;
  return n;
 }
 len = (size_t)(end - raw) - at;
 startplan_embedded_put(s, text, len);
 if (startplan_script_is_file(kind))
  startplan_embedded_file(s, cwd, text);
 else
  startplan_admit_add(s, program);
 return at + len + 1;
}

/**
 * startplan_embedded_text - What the box shows of the scripts inside a program.
 * @s: the path, its content allocated and empty; @cwd: gdb's working folder;
 * @program: the program's real path, which gdb checks for a text entry;
 * @raw/@n: the section as it is in the file.
 *
 * A file entry is its name, then the file's lines; a text entry is the
 * script itself, whose first line is its name.  Every entry gdb would run
 * is shown, so a text entry cannot hide a file entry behind it.
 */
static void startplan_embedded_text(WpeStartPath *s, const char *cwd, const char *program,
                                    const unsigned char *raw, size_t n)
{
 size_t at = 0;

 while (at < n && !s->too_long)
  at = startplan_embedded_entry(s, cwd, program, raw, n, at);
}

/* The processors a universal file's slices are named for (<mach/machine.h>:
   a base type, with 0x01000000 for 64-bit pointers and 0x02000000 for the
   32-bit pointers of 64-bit registers). */
#define STARTPLAN_CPU_ARCH_MASK  0x03000000L
#define STARTPLAN_CPU_BASE_MASK  0x00ffffffL
#define STARTPLAN_CPU_X86        7L
#define STARTPLAN_CPU_ARM        12L
#define STARTPLAN_CPU_POWERPC    18L
#define STARTPLAN_CPU_ABI64      0x01000000L
#define STARTPLAN_CPU_ABI64_32   0x02000000L

/**
 * startplan_cpu_name - What the user calls the processor of a slice.
 * @cpu: the cputype of its header; @name/@size: receive the name.
 */
static void startplan_cpu_name(long cpu, char *name, size_t size)
{
 long base = cpu & STARTPLAN_CPU_BASE_MASK, abi = cpu & STARTPLAN_CPU_ARCH_MASK;
 const char *text = NULL;

 if (base == STARTPLAN_CPU_X86 && abi == 0)
  text = "i386";
 else if (base == STARTPLAN_CPU_X86 && abi == STARTPLAN_CPU_ABI64)
  text = "x86_64";
 else if (base == STARTPLAN_CPU_ARM && abi == 0)
  text = "arm";
 else if (base == STARTPLAN_CPU_ARM && abi == STARTPLAN_CPU_ABI64)
  text = "arm64";
 else if (base == STARTPLAN_CPU_ARM && abi == STARTPLAN_CPU_ABI64_32)
  text = "arm64_32";
 else if (base == STARTPLAN_CPU_POWERPC && abi == 0)
  text = "ppc";
 else if (base == STARTPLAN_CPU_POWERPC && abi == STARTPLAN_CPU_ABI64)
  text = "ppc64";
 if (text)
  (void)wpe_fmt_shown(name, size, "%s", text);
 else
  (void)wpe_fmt_shown(name, size, "cputype 0x%lx", (unsigned long)cpu);
}

/**
 * startplan_same_cpus - Are two copies in the images of the same processors?
 */
static int startplan_same_cpus(const WpeStartplanCopy *a, const WpeStartplanCopy *b)
{
 int i;

 if (a->ncpus != b->ncpus)
  return 0;
 for (i = 0; i < a->ncpus; i++)
  if (a->cpus[i] != b->cpus[i])
   return 0;
 return 1;
}

/**
 * startplan_cpus_heading - The line that names every processor a copy is for.
 * @c: the copy; @head/@size: receive "(for x86_64, arm64)".
 *
 * A script that two processors share is named for both, so the user of
 * either sees it is his.  A line longer than the room is cut as the box
 * cuts every sentence it shows.
 */
static void startplan_cpus_heading(const WpeStartplanCopy *c, char *head, size_t size)
{
 char name[WPE_PATH_MSG_MAX];
 size_t at;
 int i;

 (void)wpe_fmt_shown(head, size, "(for ");
 for (i = 0; i < c->ncpus; i++)
 {
  startplan_cpu_name(c->cpus[i], name, sizeof name);
  at = strlen(head);
  if (i > 0)
  {
   (void)wpe_fmt_shown(head + at, size - at, ", ");
   at = strlen(head);
  }
  (void)wpe_fmt_shown(head + at, size - at, "%s", name);
 }
 at = strlen(head);
 (void)wpe_fmt_shown(head + at, size - at, ")");
}

/**
 * startplan_embedded_copies - What the box shows of the scripts a program
 * carries, copy by copy.
 * @s/@cwd/@program: as startplan_embedded_text; @raw: the bytes of every
 * copy; @copies/@n: where each lies and which processor it is for.
 *
 * Each copy is read as entries of its own.  When the copies differ the box
 * names the processor each is for, so the user knows which one the debugger
 * runs on his machine.
 */
static void startplan_embedded_copies(WpeStartPath *s, const char *cwd, const char *program,
                                      const unsigned char *raw, const WpeStartplanCopy *copies, int n)
{
 char head[WPE_PATH_MSG_MAX];
 int i, named = 0;

 for (i = 1; i < n; i++)
  if (!startplan_same_cpus(&copies[i], &copies[0]))
   named = 1;
 for (i = 0; i < n && !s->too_long; i++)
 {
  if (named)
  {
   startplan_cpus_heading(&copies[i], head, sizeof head);
   startplan_embedded_put(s, head, strlen(head));
  }
  startplan_embedded_text(s, cwd, program, raw + copies[i].at, copies[i].len);
 }
}

/**
 * startplan_embedded_dead - Would none of a program's embedded scripts load?
 * @s: the path, its entries read.
 *
 * A text entry runs and a file that is there runs: each leaves a path to
 * admit.  A section whose every file is absent runs nothing, so it is not
 * listed and asks nothing, which keeps an ordinary Rust program's start
 * without a question.  What cannot be read whole or is closed to reading is
 * kept, since it is never run unseen.
 * Return: 1 when nothing of it would load.
 */
static int startplan_embedded_dead(const WpeStartPath *s)
{
 return s->nadmit == 0 && !s->refused && !s->too_long;
}

/**
 * startplan_path_pop - Forget the plan's last path, which was only a trial.
 * @p: the plan.
 */
static void startplan_path_pop(WpeStartPlan *p)
{
 WpeStartPath *s = &p->path[p->npath - 1];
 int a;

 free(s->path);
 free(s->root);
 free(s->source);
 free(s->content);
 for (a = 0; a < s->nadmit; a++)
 {
  free(s->admit[a]);
  free(s->admit_stamp[a]);
 }
 free(s->admit);
 free(s->admit_stamp);
 p->npath--;
}

/**
 * startplan_add_embedded_startup - List the scripts gdb finds inside the
 * program, when it has a .debug_gdb_scripts section.
 * @p: the plan; @row: the table's row; @program: the program as the tool
 * gets it, or NULL.
 *
 * The program is read as a file, never run.  With no such section, or no
 * program, nothing is listed and "Use mine" adds no switch for it.
 * Return: 1 when the section was found and listed, 0 when not, -1 out of memory.
 */
static int startplan_add_embedded_startup(WpeStartPlan *p, const startplan_startup_file *row,
                                          const char *program)
{
 char full[WPE_STARTPLAN_PATH_MAX], given[WPE_STARTPLAN_PATH_MAX], shown[WPE_STARTPLAN_PATH_MAX];
 char real[WPE_PATH_SIZE];
 unsigned char raw[WPE_STARTPLAN_READS_MAX];
 WpeStartPath *s;
 WpeStartplanCopy copies[WPE_STARTPLAN_COPIES_MAX];
 size_t size = 0;
 int found, ncopies = 0;

 if (!program || !*program)
  return 0;
 if (startplan_program_paths(p, program, "", full, given, sizeof given) < 0)
  return 0;
 found = wpe_startplan_program_copies(full, row->file, raw, sizeof raw, &size, copies, &ncopies);
 if (found == WPE_STARTPLAN_SECTION_NONE)
  return 0;
 if (WPE_FMT_WHOLE(shown, "%s (%s)", given, row->file) != WPE_FMT_OK)
  return 0;
 if (wpe_startplan_path(p, shown, WPE_PATH_READS, WPE_FROM_FOLDER, row->file, startplan_base(p)) < 0)
  return -1;
 s = &p->path[p->npath - 1];
 s->note = startplan_note_of(p, row);
 s->embedded = 1;
 if (!realpath(full, real))
  snprintf(real, sizeof real, "%s", full);
 s->length = (long)size;
 if (!(s->content = calloc(1, WPE_STARTPLAN_READS_MAX + 1)))
 {
  s->too_long = 1;
  return 1;
 }
 if (found == WPE_STARTPLAN_SECTION_UNREAD)
  startplan_embedded_unread(s);
 else if (size > sizeof raw)
  s->too_long = 1;
 else
  startplan_embedded_copies(s, startplan_base(p), real, raw, copies, ncopies);
 if (startplan_embedded_dead(s))
 {
  startplan_path_pop(p);
  return 0;
 }
 startplan_trace("startplan reads %s %ld", shown, s->length);
 return 1;
}

/**
 * wpe_startplan_tool_reads - Rule 7: list what the tool runs from its folder.
 * @p: the plan, its working folder set; @tool: "gdb", "pdb", "jdb", "lldb",
 * "dbx", "xdb".
 *
 * As wpe_startplan_tool_reads_of with no program known.
 * Return: the number of files listed, or -1 out of memory.
 */
int wpe_startplan_tool_reads(WpeStartPlan *p, const char *tool)
{
 return wpe_startplan_tool_reads_of(p, tool, NULL);
}

/**
 * wpe_startplan_tool_reads_of - Rule 7: list what the tool runs from its
 * folder and from beside the program it is started on.
 * @p: the plan, its working folder set; @tool: "gdb", "pdb", "jdb", "lldb",
 * "dbx", "xdb"; @program: the program as the tool gets it, or NULL.
 *
 * Each start-up file of the tool the working folder holds, and each script
 * named after the program that lies beside it (gdb's <program>-gdb.py),
 * becomes a path the tool reads, with its text: the plan then asks, the
 * box shows the file's lines, and a changed file asks again.  A file that
 * is the user's own (the folder is his home) is not listed.
 * Return: the number of files listed, or -1 out of memory.
 */
int wpe_startplan_tool_reads_of(WpeStartPlan *p, const char *tool, const char *program)
{
 const startplan_startup_file *row;
 int found = 0, before = 0, had, rc;

 if (!p || !tool || !startplan_base(p))
  return 0;
 for (row = startplan_startup_files; row->tool; row++)
 {
  if (!row->enabled || strcmp(row->tool, tool) != 0)
   continue;
  if (row->alternative && before)
   continue;
  had = p->npath;
  if (row->of_program == STARTPLAN_INSIDE)
   rc = startplan_add_embedded_startup(p, row, program);
  else if (row->of_program == STARTPLAN_BESIDE)
   rc = startplan_add_program_startup(p, row, program);
  else
   rc = startplan_add_startup(p, row);
  if (rc < 0)
   return -1;
  before = rc;
  if (p->npath > had)
   found++;
 }
 return found;
}

/**
 * wpe_startplan_tool_reads_known - Does the table know what this tool runs?
 * @tool: the tool's name.
 * Return: 1 when one of its rows is on.
 */
int wpe_startplan_tool_reads_known(const char *tool)
{
 const startplan_startup_file *row;

 for (row = startplan_startup_files; tool && row->tool; row++)
  if (row->enabled && strcmp(row->tool, tool) == 0)
   return 1;
 return 0;
}

/* ---- A debugger starts apart from the program's folder ----------------
 *
 * A debugger the editor starts runs nothing from the program's folder before
 * the editor's first word.  Its process starts in a folder of the editor's own
 * that is empty, so the init file of the working folder that every debugger
 * reads finds nothing; the program's folder is given to it afterwards by the
 * editor's own command, and where the debugger loads scripts by the objfile
 * the editor pins the debugger's own trust setting to its default before any
 * objfile is loaded.  What the folder holds is listed with its text, and
 * Run it loads exactly those files by the editor's own command.
 *
 * The rows below are data, one per debugger.  A row marked apart starts in
 * the empty folder; the others keep today's start, each with its reason.
 */

/* The folder the owner makes for one debug start. */
#define STARTPLAN_DEBUG_DIR_NAME   "xwpe_debug_XXXXXX"

/* One line the editor writes for a start, and where it goes. */
#define STARTPLAN_LK_INPUT  0   /* a line to the debugger's input                       */
#define STARTPLAN_LK_WORD   1   /* a word of the debugger's command line                */
#define STARTPLAN_LK_INIT   2   /* an adapter's launch init command                     */
#define STARTPLAN_LK_CWD    3   /* the folder an adapter's launch request names         */
#define STARTPLAN_LINES_MAX 40      /* the 16 entries of the user's safe-path among them */

/* A line the editor writes must hold a path of the longest form its encoder
   writes it in, and a start-up file's line must fit a command whole.  Each
   check is a typedef of a negative size when it is false, so a change to the
   request engine's numbers, or to the encoder's width, stops the build. */
typedef char startplan_command_holds_a_path[
 (E_D_REQ_CMD_MAX >= WPE_STARTPLAN_PATH_MAX * WPE_STARTPLAN_PYTHON_ESCAPE + 64) ? 1 : -1];
typedef char startplan_escape_is_the_encoders[
 (E_D_REQ_PATH_ESCAPE_MAX >= WPE_STARTPLAN_PYTHON_ESCAPE) ? 1 : -1];
typedef char startplan_file_line_fits_a_command[
 (WPE_STARTPLAN_READS_MAX < E_D_REQ_CMD_MAX) ? 1 : -1];

/* How a row's lines reach its debugger. */
#define STARTPLAN_CHAN_NONE   0
#define STARTPLAN_CHAN_INPUT  1   /* gdb's console or MI, pdb, jdb: the input          */
#define STARTPLAN_CHAN_WORD   2   /* gdb speaking DAP: -iex and -ix words              */
#define STARTPLAN_CHAN_LAUNCH 3   /* lldb-dap: initCommands and the launch cwd         */

/* How a row gives the program's folder, and how it loads one accepted file. */
#define STARTPLAN_MOVE_NONE      0
#define STARTPLAN_MOVE_GDB       1   /* cd                                             */
#define STARTPLAN_MOVE_MI        2   /* -environment-cd                                */
#define STARTPLAN_MOVE_GDB_DAP   3   /* -iex "cd ..." and the launch cwd               */
#define STARTPLAN_MOVE_LLDB_DAP  4   /* the launch cwd only: lldb never leaves its folder */
#define STARTPLAN_MOVE_PDB       5   /* os.chdir as pdb's first input                  */

#define STARTPLAN_LOAD_NONE      0
#define STARTPLAN_LOAD_GDB       1   /* add-auto-load-safe-path, source, then file     */
#define STARTPLAN_LOAD_MI        2   /* the same through -interpreter-exec console     */
#define STARTPLAN_LOAD_GDB_DAP   3   /* -iex add-auto-load-safe-path, -ix              */
#define STARTPLAN_LOAD_LLDB_DAP  4   /* command source in initCommands                 */
#define STARTPLAN_LOAD_PDB       5   /* the .pdbrc's lines, one by one                 */
#define STARTPLAN_LOAD_JDB       6   /* read                                           */

/* gdb 18's symbols in front of an error and a warning: emptied by these two
   lines (no argument), so a refusal reads as gdb's words. */
#define STARTPLAN_GDB_STYLE_ERROR   "set style error-prefix"
#define STARTPLAN_GDB_STYLE_WARNING "set style warning-prefix"

/* gdb's own default for where it may auto-load from; the folder is not in it. */
#define STARTPLAN_GDB_SAFE_PATH     "auto-load safe-path $debugdir:$datadir/auto-load"
#define STARTPLAN_GDB_PIN           "set " STARTPLAN_GDB_SAFE_PATH
#define STARTPLAN_MI_PIN            "-gdb-set " STARTPLAN_GDB_SAFE_PATH
#define STARTPLAN_LLDB_PIN          "settings set target.load-script-from-symbol-file false"

/** wpe_startplan_is_gdb_pin - See we_startplan.h. */
int wpe_startplan_is_gdb_pin(const char *line)
{
 return line && (strcmp(line, STARTPLAN_GDB_PIN) == 0 || strcmp(line, STARTPLAN_MI_PIN) == 0);
}
/* gdb's history file, and the two commands of the history rule. */
#define STARTPLAN_GDB_HISTORY_NAME  ".gdb_history"
#define STARTPLAN_GDB_HISTORY_FIX_FMT "set history filename %s"
#define STARTPLAN_HISTORY_ASK       "show history filename"
#define STARTPLAN_MI_HISTORY_ASK    "-gdb-show history filename"
#define STARTPLAN_MI_CONSOLE        "-interpreter-exec console "
#define STARTPLAN_IEX               "-iex"
#define STARTPLAN_IX                "-ix"

/* With no terminal gdb reads what the program writes itself, as strict text:
   one byte that is not UTF-8 ends its reader for good, and the program blocks
   on a full pipe.  This gives the reader a stream that replaces such a byte,
   and an empty line so that a read already waiting moves to it.  A gdb built
   another way is left as it is.

   The first stream is kept on the server object, not on the module: the two
   share one buffer, whose lock the waiting reader holds for good.  Python
   empties the modules as it shuts down, and a stream freed there closes that
   buffer, cannot take the lock and aborts gdb.  The server object is held by
   the reader's own thread and is never freed. */
#define STARTPLAN_GDB_READ_ANY_BYTE \
 "python import io, os, gdb.dap as d; s = d.server; " \
 "hasattr(s, '_child_stream') and (setattr(s, 'wpe_strict', s._child_stream), " \
 "setattr(s, '_child_stream', io.TextIOWrapper(s.wpe_strict.buffer, " \
 "encoding=s.wpe_strict.encoding, errors='replace')), os.write(1, b'\\n'))"
/* gdb's words about the child processes it lets go, and about threads that
   come and go, are not the program's. */
#define STARTPLAN_GDB_QUIET_CHILDREN "set print inferior-events off"
#define STARTPLAN_GDB_QUIET_THREADS  "set print thread-events off"
#define STARTPLAN_GDB_FIRST         WPE_PLATFORM_GDB_FIRST

/**
 * wpe_startplan_gdb_program - The program that is gdb on this system.
 *
 * What the user gets: where the system's newer gdb goes by another name (OpenBSD: base gdb is 6.3
 * and the package installs egdb) every start of gdb takes that one when it is there, as the user
 * who installed it means; else gdb.
 * Return: the name.
 */
char *wpe_startplan_gdb_program(void)
{
 static char first[] = STARTPLAN_GDB_FIRST;
 static char plain[] = STARTPLAN_GDB;
 char found[WPE_PATH_SIZE];

 if (first[0] && wpe_path_search(first, found, sizeof found) == 0)
  return first;
 return plain;
}

/** wpe_startplan_program_is_gdb - Is @program one of the names gdb goes by here? */
int wpe_startplan_program_is_gdb(const char *program)
{
 static const char first[] = STARTPLAN_GDB_FIRST;

 return strcmp(program, STARTPLAN_GDB) == 0 || (first[0] && strcmp(program, first) == 0);
}

char *wpe_startplan_gdb_dap_argv[] =
{ STARTPLAN_GDB, "--interpreter=dap", STARTPLAN_IEX, STARTPLAN_GDB_READ_ANY_BYTE,
  STARTPLAN_IEX, STARTPLAN_GDB_QUIET_CHILDREN,
  STARTPLAN_IEX, STARTPLAN_GDB_QUIET_THREADS, NULL };

/** wpe_startplan_gdb_dap_name - Put this system's gdb at the head of the adapter's words. */
void wpe_startplan_gdb_dap_name(void)
{
 wpe_startplan_gdb_dap_argv[0] = wpe_startplan_gdb_program();
}
#define STARTPLAN_GDBINIT           ".gdbinit"
#define STARTPLAN_LLDBINIT          ".lldbinit"
#define STARTPLAN_PDBRC_COMMENT     '#'
/* What add-auto-load-safe-path reads as a list separator, a variable or a
   wildcard: a path holding one cannot be admitted alone. */
#define STARTPLAN_SAFE_PATH_REFUSED ":$*?["
/* pdb cuts an input line at ";;" into two commands. */
#define STARTPLAN_PDB_SEPARATOR     ';'
/* pdb's move: a statement that binds no name in the program's module. */
#define STARTPLAN_PDB_CHDIR_FMT     "!__import__('os').chdir(%s)"
/* The .pdbrc line that defines an alias, and what cuts a line into commands. */
#define STARTPLAN_PDB_ALIAS        "alias"
#define STARTPLAN_PDB_SPLIT         ";;"

struct startplan_row {
 const char *key;            /* e_d_type_names[]: "gdb", "pdb", "jdb", ..., or "dap"   */
 const char *variant;        /* "" or "mi" for gdb; the adapter's program for "dap"    */
 int apart;                  /* 1: the debugger starts in the empty folder (shipped)   */
 int designed;               /* what the design says once every pass has run           */
 const char *reason;         /* why it does not start apart (when apart is 0)          */
 int channel;                /* STARTPLAN_CHAN_*                                       */
 const char *pin;            /* the line that pins the debugger's trust, or NULL       */
 int move;                   /* STARTPLAN_MOVE_*                                       */
 int load;                   /* STARTPLAN_LOAD_*                                       */
};
typedef struct startplan_row startplan_row;

static const startplan_row startplan_debugger_rows[] = {
 { "gdb",  "",         1, 1, "", STARTPLAN_CHAN_INPUT,
   STARTPLAN_GDB_PIN, STARTPLAN_MOVE_GDB, STARTPLAN_LOAD_GDB },
 { "gdb",  "mi",       1, 1, "", STARTPLAN_CHAN_INPUT,
   STARTPLAN_MI_PIN, STARTPLAN_MOVE_MI, STARTPLAN_LOAD_MI },
 { "sdb",  "",         0, 0, "no cd", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { "dbx",  "",         0, 0, "unmeasured", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { "xdb",  "",         0, 0, "unmeasured", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { "jdb",  "",         1, 1, "", STARTPLAN_CHAN_INPUT,
   NULL, STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_JDB },
 { "pdb",  "",         1, 1, "", STARTPLAN_CHAN_INPUT,
   NULL, STARTPLAN_MOVE_PDB, STARTPLAN_LOAD_PDB },
 { "a68g", "",         0, 0, "is the program", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { "dap",  "gdb",      0, 1, "not yet moved to its own folder", STARTPLAN_CHAN_WORD,
   STARTPLAN_GDB_PIN, STARTPLAN_MOVE_GDB_DAP, STARTPLAN_LOAD_GDB_DAP },
 { "dap",  "lldb-dap", 0, 1, "not yet moved to its own folder", STARTPLAN_CHAN_LAUNCH,
   STARTPLAN_LLDB_PIN, STARTPLAN_MOVE_LLDB_DAP, STARTPLAN_LOAD_LLDB_DAP },
 { "dap",  "dlv",      0, 0, "builds the folder", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { "dap",  "scala-cli", 0, 0, "build server, honest rule", STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE },
 { NULL,   NULL,       0, 0, NULL, STARTPLAN_CHAN_NONE, NULL,
   STARTPLAN_MOVE_NONE, STARTPLAN_LOAD_NONE }
};

/* The folders the owner made and has not removed.  It grows: a folder the
   debugger wrote into (a log the user's own init file keeps by a relative
   name) cannot be removed when its session ends and stays here until the
   editor ends; a later start still gets a folder of its own, up to
   WPE_STARTPLAN_WORDS_MAX such folders in one editor run. */
static char **startplan_debug_dirs;
static int startplan_debug_ndirs;
static char *startplan_debug_base;
static int startplan_designed;

/**
 * wpe_startplan_rows_designed - Make every row start as the design says.
 * @on: 1 for the designed rows, 0 for the shipped ones.
 *
 * For the unit test and for the pass that measures a debugger before its row
 * is switched on: the editor never calls it, so no debugger starts apart
 * until its row says so.
 */
void wpe_startplan_rows_designed(int on)
{
 startplan_designed = on;
}

/**
 * wpe_startplan_row_info - Read one row of the table.
 * @index: 0 for the first; @variant/@apart/@designed/@reason: receive its
 * fields (each may be NULL).
 * Return: the row's key, or NULL past the last row.
 */
const char *wpe_startplan_row_info(int index, const char **variant, int *apart, int *designed,
                                   const char **reason)
{
 const startplan_row *row = &startplan_debugger_rows[0];
 int i;

 for (i = 0; i < index; i++)
 {
  if (!row->key)
   return NULL;
  row++;
 }
 if (!row->key)
  return NULL;
 if (variant)
  *variant = row->variant;
 if (apart)
  *apart = row->apart;
 if (designed)
  *designed = row->designed;
 if (reason)
  *reason = row->reason;
 return row->key;
}

/**
 * startplan_row_apart - Does this row start its debugger apart now?
 * Return: 1 when it does.
 */
static int startplan_row_apart(const startplan_row *row)
{
 if (startplan_designed)
  return row->designed;
 return row->apart;
}

/**
 * startplan_row_find - The row of a debugger.
 * @key: "gdb", "pdb", ..., "dap"; @variant: "", "mi", or the adapter's
 * program; NULL means "".
 * Return: the row, or NULL when the table does not know it.
 */
static const startplan_row *startplan_row_find(const char *key, const char *variant)
{
 const startplan_row *row;

 if (!variant)
  variant = "";
 for (row = startplan_debugger_rows; row->key; row++)
  if (strcmp(row->key, key) == 0 && strcmp(row->variant, variant) == 0)
   return row;
 return NULL;
}

/**
 * startplan_row_of - The row a plan was made for.
 * @p: the plan.
 *
 * The row contain() chose, else the one the plan's kind and name name; NULL
 * for a plan of any other kind or a name the table does not know.
 */
static const startplan_row *startplan_row_of(const WpeStartPlan *p)
{
 if (p->row)
  return p->row;
 if (p->kind == WPE_START_DEBUGGER)
  return startplan_row_find(p->name, "");
 if (p->kind == WPE_START_DEBUG_ADAPTER)
 {
  if (strcmp(p->name, "lldb") == 0)
   return startplan_row_find("dap", "lldb-dap");
  return startplan_row_find("dap", p->name);
 }
 return NULL;
}

/**
 * wpe_startplan_debug_base_set - Where the debug folders are made.
 * @base: the editor's own temporary folder, or NULL for the places owner's
 * temporary base ($TMPDIR when it is usable, else /tmp).
 */
void wpe_startplan_debug_base_set(const char *base)
{
 free(startplan_debug_base);
 startplan_debug_base = startplan_dup(base);
}

/**
 * startplan_debug_base - The folder a debug folder is made in.
 * @base: what the caller named, or NULL.
 * Return: the folder; without a name, the temporary folder's place (the
 * places owner's rule for $TMPDIR); NULL when that does not fit.
 */
static const char *startplan_debug_base_of(const char *base)
{
 static char tmp[WPE_PATH_SIZE];

 if (base && *base)
  return base;
 if (startplan_debug_base)
  return startplan_debug_base;
 if (wpe_tmp_base(tmp, sizeof tmp) < 0)
  return NULL;
 return tmp;
}

/**
 * startplan_debug_dir_keep - Remember a folder the owner made, in a free
 * slot or a new one.
 * Return: 0, or -1 out of memory.
 */
static int startplan_debug_dir_keep(const char *dir)
{
 int i;

 for (i = 0; i < startplan_debug_ndirs; i++)
  if (!startplan_debug_dirs[i])
  {
   startplan_debug_dirs[i] = startplan_dup(dir);
   return startplan_debug_dirs[i] ? 0 : -1;
  }
 if (startplan_grow((void **)&startplan_debug_dirs, startplan_debug_ndirs,
                    sizeof *startplan_debug_dirs) < 0)
  return -1;
 startplan_debug_dirs[startplan_debug_ndirs] = startplan_dup(dir);
 if (!startplan_debug_dirs[startplan_debug_ndirs])
  return -1;
 startplan_debug_ndirs++;
 return 0;
}

/** startplan_is_debug_dir - Is this a folder the owner made and not yet ended? */
static int startplan_is_debug_dir(const char *dir)
{
 int i;

 for (i = 0; dir && i < startplan_debug_ndirs; i++)
  if (startplan_debug_dirs[i] && strcmp(startplan_debug_dirs[i], dir) == 0)
   return 1;
 return 0;
}

/**
 * wpe_startplan_debug_dir_new - Make the empty folder one debug start runs in.
 * @base: the editor's temporary folder (the C tests pass their own), or NULL.
 *
 * A fresh folder per start, mode 0700, empty: a debugger that reads an init
 * file from its working folder finds nothing there.  Its path is resolved,
 * and the owner remembers it, so a plan can be judged to run in a folder the
 * owner made.
 * Return: the folder's resolved path (free it), or NULL.
 */
char *wpe_startplan_debug_dir_new(const char *base)
{
 char tmpl[WPE_STARTPLAN_PATH_MAX], real[WPE_PATH_SIZE];
 const char *where = startplan_debug_base_of(base);

 if (where == NULL)
  return NULL;
 if (WPE_FMT_WHOLE(tmpl, "%s%c%s", where, STARTPLAN_SEP,
                    STARTPLAN_DEBUG_DIR_NAME) != WPE_FMT_OK)
  return NULL;
 if (!mkdtemp(tmpl))
  return NULL;
 if (!realpath(tmpl, real) || startplan_debug_dir_keep(real) < 0)
 {
  rmdir(tmpl);
  return NULL;
 }
 return startplan_dup(real);
}

/**
 * wpe_startplan_debug_dir_end - Remove the folder of a debug start, by its
 * exact path, when the session ends.
 * @dir: what wpe_startplan_debug_dir_new returned.
 * Return: 0 when removed, -1 when it is not one the owner made or is not empty.
 */
int wpe_startplan_debug_dir_end(const char *dir)
{
 int i;

 for (i = 0; dir && i < startplan_debug_ndirs; i++)
  if (startplan_debug_dirs[i] && strcmp(startplan_debug_dirs[i], dir) == 0)
  {
   if (rmdir(dir) != 0)
    return -1;
   free(startplan_debug_dirs[i]);
   startplan_debug_dirs[i] = NULL;
   return 0;
  }
 return -1;
}

/**
 * startplan_path_ok - May this path go into a command the editor writes?
 * @path: a resolved path; @trailing_blank_ok: 1 when a blank at its end is
 * kept (inside quotes).
 *
 * It must be absolute, so no debugger reads it as an option or as a name
 * looked up elsewhere, and hold no control character, so it cannot end the
 * command and start another.  A debugger that trims the end of a line (gdb)
 * would read a path with a blank at its end as another file.
 * Return: 1 when it may.
 */
static int startplan_path_ok(const char *path, int trailing_blank_ok)
{
 size_t n;

 if (!path || path[0] != STARTPLAN_SEP || !wpe_startplan_line_ok(path))
  return 0;
 n = strlen(path);
 if (!trailing_blank_ok && path[n - 1] == ' ')
  return 0;
 return 1;
}

/** startplan_copy_text - Copy a text into out; -1 when it does not fit. */
static int startplan_copy_text(char *out, size_t n, const char *text)
{
 if (strlen(text) >= n)
  return -1;
 memcpy(out, text, strlen(text) + 1);
 return 0;
}

/**
 * wpe_startplan_gdb_arg - A path as gdb's cd, source or file reads it.
 * @out/@n: receive it; @path: resolved and absolute; @form: WPE_GDB_ARG_RAW
 * for the commands that take the rest of the line as it is (cd, source),
 * WPE_GDB_ARG_SPLIT for the ones gdb splits into words (file), where a blank,
 * a quote or a backslash needs a backslash in front.
 *
 * Measured on gdb 18.1: cd and source take "a b" as it is and keep a
 * backslash as a backslash; file takes "a\ b" and refuses "a b".
 * Return: 0, or -1 for a path gdb cannot be given safely (a control
 * character, a blank at its end, not absolute) or one that does not fit.
 */
int wpe_startplan_gdb_arg(char *out, size_t n, const char *path, int form)
{
 size_t at = 0;

 if (!out || !n || !startplan_path_ok(path, 0))
  return -1;
 if (form == WPE_GDB_ARG_RAW)
  return startplan_copy_text(out, n, path);
 for (; *path; path++)
 {
  if (at + 3 > n)
   return -1;
  if (*path == ' ' || *path == '\'' || *path == '"' || *path == '\\')
   out[at++] = '\\';
  out[at++] = *path;
 }
 out[at] = '\0';
 return 0;
}

/**
 * wpe_startplan_gdb_safe_path_arg - A path as add-auto-load-safe-path reads it.
 * @out/@n: receive it; @path: resolved and absolute.
 *
 * The setting is a list of paths cut at each ':' and expanded at each '$', so
 * a path holding one would admit its first part whole, or a variable's
 * value: refused.  gdb also matches each entry as a wildcard pattern, so a
 * folder named with '*', '?' or '[' would admit the same file in other
 * folders: refused too.  So is a name that ends in a blank: gdb drops it and
 * would admit the folder named without it.  Otherwise as the rest of the line.
 * Return: 0, or -1 as wpe_startplan_gdb_arg, or for ':', '$', a wildcard and a last blank.
 */
int wpe_startplan_gdb_safe_path_arg(char *out, size_t n, const char *path)
{
 if (!path || !*path || strpbrk(path, STARTPLAN_SAFE_PATH_REFUSED) || path[strlen(path) - 1] == ' ')
  return -1;
 return wpe_startplan_gdb_arg(out, n, path, WPE_GDB_ARG_RAW);
}

/**
 * startplan_mi_quote - Text as an MI c-string, with its escapes.
 * @out/@n: receive it with its quotes; @text: no control character.
 * Return: 0, or -1 when it does not fit or holds a control character.
 */
static int startplan_mi_quote(char *out, size_t n, const char *text)
{
 size_t at = 0;

 if (!out || !text || !wpe_startplan_line_ok(text) || n < 3)
  return -1;
 out[at++] = '"';
 for (; *text; text++)
 {
  if (at + 4 > n)
   return -1;
  if (*text == '"' || *text == '\\')
   out[at++] = '\\';
  out[at++] = *text;
 }
 out[at++] = '"';
 out[at] = '\0';
 return 0;
}

/**
 * wpe_startplan_mi_cstring - A path as the MI commands -environment-cd and
 * -file-exec-and-symbols read it.
 * @out/@n: receive it with its quotes; @path: resolved and absolute.
 *
 * Measured on gdb 18.1: -environment-cd trims a blank at the end even inside
 * the quotes, so such a path would name another folder: refused.
 * Return: 0, or -1 for a path that is not absolute, holds a control
 * character, ends in a blank or does not fit.
 */
int wpe_startplan_mi_cstring(char *out, size_t n, const char *path)
{
 if (!startplan_path_ok(path, 0))
  return -1;
 return startplan_mi_quote(out, n, path);
}

/**
 * wpe_startplan_lldb_source_arg - A path as lldb's "command source" reads it.
 * @out/@n: receive it in double quotes; @path: resolved and absolute.
 * Return: 0, or -1 for a path that is not absolute, holds a control
 * character or does not fit.
 */
int wpe_startplan_lldb_source_arg(char *out, size_t n, const char *path)
{
 if (!startplan_path_ok(path, 1))
  return -1;
 return startplan_mi_quote(out, n, path);
}

/**
 * wpe_startplan_jdb_read_arg - A path as jdb's read command takes it.
 * @out/@n: receive it; @path: resolved and absolute.
 *
 * jdb's read takes one word, so a path with a blank cannot be given.
 * Return: 0, or -1 for a path with a blank, a control character, or that is
 * not absolute.
 */
int wpe_startplan_jdb_read_arg(char *out, size_t n, const char *path)
{
 if (!startplan_path_ok(path, 0) || strchr(path, ' '))
  return -1;
 return startplan_copy_text(out, n, path);
}

/**
 * wpe_startplan_python_bytes - A path as a Python bytes literal, in pure ASCII.
 * @out/@n: receive it, b'...'; @path: resolved and absolute.
 *
 * Every byte over 0x7e, every control byte and ';' are written as \xNN, and
 * the quote and the backslash are escaped, so the literal holds the path's
 * bytes exactly whatever the locale, and pdb, which cuts a line at ";;", gets
 * it whole; a line break is refused (the literal is one input line).
 * Return: 0, or -1 for a path that is not absolute, holds a line break or does
 * not fit.
 */
int wpe_startplan_python_bytes(char *out, size_t n, const char *path)
{
 static const char hex[] = "0123456789abcdef";
 size_t at = 0;
 const unsigned char *s = (const unsigned char *)path;

 if (!out || !path || path[0] != STARTPLAN_SEP || n < 4)
  return -1;
 out[at++] = 'b';
 out[at++] = '\'';
 for (; *s; s++)
 {
  /* room for the widest escape, the closing quote and the terminator */
  if (*s == '\n' || *s == '\r' || at + WPE_STARTPLAN_PYTHON_ESCAPE + 2 > n)
   return -1;
  if (*s == '\'' || *s == '\\')
  {
   out[at++] = '\\';
   out[at++] = (char)*s;
  }
  else if (*s < ' ' || *s > '~' || *s == STARTPLAN_PDB_SEPARATOR)
  {
   out[at++] = '\\';
   out[at++] = 'x';
   out[at++] = hex[*s >> 4];
   out[at++] = hex[*s & 15];
  }
  else
   out[at++] = (char)*s;
 }
 out[at++] = '\'';
 out[at] = '\0';
 return 0;
}

/* The lines the editor writes for one start, in order.  Each line is a heap
   string of its own length, so a line of the longest command costs what it is
   and 24 of them are not 400 KiB of stack.  Always start one with
   startplan_lines_start and end it with startplan_lines_reset: text[0..n) are
   owned by the lines. */
typedef struct {
 int kind[STARTPLAN_LINES_MAX];
 int outcome[STARTPLAN_LINES_MAX];   /* WPE_REFUSAL_*: what a refusal of the line means */
 char *text[STARTPLAN_LINES_MAX];
 int n;
 const char *debugger;       /* the row's key: whose command length a line obeys    */
 int nomem;                  /* a line could not be kept: not a refusal of its path */
} startplan_lines;

/**
 * startplan_lines_reset - Forget every line and free its text.
 * @l: the lines; they hold no line afterwards and may be used again.
 */
static void startplan_lines_reset(startplan_lines *l)
{
 int i;

 for (i = 0; i < l->n; i++)
  free(l->text[i]);
 l->n = 0;
}

/**
 * startplan_lines_start - Begin the lines of one debugger's start.
 * @l: the lines, uninitialized; @row: the debugger whose commands they are.
 */
static void startplan_lines_start(startplan_lines *l, const startplan_row *row)
{
 l->n = 0;
 l->debugger = row->key;
 l->nomem = 0;
}

/**
 * startplan_lines_add - Add one line.
 * @l: the lines; @kind: STARTPLAN_LK_*; @head/@arg: the text is head then arg.
 *
 * A line to the debugger's input must be a command the request engine takes
 * for that debugger (e_d_req_cmd_fits), the one rule on a command's length.
 * Return: 0, or -1 when there is no room, the line is too long for its
 * debugger, or memory ran out (then l->nomem is set).
 */
static int startplan_lines_add(startplan_lines *l, int kind, const char *head, const char *arg)
{
 size_t room = strlen(head) + (arg ? strlen(arg) : 0) + 1;
 char *text;

 if (l->n >= STARTPLAN_LINES_MAX)
  return -1;
 if (!(text = malloc(room)))
 {
  l->nomem = 1;
  return -1;
 }
 snprintf(text, room, "%s%s", head, arg ? arg : "");
 if (kind == STARTPLAN_LK_INPUT && !e_d_req_cmd_fits(l->debugger, text))
 {
  free(text);
  return -1;
 }
 l->kind[l->n] = kind;
 l->outcome[l->n] = WPE_REFUSAL_STOPS;
 l->text[l->n++] = text;
 return 0;
}

/**
 * startplan_lines_add_quiet - Add one line whose refusal is ignored: a
 * nicety of the start, not part of its containment.
 * Return: as startplan_lines_add.
 */
static int startplan_lines_add_quiet(startplan_lines *l, int kind, const char *head)
{
 if (startplan_lines_add(l, kind, head, NULL) < 0)
  return -1;
 l->outcome[l->n - 1] = WPE_REFUSAL_QUIET;
 return 0;
}

/**
 * startplan_lines_gdb_word - Add the pair of words that hand gdb a command
 * at start-up (-iex "<command>").
 * Return: 0, or -1.
 */
static int startplan_lines_gdb_word(startplan_lines *l, const char *option, const char *command)
{
 if (startplan_lines_add(l, STARTPLAN_LK_WORD, option, NULL) < 0)
  return -1;
 return startplan_lines_add(l, STARTPLAN_LK_WORD, command, NULL);
}

/**
 * startplan_lines_pin - The row's pin line, in the channel it travels.
 * Return: 0, or -1.
 */
static int startplan_lines_pin(const startplan_row *row, startplan_lines *l)
{
 if (!row->pin)
  return 0;
 if (row->channel == STARTPLAN_CHAN_WORD)
  return startplan_lines_gdb_word(l, STARTPLAN_IEX, row->pin);
 if (row->channel == STARTPLAN_CHAN_LAUNCH)
  return startplan_lines_add(l, STARTPLAN_LK_INIT, row->pin, NULL);
 return startplan_lines_add(l, STARTPLAN_LK_INPUT, row->pin, NULL);
}

/**
 * startplan_lines_style - The lines that turn off gdb 18's error and warning
 * symbols for the session, after the pin.
 * @row: the row; @l: the lines.
 *
 * gdb 18 writes a symbol and a blank in front of every error and warning,
 * also over a pipe, so a refusal read from its error stream would begin with
 * a symbol and a warning could not be told from an error by its first word.
 * Only gdb's console row has them: gdb over MI says its refusals in a record
 * that carries no symbol.  The pin stays the editor's first command; a gdb
 * that has no such setting refuses these lines, and the start goes on.
 * Return: 0, or -1.
 */
static int startplan_lines_style(const startplan_row *row, startplan_lines *l)
{
 if (row->channel != STARTPLAN_CHAN_INPUT || row->load != STARTPLAN_LOAD_GDB)
  return 0;
 if (startplan_lines_add_quiet(l, STARTPLAN_LK_INPUT, STARTPLAN_GDB_STYLE_ERROR) < 0)
  return -1;
 return startplan_lines_add_quiet(l, STARTPLAN_LK_INPUT, STARTPLAN_GDB_STYLE_WARNING);
}

/**
 * startplan_cd_text - The command that changes the debugger's folder (gdb's
 * cd, MI's -environment-cd, pdb's os.chdir), in the words of
 * the row's interface.
 * @row: the row; @path: an absolute folder; @out/@n: receive it.
 *
 * One command holds the whole folder, however deep: the folder is a path the
 * system allows, and a command holds a path in its longest written form.
 * Return: 0, or -1 when the folder cannot be given safely.
 */
static int startplan_cd_text(const startplan_row *row, const char *path, char *out, size_t n)
{
 char arg[E_D_REQ_CMD_MAX];
 int how;

 if (row->move == STARTPLAN_MOVE_MI)
 {
  if (wpe_startplan_mi_cstring(arg, sizeof arg, path) < 0)
   return -1;
  how = wpe_fmt_whole(out, n, "-environment-cd %s", arg);
 }
 else if (row->move == STARTPLAN_MOVE_PDB)
 {
  if (wpe_startplan_python_bytes(arg, sizeof arg, path) < 0)
   return -1;
  how = wpe_fmt_whole(out, n, STARTPLAN_PDB_CHDIR_FMT, arg);
 }
 else
 {
  if (wpe_startplan_gdb_arg(arg, sizeof arg, path, WPE_GDB_ARG_RAW) < 0)
   return -1;
  how = wpe_fmt_whole(out, n, "cd %s", arg);
 }
 if (how != WPE_FMT_OK)
  return -1;
 return 0;
}

/**
 * startplan_cd_add - Add the command that changes the debugger's folder to
 * the program's.
 * @row: the row; @folder: the program's folder, resolved; @l: the lines.
 * Return: 0, or -1 as startplan_cd_text, or when the command is longer than
 * the debugger takes.
 */
static int startplan_cd_add(const startplan_row *row, const char *folder, startplan_lines *l)
{
 char text[E_D_REQ_CMD_MAX];

 if (startplan_cd_text(row, folder, text, sizeof text) < 0)
  return -1;
 return startplan_lines_add(l, STARTPLAN_LK_INPUT, text, NULL);
}

/**
 * startplan_lines_move - The row's lines that give the program's folder.
 * @row: the row; @folder: the program's folder, resolved; @l: the lines.
 * Return: 0, or -1 when the folder cannot be given safely.
 */
static int startplan_lines_move(const startplan_row *row, const char *folder, startplan_lines *l)
{
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX];

 switch (row->move)
 {
 case STARTPLAN_MOVE_GDB:
 case STARTPLAN_MOVE_MI:
  return startplan_cd_add(row, folder, l);
 case STARTPLAN_MOVE_GDB_DAP:
  if (wpe_startplan_gdb_arg(arg, sizeof arg, folder, WPE_GDB_ARG_RAW) < 0)
   return -1;
  snprintf(cmd, sizeof cmd, "cd %s", arg);
  if (startplan_lines_gdb_word(l, STARTPLAN_IEX, cmd) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_CWD, folder, NULL);
 case STARTPLAN_MOVE_LLDB_DAP:
  return startplan_lines_add(l, STARTPLAN_LK_CWD, folder, NULL);
 case STARTPLAN_MOVE_PDB:
  return startplan_cd_add(row, folder, l);
 default:
  return 0;
 }
}

static int startplan_gdb_admit(const startplan_row *row, const char *path, startplan_lines *l);

/**
 * startplan_lines_trust - After the pin, the entries of the user's own
 * safe-path the plan gives gdb, one line each.
 * @p: the plan; @row: its row; @l: the lines.
 *
 * What the user trusts at the shell then loads in the editor too.  An entry gdb
 * refuses does not stop the start: the scripts there just do not load.
 * Return: 0, or -1 out of memory.
 */
static int startplan_lines_trust(const WpeStartPlan *p, const startplan_row *row, startplan_lines *l)
{
 int i;

 if (row->load != STARTPLAN_LOAD_GDB && row->load != STARTPLAN_LOAD_MI)
  return 0;
 for (i = 0; i < p->ntrust; i++)
 {
  if (startplan_gdb_admit(row, p->trust[i], l) == 0)
   l->outcome[l->n - 1] = WPE_REFUSAL_QUIET;
  else if (l->nomem)
   return -1;
 }
 return 0;
}

/**
 * startplan_lines_of - The containment lines of a row: the pin, what the user
 * trusts, then the move.
 * @p: the plan, its trusted entries made; @row: the row; @folder: the program's
 * folder; @l: started lines, which receive them (any line they held is freed first).
 * Return: 0, or -1 when a path cannot be given safely.
 */
static int startplan_lines_of(const WpeStartPlan *p, const startplan_row *row, const char *folder,
                              startplan_lines *l)
{
 startplan_lines_reset(l);
 if (startplan_lines_pin(row, l) < 0)
  return -1;
 if (startplan_lines_style(row, l) < 0)
  return -1;
 if (startplan_lines_trust(p, row, l) < 0)
  return -1;
 return startplan_lines_move(row, folder, l);
}

static void (*startplan_trust_hook)(WpeStartPlan *p, const char *program);

/** wpe_startplan_set_trust_hook - Who asks for and judges the user's own gdb trust. */
void wpe_startplan_set_trust_hook(void (*hook)(WpeStartPlan *p, const char *program))
{
 startplan_trust_hook = hook;
}

/**
 * startplan_trust_make - Have the user's own gdb trust judged for this plan, once.
 * @p: the plan, its folders set; @program: the program, or NULL.
 *
 * Once, so the start is checked against the very entries that were planned.
 */
static void startplan_trust_make(WpeStartPlan *p, const char *program)
{
 if (p->trust_asked || !startplan_trust_hook)
  return;
 p->trust_asked = 1;
 startplan_trust_hook(p, program);
}

/** wpe_startplan_trust - The plan gives gdb this resolved place.  Return: 0, or -1 out of memory. */
int wpe_startplan_trust(WpeStartPlan *p, const char *real)
{
 char **grown = realloc(p->trust, (size_t)(p->ntrust + 1) * sizeof *grown);

 if (!grown)
  return -1;
 p->trust = grown;
 if (!(p->trust[p->ntrust] = startplan_dup(real)))
  return -1;
 p->ntrust++;
 return 0;
}

/**
 * wpe_startplan_trust_left - The plan does not give gdb this entry of the user's.
 * @entry: as the user wrote it, or "" when gdb gave no answer; @why: fixed text.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_trust_left(WpeStartPlan *p, const char *entry, const char *why)
{
 WpeStartLeft *grown = realloc(p->left, (size_t)(p->nleft + 1) * sizeof *grown);

 if (!grown)
  return -1;
 p->left = grown;
 if (!(p->left[p->nleft].entry = startplan_dup(entry)))
  return -1;
 p->left[p->nleft++].why = why;
 return 0;
}

/**
 * startplan_insert - Put a word at a place in one of the plan's lists.
 * @list/@n: the list and its length; @at: where; @text/@from: the word.
 * Return: 0, or -1 out of memory or past the plan's size.
 */
static int startplan_insert(WpeStartWord **list, int *n, int at, const char *text, int role,
                            int from)
{
 WpeStartWord *w;

 if (at < 0 || at > *n || startplan_grow((void **)list, *n, sizeof **list) < 0)
  return -1;
 memmove(*list + at + 1, *list + at, (size_t)(*n - at) * sizeof **list);
 w = &(*list)[at];
 memset(w, 0, sizeof *w);
 w->text = startplan_dup(text);
 w->source = startplan_dup("");
 w->role = role;
 w->from = from;
 w->on_refusal = WPE_REFUSAL_STOPS;
 w->file = NULL;
 if (!w->text || !w->source)
 {
  free(w->text);
  free(w->source);
  memmove(*list + at, *list + at + 1, (size_t)(*n - at) * sizeof **list);
  return -1;
 }
 (*n)++;
 return 0;
}

/**
 * startplan_apply_line - Put one line into the plan at the end of its list.
 * @p: the plan; @kind: STARTPLAN_LK_*; @text: the line.
 * Return: 0, or -1.
 */
static int startplan_apply_line(WpeStartPlan *p, int kind, const char *text, int outcome)
{
 if (kind == STARTPLAN_LK_INPUT)
 {
  if (startplan_insert(&p->input, &p->ninput, p->ninput, text, WPE_WORD_TEXT,
                       WPE_FROM_EDITOR) < 0)
   return -1;
  p->input[p->ninput - 1].on_refusal = outcome;
  return 0;
 }
 if (kind == STARTPLAN_LK_WORD)
  return startplan_insert(&p->word, &p->nword, p->nword, text, WPE_WORD_OPTION, WPE_FROM_EDITOR);
 if (kind == STARTPLAN_LK_INIT)
  return startplan_insert(&p->init, &p->ninit, p->ninit, text, WPE_WORD_TEXT, WPE_FROM_EDITOR);
 free(p->launch_cwd);
 p->launch_cwd = startplan_dup(text);
 return p->launch_cwd ? 0 : -1;
}

/**
 * startplan_apply_lines - Put the lines into the plan, in order.
 *
 * The lines were judged when they were made, so the only way to fail is for
 * want of memory, and the plan's refusal says that.
 * Return: 0, or -1 with p->contain_refused set.
 */
static int startplan_apply_lines(WpeStartPlan *p, const startplan_lines *l)
{
 int i;

 for (i = 0; i < l->n; i++)
  if (startplan_apply_line(p, l->kind[i], l->text[i], l->outcome[i]) < 0)
  {
   p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_MEMORY;
   return -1;
  }
 return 0;
}

/**
 * startplan_program_load - The line that loads the program, for the debuggers
 * that load it by a command (gdb's file, MI's -file-exec-and-symbols).
 * @row: the row; @program: the program, absolute; @l: started lines, which
 * receive the line (any line they held is freed first).
 *
 * Always the absolute path: a command holds a path of the longest form the
 * system allows.
 * Return: 0, or -1 when the program's path cannot be given safely.
 */
static int startplan_program_load(const startplan_row *row, const char *program,
                                  startplan_lines *l)
{
 char arg[E_D_REQ_CMD_MAX];

 startplan_lines_reset(l);
 if (row->load == STARTPLAN_LOAD_GDB)
 {
  if (wpe_startplan_gdb_arg(arg, sizeof arg, program, WPE_GDB_ARG_SPLIT) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_INPUT, "file ", arg);
 }
 if (row->load == STARTPLAN_LOAD_MI)
 {
  if (wpe_startplan_mi_cstring(arg, sizeof arg, program) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_INPUT, "-file-exec-and-symbols ", arg);
 }
 return 0;
}

/**
 * startplan_add_program - Add the program as an absolute path of the plan.
 * @p: the plan; @program: as the site names it; @out: receives it absolute;
 * @refusal: receives the plan's reason when it fails: a path longer than the
 * system allows, a path that cannot be given safely, or no memory.
 *
 * Rooted in the program's folder, so it is inside it, whatever the debugger's
 * own working folder is.
 * Return: 0, or -1 with *@refusal set.
 */
static int startplan_add_program(WpeStartPlan *p, const char *program, char *out, size_t sz,
                                 const char **refusal)
{
 errno = 0;
 if (wpe_startplan_resolve(program, p->program_dir, out, sz) < 0)
 {
  *refusal = errno == ENAMETOOLONG ? WPE_STARTPLAN_REFUSE_DEBUG_LONG
                                   : WPE_STARTPLAN_REFUSE_DEBUG_PATH;
  return -1;
 }
 if (wpe_startplan_path(p, out, WPE_PATH_INPUT, p->program_from,
                        p->program_source ? p->program_source : "the program",
                        p->program_dir) < 0)
 {
  *refusal = WPE_STARTPLAN_REFUSE_DEBUG_MEMORY;
  return -1;
 }
 return 0;
}

/**
 * wpe_startplan_program_origin - Say whose word the program is, before contain.
 * @p: the plan; @from: WPE_FROM_*; @source: what the box calls it, or NULL
 * for "the program".
 *
 * A program a folder names (a project's EXENAME, an xwperc's Executable)
 * that lies outside the folder makes the plan ask, as it did when the
 * program was a word of the command: contain keeps that origin on the path
 * it adds.
 */
void wpe_startplan_program_origin(WpeStartPlan *p, int from, const char *source)
{
 free(p->program_source);
 p->program_source = source ? startplan_dup(source) : NULL;
 p->program_from = from;
}

/**
 * startplan_lines_refusal - Why a start's lines could not be made.
 * @l: the lines that failed.
 * Return: the memory text when a line could not be kept, else the one for a
 * path the debugger cannot be given safely.
 */
static const char *startplan_lines_refusal(const startplan_lines *l)
{
 return l->nomem ? WPE_STARTPLAN_REFUSE_DEBUG_MEMORY : WPE_STARTPLAN_REFUSE_DEBUG_PATH;
}

/**
 * startplan_contain_apart_lines - Make the containment and load lines of a
 * debugger that starts apart and put them in the plan.
 * @p: the plan, its program folder set; @row: its row; @program: or NULL;
 * @lines: started lines, left holding what was made (the caller frees them).
 * Return: 0, or -1 with p->contain_refused saying why.
 */
static int startplan_contain_apart_lines(WpeStartPlan *p, const startplan_row *row,
                                         const char *program, startplan_lines *lines)
{
 char absolute[WPE_STARTPLAN_PATH_MAX];
 const char *refusal;

 if (row->load == STARTPLAN_LOAD_GDB || row->load == STARTPLAN_LOAD_MI)
  startplan_trust_make(p, program);
 if (startplan_lines_of(p, row, p->program_dir, lines) < 0)
 {
  p->contain_refused = startplan_lines_refusal(lines);
  return -1;
 }
 if (startplan_apply_lines(p, lines) < 0)
  return -1;
 p->load_at = p->ninput;
 p->load_word_at = p->nword;
 if (!program || !*program)
  return 0;
 if (startplan_add_program(p, program, absolute, sizeof absolute, &refusal) < 0)
 {
  p->contain_refused = refusal;
  return -1;
 }
 if (startplan_program_load(row, absolute, lines) < 0)
 {
  p->contain_refused = startplan_lines_refusal(lines);
  return -1;
 }
 return startplan_apply_lines(p, lines);
}

/**
 * startplan_contain_apart - The lines of a debugger that starts apart.
 * @p: the plan, its program folder set; @row: its row; @program: or NULL.
 * Return: 0, or -1 with p->contain_refused saying why.
 */
static int startplan_contain_apart(WpeStartPlan *p, const startplan_row *row, const char *program)
{
 startplan_lines lines;
 int rc;

 startplan_lines_start(&lines, row);
 rc = startplan_contain_apart_lines(p, row, program, &lines);
 startplan_lines_reset(&lines);
 return rc;
}

/* How Python reads PYTHONIOENCODING: "encoding", ":handler" or
   "encoding:handler", each part optional.  A path that is not UTF-8 reaches
   the editor as the bytes the folder has when the handler is surrogateescape
   (backslashreplace would not give them back). */
#define STARTPLAN_PY_IOENCODING "PYTHONIOENCODING"
#define STARTPLAN_PY_HANDLER    "surrogateescape"
#define STARTPLAN_PY_SPLIT      ':'

/**
 * startplan_names_not_utf8 - Does the plan name a folder or file whose name
 * is not valid UTF-8?
 */
static int startplan_names_not_utf8(const WpeStartPlan *p)
{
 int i;

 if ((p->program_dir && !e_utf8_string_is_valid(p->program_dir)) ||
     (p->cwd && !e_utf8_string_is_valid(p->cwd)))
  return 1;
 for (i = 0; i < p->npath; i++)
  if (!e_utf8_string_is_valid(p->path[i].path) ||
      (p->path[i].resolved && !e_utf8_string_is_valid(p->path[i].resolved)))
   return 1;
 return 0;
}

/**
 * startplan_env_add - Put "NAME=value" in the plan's environment list.
 * Return: 0, or -1 out of memory.
 */
static int startplan_env_add(WpeStartPlan *p, const char *name, const char *value)
{
 char text[WPE_STARTPLAN_PATH_MAX], **grown;

 if (WPE_FMT_WHOLE(text, "%s=%s", name, value) != WPE_FMT_OK)
  return -1;
 grown = realloc(p->env, ((size_t)p->nenv + 1) * sizeof *p->env);
 if (!grown)
  return -1;
 p->env = grown;
 if (!(p->env[p->nenv] = startplan_dup(text)))
  return -1;
 startplan_trace("startplan env %s", p->env[p->nenv]);
 p->nenv++;
 return 0;
}

/**
 * startplan_env_pdb - The environment pdb needs for a path that is not UTF-8.
 * @p: the plan, its program and folders named.
 *
 * pdb writes the stop line with the path in it, and under a UTF-8 locale its
 * output refuses a byte no UTF-8 text has and pdb ends.  The error handler
 * surrogateescape writes the byte back as it is, so the editor reads the
 * folder's own bytes.  Only a start that names such a path gets it: pdb runs
 * the user's program in the same process, so every other start keeps the
 * environment it has.  What the user set stays: an encoding is kept and only
 * the handler is added, and a handler the user named is left alone.
 * Return: 0, or -1 out of memory.
 */
static int startplan_env_pdb(WpeStartPlan *p)
{
 const char *set = getenv(STARTPLAN_PY_IOENCODING);
 const char *split;
 char value[WPE_STARTPLAN_PATH_MAX];
 size_t head;

 if (!startplan_names_not_utf8(p))
  return 0;
 if (!set)
  set = "";
 split = strchr(set, STARTPLAN_PY_SPLIT);
 if (split && split[1])
  return 0;
 head = split ? (size_t)(split - set) : strlen(set);
 if (WPE_FMT_WHOLE(value, "%.*s%c%s", (int)head, set, STARTPLAN_PY_SPLIT,
                   STARTPLAN_PY_HANDLER) != WPE_FMT_OK)
  return 0;
 return startplan_env_add(p, STARTPLAN_PY_IOENCODING, value);
}

/**
 * startplan_env_of_row - What a start apart adds to its child's environment.
 * @p: the plan; @row: its row.
 * Return: 0, or -1 out of memory.
 */
static int startplan_env_of_row(WpeStartPlan *p, const startplan_row *row)
{
 if (row->load == STARTPLAN_LOAD_PDB)
  return startplan_env_pdb(p);
 return 0;
}

/**
 * startplan_make_debug_folder - Make the empty folder a debugger that starts
 * apart runs in, and make it the plan's working folder.
 * @p: the plan; a folder of an earlier contain is ended first.
 * Return: 0, or -1 with p->contain_refused saying the folder could not be made.
 */
static int startplan_make_debug_folder(WpeStartPlan *p)
{
 if (p->debug_dir)
  wpe_startplan_debug_dir_end(p->debug_dir);
 free(p->debug_dir);
 p->debug_dir = wpe_startplan_debug_dir_new(NULL);
 if (p->debug_dir && wpe_startplan_set_cwd(p, p->debug_dir) == 0)
  return 0;
 p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_FOLDER;
 return -1;
}

/**
 * wpe_startplan_contain - The one call a debugger site makes to start apart.
 * @p: the plan of a debugger or an adapter; @key: the debugger as the editor
 * names it ("gdb", "pdb", ..., "dap"); @program_tool: "" or "mi" for gdb, the
 * adapter's program for "dap", else NULL; @folder: the program's folder, or
 * NULL for the editor's own; @program: the program, or NULL.
 *
 * For a row that starts apart: the plan's working folder becomes a fresh empty
 * folder, the program's folder is kept as program_dir (what is listed and what
 * the canonical text names), and the plan gets the row's pin and move lines in
 * that order, then the program's load.  For any other row both folders are the
 * program's and nothing is added: today's start.  A debugger the table does
 * not know is refused.
 *
 * A folder or program whose path is longer than the system allows is refused
 * with WPE_STARTPLAN_REFUSE_DEBUG_LONG, for a row that starts apart; any
 * other folder that cannot be resolved still just fails, as it always did.
 * Return: 0, or -1 with the plan refused when it is judged.
 */
int wpe_startplan_contain(WpeStartPlan *p, const char *key, const char *program_tool,
                          const char *folder, const char *program)
{
 const startplan_row *row;
 char here[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 int apart;

 if (!p || !key)
  return -1;
 if (!(row = startplan_row_find(key, program_tool)))
 {
  p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_UNKNOWN;
  return -1;
 }
 if (!folder || !*folder)
  folder = getcwd(here, sizeof here);
 if (!folder)
  return -1;
 errno = 0;
 if (!realpath(folder, real))
 {
  if (errno == ENAMETOOLONG && startplan_row_apart(row))
   p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_LONG;
  return -1;
 }
 free(p->program_dir);
 p->program_dir = startplan_dup(real);
 p->row = row;
 p->contain_refused = NULL;
 apart = startplan_row_apart(row);
 if (!p->program_dir)
 {
  p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_MEMORY;
  return -1;
 }
 while (p->nenv > 0)
  free(p->env[--p->nenv]);
 if (!apart)
 {
  startplan_trace("startplan contain %s apart=0 dir=%s", key, real);
  if (wpe_startplan_set_cwd(p, real) < 0)
  {
   p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_MEMORY;
   return -1;
  }
  return 0;
 }
 if (startplan_make_debug_folder(p) < 0)
  return -1;
 startplan_trace("startplan contain %s apart=1 dir=%s", key, p->debug_dir);
 if (startplan_contain_apart(p, row, program) < 0)
  return -1;
 if (startplan_env_of_row(p, row) < 0)
 {
  p->contain_refused = WPE_STARTPLAN_REFUSE_DEBUG_MEMORY;
  return -1;
 }
 return 0;
}

/**
 * wpe_startplan_debug_dir_take - Hand the plan's debug folder to the session.
 * @p: the plan that runs.
 *
 * The folder must outlive the plan, which is freed once the debugger has
 * started: the session ends it (wpe_startplan_debug_dir_end) when it is over.
 * Until then freeing the plan would end it.
 * Return: the folder's path (the caller frees it), or NULL when the plan
 * has none.
 */
char *wpe_startplan_debug_dir_take(WpeStartPlan *p)
{
 char *dir;

 if (!p)
  return NULL;
 dir = p->debug_dir;
 p->debug_dir = NULL;
 return dir;
}

/**
 * wpe_startplan_is_apart - Does this plan start its debugger apart from the
 * program's folder?
 * @p: the plan, after contain.
 * Return: 1 when it does: the debugger gets no program word and loads the
 * program by the editor's own command.
 */
int wpe_startplan_is_apart(const WpeStartPlan *p)
{
 return p && p->row && startplan_row_apart(p->row);
}

/**
 * wpe_startplan_program_path - The program contain gave the debugger to load.
 * @p: the plan.
 * Return: its absolute path, or NULL when the plan has none.
 */
const char *wpe_startplan_program_path(const WpeStartPlan *p)
{
 const char *source = p && p->program_source ? p->program_source : "the program";
 int i;

 for (i = 0; p && i < p->npath; i++)
  if (p->path[i].role == WPE_PATH_INPUT && p->path[i].source &&
      strcmp(p->path[i].source, source) == 0)
   return p->path[i].path;
 return NULL;
}

/**
 * wpe_startplan_debugger_of - The debugger a contained plan starts, as its
 * row names it.
 * @p: the plan, after contain.
 * Return: "gdb", "pdb", "jdb" ..., or NULL when the plan has no row.  It is
 * the name the request engine's command length is keyed by.
 */
const char *wpe_startplan_debugger_of(const WpeStartPlan *p)
{
 return p && p->row ? p->row->key : NULL;
}

/**
 * wpe_startplan_row_is_apart - Does a debugger start apart?
 * @key/@program_tool: as wpe_startplan_contain.
 * Return: 1 when its row says so, 0 when it does not or the table does not
 * know it.
 */
int wpe_startplan_row_is_apart(const char *key, const char *program_tool)
{
 const startplan_row *row = key ? startplan_row_find(key, program_tool) : NULL;

 return row && startplan_row_apart(row);
}

/* gdb speaking DAP starts in the program's folder until its row moves to a
   folder of its own, so "Use mine" tells it, after the user's own init file
   and before the folder's, to leave that folder's files alone. */
#define STARTPLAN_GDB_TOOL            "gdb"
#define STARTPLAN_GDB_LOCAL_INIT_OFF  "set auto-load local-gdbinit off"
#define STARTPLAN_GDB_ADAPTER_OWN     "gdb with none of the folder's files"

/**
 * wpe_startplan_ask_gdb_trust - Ask gdb which folders the user's own set-up trusts.
 * @out/@max: receive what it prints; @limit_ms, @status: as wpe_startplan_question.
 *
 * gdb reads the user's init file and no folder's, and answers in MI's words,
 * which know no language and no line width.
 * Return: as wpe_child_probe.
 */
int wpe_startplan_ask_gdb_trust(char *out, size_t max, long limit_ms, int *status)
{
 static char *argv[] = { STARTPLAN_GDB_TOOL, "-q", "-batch", STARTPLAN_IEX,
                         STARTPLAN_GDB_LOCAL_INIT_OFF, "-ex",
                         "interpreter-exec mi \"-gdb-show auto-load safe-path\"", NULL };

 argv[0] = wpe_startplan_gdb_program();
 return wpe_startplan_question("gdb's trusted folders", argv, out, max, limit_ms, status);
}

#define STARTPLAN_ADMIT_FMT "add-auto-load-safe-path %s"

static int startplan_guard_word(WpeStartPlan *p, const char *text);

/**
 * startplan_adapter_trust - After the pin, what the user trusts in their own
 * set-up, for gdb over DAP.
 * @p: the adapter's plan, its program among its paths.
 *
 * A start-up command gdb refuses does not stop it, as over the console.
 * Return: 0, or -1 out of memory.
 */
static int startplan_adapter_trust(WpeStartPlan *p)
{
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX];
 int i;

 startplan_trust_make(p, wpe_startplan_program_path(p));
 for (i = 0; i < p->ntrust; i++)
 {
  if (wpe_startplan_gdb_safe_path_arg(arg, sizeof arg, p->trust[i]) < 0 ||
      WPE_FMT_WHOLE(cmd, STARTPLAN_ADMIT_FMT, arg) != WPE_FMT_OK)
   continue;
  if (startplan_guard_word(p, STARTPLAN_IEX) < 0 || startplan_guard_word(p, cmd) < 0)
   return -1;
 }
 return 0;
}

/**
 * wpe_startplan_adapter_own - Make a debug adapter's plan the start "Use
 * mine" runs, and name it for the box.
 * @own: the adapter's plan, listing nothing of the folder; @tool: the
 * adapter's tool ("gdb", "lldb", "dlv").
 *
 * Only gdb has a switch against the folder's files.  -iex runs after the
 * user's own ~/.gdbinit and before the folder's ./.gdbinit, so the first
 * word turns that file off and the second pins gdb's auto-load trust to its
 * own default, which keeps out the scripts beside the program, the ones
 * inside it and the ones its language names, as the console's start does.
 * What the user trusts outside the project is given back after the pin.  The
 * words are the owner's, with every other gdb switch.
 * Return: what the box says the start does, or NULL when this adapter has
 * no such start (@own is left as it was).
 */
const char *wpe_startplan_adapter_own(WpeStartPlan *own, const char *tool)
{
 if (!own || !tool || strcmp(tool, STARTPLAN_GDB_TOOL) != 0)
  return NULL;
 if (wpe_startplan_word(own, STARTPLAN_IEX, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return NULL;
 if (wpe_startplan_word(own, STARTPLAN_GDB_LOCAL_INIT_OFF, WPE_WORD_OPTION, WPE_FROM_EDITOR,
                        NULL) < 0)
  return NULL;
 if (wpe_startplan_word(own, STARTPLAN_IEX, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return NULL;
 if (wpe_startplan_word(own, STARTPLAN_GDB_PIN, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return NULL;
 if (startplan_adapter_trust(own) < 0)
  return NULL;
 return STARTPLAN_GDB_ADAPTER_OWN;
}

/**
 * startplan_guard_word - Add one of the editor's own words that keeps the
 * rest of the folder out of gdb: the box names it in a line, not in the
 * command.
 * Return: 0, or -1 out of memory.
 */
static int startplan_guard_word(WpeStartPlan *p, const char *text)
{
 if (wpe_startplan_word(p, text, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return -1;
 p->word[p->nword - 1].guard = 1;
 return 0;
}

/**
 * wpe_startplan_word_is_shown - Does the box name word @index of the command line?
 *
 * What the user reads is what he, the folder and the program's start set: the
 * editor's own words that keep the folder out, change at every start or set
 * the debugger up for the editor are left out.  A word of the folder or the
 * user that reads the same is shown.  The program of a debugger that starts
 * apart is named on a line of its own, so it is left out of the command too.
 * Return: 1 when the word is part of the command shown.
 */
int wpe_startplan_word_is_shown(const WpeStartPlan *p, int index)
{
 const WpeStartWord *w;

 if (!p || index < 0 || index >= p->nword)
  return 0;
 w = &p->word[index];
 if (w->guard || w->once || w->setting)
  return 0;
 return !(w->role == WPE_WORD_OPERAND && wpe_startplan_is_apart(p));
}

/* The word that names the editor's port for dlv: another port at every start. */
#define STARTPLAN_DIAL_BACK "--client-addr="

/**
 * wpe_startplan_adapter_words - Put a debug adapter's command line into its plan.
 * @p: the plan; @argv: the adapter's program and the editor's fixed words
 * for it, nothing of the folder or the user among them.
 *
 * The word with the editor's port is no part of a kept answer, or the user
 * would be asked at every start.
 *
 * The program is the one the user's system names; the words are the editor's.
 * A switch that only hands gdb a setting of the editor's, and the setting, are
 * marked, so the box does not show them as if somebody had asked for them.
 * Return: 0, or -1 as wpe_startplan_word.
 */
int wpe_startplan_adapter_words(WpeStartPlan *p, char *const argv[])
{
 int i, value = 0, is_switch;

 if (wpe_startplan_word(p, argv[0], WPE_WORD_PROGRAM, WPE_FROM_USER, NULL) < 0)
  return -1;
 for (i = 1; argv[i]; i++)
 {
  if (wpe_startplan_word(p, argv[i], WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
   return -1;
  is_switch = !value && strcmp(argv[i], STARTPLAN_IEX) == 0;
  p->word[p->nword - 1].setting = value || is_switch;
  p->word[p->nword - 1].once = !strncmp(argv[i], STARTPLAN_DIAL_BACK, strlen(STARTPLAN_DIAL_BACK));
  value = is_switch;
 }
 return 0;
}

/**
 * startplan_once_word - Add one of the editor's own words that is another at
 * every start.
 * Return: 0, or -1 out of memory.
 */
static int startplan_once_word(WpeStartPlan *p, const char *text)
{
 if (wpe_startplan_word(p, text, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return -1;
 p->word[p->nword - 1].once = 1;
 return 0;
}

#define STARTPLAN_GDB_TERMINAL_FMT "set inferior-tty %s"

/**
 * wpe_startplan_adapter_terminal - Give the program a debug adapter runs the
 * terminal the editor made for it.
 * @p: the adapter's plan; @tool: the adapter's tool; @tty: the terminal's
 * name, "" for none.
 *
 * What the user gets: his program asks and is answered in Messages, as under
 * gdb itself.  Only gdb is told in its command line.  The name differs at
 * every start, so the words are neither shown nor remembered: an answer he
 * gave for this start holds for the next.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_adapter_terminal(WpeStartPlan *p, const char *tool, const char *tty)
{
 char cmd[E_D_REQ_CMD_MAX];

 if (!p || !tool || strcmp(tool, STARTPLAN_GDB_TOOL) != 0 || !tty || !tty[0])
  return 0;
 if (WPE_FMT_WHOLE(cmd, STARTPLAN_GDB_TERMINAL_FMT, tty) != WPE_FMT_OK)
  return 0;                    /* no such name exists: the program goes without */
 if (startplan_once_word(p, STARTPLAN_IEX) < 0)
  return -1;
 return startplan_once_word(p, cmd);
}

/**
 * wpe_startplan_guarded - Does the start keep the rest of the folder out of
 * gdb?  True for a gdb adapter with guard words and for a gdb that starts
 * apart; the box then says what stays out.
 */
int wpe_startplan_guarded(const WpeStartPlan *p)
{
 int i;

 for (i = 0; p && i < p->nword; i++)
  if (p->word[i].guard)
   return 1;
 return p && p->row && startplan_row_apart(p->row) &&
        (p->row->load == STARTPLAN_LOAD_GDB || p->row->load == STARTPLAN_LOAD_MI);
}

/**
 * startplan_run_admit - Give gdb one file the box showed, by its own path.
 * @p: the plan; @path: the file's resolved path.
 * Return: 0, or -1 out of memory or for a path gdb cannot be given safely
 * (@p->load_refused then says Run it is not offered).
 */
static int startplan_run_admit(WpeStartPlan *p, const char *path)
{
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX];

 if (wpe_startplan_gdb_safe_path_arg(arg, sizeof arg, path) < 0)
 {
  p->load_refused = WPE_STARTPLAN_LOAD_REFUSED;
  return 0;
 }
 if (WPE_FMT_WHOLE(cmd, STARTPLAN_ADMIT_FMT, arg) != WPE_FMT_OK)
 {
  p->load_refused = WPE_STARTPLAN_LOAD_REFUSED;
  return 0;
 }
 if (startplan_guard_word(p, STARTPLAN_IEX) < 0)
  return -1;
 return startplan_guard_word(p, cmd);
}

/**
 * wpe_startplan_adapter_run - Make every start of gdb over DAP deny what the
 * box did not show.
 * @p: the adapter's plan, its start-up files listed; @tool: the adapter's
 * tool.
 *
 * A listing can only guess what gdb would load, so the start denies by
 * default and admits what was shown: gdb's auto-load trust is pinned to its
 * own default (the places of the system stay), and each file the box listed
 * is added by its resolved path.  A file that was not shown does not run,
 * whatever its name, wherever gdb looks for it and whenever it appeared.
 * Return: 0, or -1 out of memory.
 */
int wpe_startplan_adapter_run(WpeStartPlan *p, const char *tool)
{
 const WpeStartPath *s;
 char real[WPE_STARTPLAN_PATH_MAX];
 int i, a;

 if (!p || !tool || strcmp(tool, STARTPLAN_GDB_TOOL) != 0)
  return 0;
 if (startplan_guard_word(p, STARTPLAN_IEX) < 0 || startplan_guard_word(p, STARTPLAN_GDB_PIN) < 0)
  return -1;
 if (startplan_adapter_trust(p) < 0)
  return -1;
 for (i = 0; i < p->npath; i++)
 {
  s = &p->path[i];
  if (s->role != WPE_PATH_READS)
   continue;
  p->path[i].note = NULL;       /* the admit makes Run it run the file whatever the user set */
  if (!s->embedded && wpe_startplan_resolve(s->path, startplan_base(p), real, sizeof real) < 0)
  {
   p->load_refused = WPE_STARTPLAN_LOAD_REFUSED;
   continue;
  }
  if (!s->embedded && startplan_run_admit(p, real) < 0)
   return -1;
  for (a = 0; s->embedded && a < s->nadmit; a++)
   if (startplan_run_admit(p, s->admit[a]) < 0)
    return -1;
 }
 return 0;
}

/**
 * wpe_startplan_editor_inputs - How many of the plan's input lines are the
 * editor's own (containment, and what Run it loads), at the start of the list.
 * @p: the plan.
 *
 * The lines a site adds after them (a folder's Arguments, shown as "Then
 * runs") are the user's or the folder's and are sent when the program runs.
 * Return: the count.
 */
int wpe_startplan_editor_inputs(const WpeStartPlan *p)
{
 int i;

 for (i = 0; p && i < p->ninput && p->input[i].from == WPE_FROM_EDITOR; i++)
  ;
 return p ? i : 0;
}

/**
 * wpe_startplan_input_outcome - What a debugger's refusal of one input line
 * means for the start.
 * @p: the plan; @index: the line's place in its input list.
 * Return: WPE_REFUSAL_STOPS, _SAID or _QUIET; STOPS for a place the plan
 * does not hold, since a line nobody vouched for is not ignored.
 */
int wpe_startplan_input_outcome(const WpeStartPlan *p, int index)
{
 if (!p || index < 0 || index >= p->ninput)
  return WPE_REFUSAL_STOPS;
 return p->input[index].on_refusal;
}

/**
 * wpe_startplan_input_file - The start-up file an input line is a line of.
 * @p: the plan; @index: the line's place in its input list.
 * Return: the file as the box lists it, or NULL for a line of the editor's own.
 */
const char *wpe_startplan_input_file(const WpeStartPlan *p, int index)
{
 if (!p || index < 0 || index >= p->ninput)
  return NULL;
 return p->input[index].file;
}

/**
 * startplan_history_fix_line - The line that moves gdb's history file to the
 * program's folder, in the form the row's interface takes.
 * @row: the row; @p: the plan; @out/@n: receive it.
 *
 * The path is the folder, a separator and the file's name, so it may pass the
 * system's path limit by those few bytes for a folder at the limit; it is
 * given to gdb whole and gdb says whether it can keep a history there.
 * Return: 0, or -1 when the path cannot be given to gdb safely.
 */
static int startplan_history_fix_line(const startplan_row *row, const WpeStartPlan *p, char *out,
                                      size_t n)
{
 char path[WPE_STARTPLAN_PATH_MAX + sizeof STARTPLAN_GDB_HISTORY_NAME + 1];
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX];

 if (WPE_FMT_WHOLE(path, "%s%c%s", p->program_dir, STARTPLAN_SEP,
                    STARTPLAN_GDB_HISTORY_NAME) != WPE_FMT_OK)
  return -1;
 if (wpe_startplan_gdb_arg(arg, sizeof arg, path, WPE_GDB_ARG_RAW) < 0)
  return -1;
 snprintf(cmd, sizeof cmd, STARTPLAN_GDB_HISTORY_FIX_FMT, arg);
 if (row->load != STARTPLAN_LOAD_MI)
  return startplan_copy_text(out, n, cmd);
 if (startplan_mi_quote(arg, sizeof arg, cmd) < 0)
  return -1;
 snprintf(cmd, sizeof cmd, "%s%s", STARTPLAN_MI_CONSOLE, arg);
 return startplan_copy_text(out, n, cmd);
}

/**
 * wpe_startplan_history_lines - The two commands of gdb's history rule.
 * @p: the plan, after contain; @ask/@ask_n: receive the question; @fix/@fix_n:
 * receive the command that moves the history file.
 *
 * gdb's default history file is ".gdb_history" in the folder it started in,
 * which is the empty debug folder: a user who turned history saving on would
 * lose his per-project history there.  The session asks gdb where the file
 * is and, when the answer names the debug folder, sends the second command.
 * Return: 0, or -1 for a plan that is not a gdb one starting apart, or a
 * folder whose path gdb cannot be given safely (a control character), or
 * when @fix_n is too small for the command: a buffer of E_D_REQ_CMD_MAX
 * bytes always holds it.
 */
int wpe_startplan_history_lines(const WpeStartPlan *p, char *ask, size_t ask_n, char *fix,
                                size_t fix_n)
{
 const startplan_row *row = p ? p->row : NULL;
 const char *question;

 if (!row || !startplan_row_apart(row) || !p->program_dir)
  return -1;
 if (row->load != STARTPLAN_LOAD_GDB && row->load != STARTPLAN_LOAD_MI)
  return -1;
 question = STARTPLAN_HISTORY_ASK;
 if (row->load == STARTPLAN_LOAD_MI)
  question = STARTPLAN_MI_HISTORY_ASK;
 if (startplan_copy_text(ask, ask_n, question) < 0)
  return -1;
 return startplan_history_fix_line(row, p, fix, fix_n);
}

/**
 * startplan_lines_present - Does the plan hold these lines, in order?
 * @p: the plan; @l: the lines.
 * Return: 1 when every line is there, each kind in the order it was made.
 */
static int startplan_lines_present(const WpeStartPlan *p, const startplan_lines *l)
{
 int in = 0, word = 0, init = 0, i;

 for (i = 0; i < l->n; i++)
 {
  const char *text = l->text[i];

  if (l->kind[i] == STARTPLAN_LK_INPUT)
  {
   while (in < p->ninput && strcmp(p->input[in].text, text) != 0)
    in++;
   if (in++ >= p->ninput)
    return 0;
  }
  else if (l->kind[i] == STARTPLAN_LK_WORD)
  {
   while (word < p->nword && strcmp(p->word[word].text, text) != 0)
    word++;
   if (word++ >= p->nword)
    return 0;
  }
  else if (l->kind[i] == STARTPLAN_LK_INIT)
  {
   while (init < p->ninit && strcmp(p->init[init].text, text) != 0)
    init++;
   if (init++ >= p->ninit)
    return 0;
  }
  else if (!p->launch_cwd || strcmp(p->launch_cwd, text) != 0)
   return 0;
 }
 return 1;
}

/**
 * startplan_apart_lines_breach - Are the row's pin and move lines in the plan?
 * @p: the plan; @row: its row; @lines: started lines, left holding what was
 * made (the caller frees them).
 * Return: the reason they are not, or NULL when every one is there.
 */
static const char *startplan_apart_lines_breach(const WpeStartPlan *p, const startplan_row *row,
                                                startplan_lines *lines)
{
 if (startplan_lines_of(p, row, startplan_base(p), lines) < 0)
  return lines->nomem ? WPE_STARTPLAN_REFUSE_DEBUG_MEMORY : WPE_STARTPLAN_REFUSE_DEBUG_PIN;
 if (!startplan_lines_present(p, lines))
  return WPE_STARTPLAN_REFUSE_DEBUG_PIN;
 return NULL;
}

/**
 * startplan_apart_breach - Does this plan start a debugger the way its row
 * forbids?
 * @p: the plan.
 *
 * A row that starts apart needs the plan's working folder to be one the owner
 * made, and every pin and move line of the row in the plan, in order.  Nothing
 * here reads what was listed: containment does not depend on the listing.
 * Return: the reason, or NULL when the plan is fine (every row that does not
 * start apart, and every plan that is not a debugger's).
 */
static const char *startplan_apart_breach(const WpeStartPlan *p)
{
 const startplan_row *row;
 startplan_lines lines;
 const char *why;

 if (p->contain_refused)
  return p->contain_refused;
 if (p->kind != WPE_START_DEBUGGER && p->kind != WPE_START_DEBUG_ADAPTER)
  return NULL;
 row = startplan_row_of(p);
 if (!row || !startplan_row_apart(row))
  return NULL;
 if (!p->cwd || !startplan_is_debug_dir(p->cwd))
  return WPE_STARTPLAN_REFUSE_DEBUG_CWD;
 startplan_lines_start(&lines, row);
 why = startplan_apart_lines_breach(p, row, &lines);
 startplan_lines_reset(&lines);
 return why;
}

/**
 * plan_debugger_apart - Rule 11: a debugger that starts apart does.
 * @p: the plan.
 * Return: 0, or -1 with the plan refused.
 */
static int plan_debugger_apart(WpeStartPlan *p)
{
 const char *why = startplan_apart_breach(p);

 if (!why)
  return 0;
 p->verdict = WPE_PLAN_REFUSED;
 p->refused = why;
 return -1;
}

/**
 * startplan_named - Is this path a file of that name?
 */
static int startplan_named(const char *path, const char *name)
{
 return strcmp(startplan_last_name(path), name) == 0;
}

/**
 * startplan_load_input - Put one input line of what Run it loads at @at, with
 * what its refusal means and the start-up file it comes from.
 * @p: the plan; @at: the place in the input list; @text: the line;
 * @outcome: WPE_REFUSAL_*; @file: the file as the box lists it, or NULL.
 * Return: 0, or -1 out of memory.
 */
static int startplan_load_input(WpeStartPlan *p, int at, const char *text, int outcome,
                                const char *file)
{
 if (startplan_insert(&p->input, &p->ninput, at, text, WPE_WORD_TEXT, WPE_FROM_EDITOR) < 0)
  return -1;
 p->input[at].on_refusal = outcome;
 if (!file)
  return 0;
 p->input[at].file = startplan_dup(file);
 return p->input[at].file ? 0 : -1;
}

/**
 * startplan_load_at - Put one load line at the next place of its list.
 * @p: the plan; @l: the line made; @in/@word: where the next input and word go;
 * @outcome: what a refusal of an input line means (WPE_REFUSAL_*); @file: the
 * start-up file the line reads, as the box lists it, or NULL.
 * Return: 0, or -1.
 */
static int startplan_load_at(WpeStartPlan *p, const startplan_lines *l, int *in, int *word,
                             int outcome, const char *file)
{
 int i, rc;

 for (i = 0; i < l->n; i++)
 {
  if (l->kind[i] == STARTPLAN_LK_INPUT)
   rc = startplan_load_input(p, p->load_at + (*in)++, l->text[i], outcome, file);
  else if (l->kind[i] == STARTPLAN_LK_WORD)
   rc = startplan_insert(&p->word, &p->nword, p->load_word_at + (*word)++, l->text[i],
                         WPE_WORD_OPTION, WPE_FROM_EDITOR);
  else
   rc = startplan_apply_line(p, l->kind[i], l->text[i], outcome);
  if (rc < 0)
   return -1;
 }
 return 0;
}

/**
 * startplan_gdb_admit - The lines that let gdb load a script, in the form the
 * row's channel carries them.
 * @row: the row; @path: the script's path, or the program's; @l: receives them.
 * Return: 0, or -1 when the path cannot be given safely.
 */
static int startplan_gdb_admit(const startplan_row *row, const char *path, startplan_lines *l)
{
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX], quoted[E_D_REQ_CMD_MAX];

 if (wpe_startplan_gdb_safe_path_arg(arg, sizeof arg, path) < 0)
  return -1;
 snprintf(cmd, sizeof cmd, "add-auto-load-safe-path %s", arg);
 if (row->load == STARTPLAN_LOAD_GDB_DAP)
  return startplan_lines_gdb_word(l, STARTPLAN_IEX, cmd);
 if (row->load == STARTPLAN_LOAD_MI)
 {
  if (startplan_mi_quote(quoted, sizeof quoted, cmd) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_INPUT, "-interpreter-exec console ", quoted);
 }
 return startplan_lines_add(l, STARTPLAN_LK_INPUT, cmd, NULL);
}

/**
 * startplan_gdb_source - The line that makes gdb run the folder's .gdbinit.
 * @row: the row; @path: the file; @l: receives it.
 *
 * A .gdbinit runs before the program loads, as in stock gdb.
 * Return: 0, or -1 when the path cannot be given safely.
 */
static int startplan_gdb_source(const startplan_row *row, const char *path, startplan_lines *l)
{
 char arg[E_D_REQ_CMD_MAX], cmd[E_D_REQ_CMD_MAX], quoted[E_D_REQ_CMD_MAX];

 if (wpe_startplan_gdb_arg(arg, sizeof arg, path, WPE_GDB_ARG_RAW) < 0)
  return -1;
 if (row->load == STARTPLAN_LOAD_GDB_DAP)
 {
  if (startplan_lines_add(l, STARTPLAN_LK_WORD, STARTPLAN_IX, NULL) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_WORD, arg, NULL);
 }
 snprintf(cmd, sizeof cmd, "source %s", arg);
 if (row->load == STARTPLAN_LOAD_MI)
 {
  if (startplan_mi_quote(quoted, sizeof quoted, cmd) < 0)
   return -1;
  return startplan_lines_add(l, STARTPLAN_LK_INPUT, "-interpreter-exec console ", quoted);
 }
 return startplan_lines_add(l, STARTPLAN_LK_INPUT, cmd, NULL);
}

/**
 * startplan_load_gdb_lines - What Run it loads of one file for a gdb row,
 * made through @lines.
 * @p: the plan; @row: its row; @s: the listed path; @in/@word: positions;
 * @lines: started lines, left holding the last made (the caller frees them).
 * Return: 0, or -1 when a path cannot be given safely.
 */
static int startplan_load_gdb_lines(WpeStartPlan *p, const startplan_row *row,
                                    const WpeStartPath *s, int *in, int *word,
                                    startplan_lines *lines)
{
 char real[WPE_STARTPLAN_PATH_MAX];
 int i;

 if (s->embedded)
 {
  for (i = 0; i < s->nadmit; i++)
  {
   startplan_lines_reset(lines);
   if (startplan_gdb_admit(row, s->admit[i], lines) < 0 ||
       startplan_load_at(p, lines, in, word, WPE_REFUSAL_STOPS, NULL) < 0)
    return -1;
  }
  return 0;
 }
 if (wpe_startplan_resolve(s->path, startplan_base(p), real, sizeof real) < 0)
  return -1;
 startplan_lines_reset(lines);
 if (startplan_gdb_admit(row, real, lines) < 0 ||
     startplan_load_at(p, lines, in, word, WPE_REFUSAL_STOPS, NULL) < 0)
  return -1;
 if (!startplan_named(real, STARTPLAN_GDBINIT))
  return 0;
 startplan_lines_reset(lines);
 if (startplan_gdb_source(row, real, lines) < 0)
  return -1;
 return startplan_load_at(p, lines, in, word, WPE_REFUSAL_SAID, s->path);
}

/**
 * startplan_load_gdb - What Run it loads of one file for a gdb row.
 * @p: the plan; @row: its row; @s: the listed path; @in/@word: positions.
 *
 * A script the program carries is admitted by the paths gdb will check for it;
 * a script beside the program by its own path; a .gdbinit is admitted and then
 * run.
 * Return: 0, or -1 when a path cannot be given safely.
 */
static int startplan_load_gdb(WpeStartPlan *p, const startplan_row *row, const WpeStartPath *s,
                              int *in, int *word)
{
 startplan_lines lines;
 int rc;

 startplan_lines_start(&lines, row);
 rc = startplan_load_gdb_lines(p, row, s, in, word, &lines);
 startplan_lines_reset(&lines);
 return rc;
}

/**
 * startplan_pdbrc_line_sendable - Can this .pdbrc line be sent to pdb on its own?
 * @line: one line of the file.
 *
 * Every line is offered: what pdb answers to it decides, at the start, line by
 * line (a commands block is sent with its end, a line pdb reads from the
 * terminal stops the start there).  A line is never longer than a command: a
 * start-up file is read whole only up to WPE_STARTPLAN_READS_MAX bytes, which
 * is under a command's length (checked at the top of this section), so the
 * length test below only guards that arithmetic.
 * Return: 1 when it can.
 */
static int startplan_pdbrc_line_sendable(const char *debugger, const char *line)
{
 return e_d_req_cmd_fits(debugger, line);
}

/**
 * startplan_pdbrc_add - Add one command of a .pdbrc to the plan's input.
 * @p: the plan; @command: the command, no ";;" in it unless it is an alias.
 * @in: how many load lines were added so far; @file: the .pdbrc as listed.
 * Return: 0, or -1 when it cannot be sent (p->load_refused says which kind)
 * or does not fit.
 */
static int startplan_pdbrc_add(WpeStartPlan *p, const char *command, int *in, const char *file)
{
 if (!startplan_pdbrc_line_sendable(p->row->key, command))
 {
  p->load_refused = WPE_STARTPLAN_LOAD_REFUSED_PDBRC;
  return -1;
 }
 if (!wpe_startplan_line_ok(command))
  return -1;
 return startplan_load_input(p, p->load_at + (*in)++, command, WPE_REFUSAL_SAID, file);
}

/**
 * startplan_pdbrc_is_alias - Is this the line that defines an alias?
 * @line: one line of the file.
 *
 * pdb leaves an alias's ";;" for the alias's own expansion.
 */
static int startplan_pdbrc_is_alias(const char *line)
{
 const char *word = line + strspn(line, " \t");
 size_t n = strlen(STARTPLAN_PDB_ALIAS);

 return strncmp(word, STARTPLAN_PDB_ALIAS, n) == 0 &&
        (word[n] == '\0' || word[n] == ' ' || word[n] == '\t');
}

/**
 * startplan_pdbrc_line - Add the commands of one .pdbrc line.
 * @p: the plan; @line: the line; @in: how many load lines were added so far.
 *
 * pdb runs the parts of a line cut at ";;" one after the other, so each part
 * is sent as a command of its own.  The first part is trimmed at its end and the rest
 * at its start, as pdb does; a ";;" at the very start of the line, an alias
 * and an empty part are left whole or dropped as pdb leaves them.
 * Return: 0, or -1 as startplan_pdbrc_add.
 */
static int startplan_pdbrc_line(WpeStartPlan *p, const char *line, int *in, const char *file)
{
 char part[E_D_REQ_CMD_MAX];
 const char *marker;
 size_t len;

 while (line && *line)
 {
  marker = strstr(line, STARTPLAN_PDB_SPLIT);
  if (!marker || marker == line || startplan_pdbrc_is_alias(line))
   return startplan_pdbrc_add(p, line, in, file);
  len = (size_t)(marker - line);
  while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t'))
   len--;
  memcpy(part, line, len);
  part[len] = '\0';
  if (startplan_pdbrc_add(p, part, in, file) < 0)
   return -1;
  line = marker + strlen(STARTPLAN_PDB_SPLIT);
  line += strspn(line, " \t");
 }
 return 0;
}

/**
 * startplan_pdbrc_line_end - Where the .pdbrc line at @line ends.
 * @line: the start of a line; @next: set to where the next line starts, or
 * NULL at the end of the text.
 *
 * pdb reads the file as text with universal newlines, so a line ends at LF,
 * at CR LF and at a lone CR.  Every check of a line is made on what this
 * leaves, so a file written with CR LF is judged as the same file with LF.
 * Return: the length of the line, its line end not counted.
 */
static size_t startplan_pdbrc_line_end(const char *line, const char **next)
{
 size_t len = strcspn(line, "\r\n");

 if (line[len] == '\0')
  *next = NULL;
 else if (line[len] == '\r' && line[len + 1] == '\n')
  *next = line + len + 2;
 else
  *next = line + len + 1;
 return len;
}

/**
 * startplan_load_pdb - Send a .pdbrc's lines one by one: pdb has no source.
 * @p: the plan; @s: the listed .pdbrc.
 *
 * Blank lines and comments are left out, as pdb leaves them, also when they
 * are indented: typed at pdb's prompt, a line of blanks would repeat the
 * command before it.  A line pdb cannot be given alone makes Run it
 * unavailable, and p->load_refused says which kind.  @one holds any line of a
 * file that was read (WPE_STARTPLAN_READS_MAX bytes at most).
 * Return: 0, or -1 when a line holds a control character or cannot be sent.
 */
static int startplan_load_pdb(WpeStartPlan *p, const WpeStartPath *s, int *in)
{
 const char *line = s->content, *next, *first;
 char one[E_D_REQ_CMD_MAX];
 size_t len;

 while (line && *line)
 {
  len = startplan_pdbrc_line_end(line, &next);
  if (len >= sizeof one)
   return -1;
  memcpy(one, line, len);
  one[len] = '\0';
  line = next;
  first = one + strspn(one, " \t");
  if (first[0] == '\0' || first[0] == STARTPLAN_PDBRC_COMMENT)
   continue;
  if (startplan_pdbrc_line(p, one, in, s->path) < 0)
   return -1;
 }
 return 0;
}

/**
 * startplan_load_other_lines - What Run it loads of one listed file for lldb's
 * adapter and jdb, made through @lines.
 * @p: the plan; @row: its row; @s: the path; @in/@word: positions;
 * @lines: started lines, left holding what was made (the caller frees them).
 * Return: 0, or -1 when its path cannot be given safely.
 */
static int startplan_load_other_lines(WpeStartPlan *p, const startplan_row *row,
                                      const WpeStartPath *s, int *in, int *word,
                                      startplan_lines *lines)
{
 char real[WPE_STARTPLAN_PATH_MAX], arg[E_D_REQ_CMD_MAX];

 if (wpe_startplan_resolve(s->path, startplan_base(p), real, sizeof real) < 0)
  return -1;
 if (row->load == STARTPLAN_LOAD_LLDB_DAP)
 {
  if (wpe_startplan_lldb_source_arg(arg, sizeof arg, real) < 0)
   return -1;
  if (startplan_lines_add(lines, STARTPLAN_LK_INIT, "command source ", arg) < 0)
   return -1;
 }
 else if (row->load == STARTPLAN_LOAD_JDB)
 {
  if (wpe_startplan_jdb_read_arg(arg, sizeof arg, real) < 0)
   return -1;
  if (startplan_lines_add(lines, STARTPLAN_LK_INPUT, "read ", arg) < 0)
   return -1;
 }
 return startplan_load_at(p, lines, in, word, WPE_REFUSAL_SAID, s->path);
}

/**
 * startplan_load_one - What Run it loads of one listed file.
 * @p: the plan; @row: its row; @s: the path; @in/@word: positions.
 * Return: 0, or -1 when its path cannot be given safely.
 */
static int startplan_load_one(WpeStartPlan *p, const startplan_row *row, const WpeStartPath *s,
                              int *in, int *word)
{
 startplan_lines lines;
 int rc;

 if (row->load == STARTPLAN_LOAD_PDB)
  return startplan_load_pdb(p, s, in);
 if (row->load == STARTPLAN_LOAD_GDB || row->load == STARTPLAN_LOAD_MI ||
     row->load == STARTPLAN_LOAD_GDB_DAP)
  return startplan_load_gdb(p, row, s, in, word);
 startplan_lines_start(&lines, row);
 rc = startplan_load_other_lines(p, row, s, in, word, &lines);
 startplan_lines_reset(&lines);
 return rc;
}

/**
 * wpe_startplan_load_lines - Add what Run it does: load the listed files by
 * the editor's own command.
 * @p: the plan the box showed, its start-up files listed.
 *
 * Each listed file's lines go after the move and before the program's load,
 * so a .gdbinit runs before the program loads as in stock gdb.  The user's own
 * plan ("Use mine") is the same plan without this call.  Called once; for a
 * row that does not start apart it adds nothing, since that debugger still
 * reads the files itself.
 * Return: the number of lines added, or -1 when a listed file's path cannot
 * be given to the debugger safely: Run it is then not offered, and
 * p->load_refused says why.
 */
int wpe_startplan_load_lines(WpeStartPlan *p)
{
 const startplan_row *row;
 int before, i, in = 0, word = 0;

 if (!p || !(row = p->row) || p->loaded || !startplan_row_apart(row))
  return 0;
 p->loaded = 1;
 before = p->ninput + p->nword + p->ninit;
 for (i = 0; i < p->npath; i++)
 {
  if (p->path[i].role != WPE_PATH_READS)
   continue;
  if (startplan_load_one(p, row, &p->path[i], &in, &word) < 0)
  {
   if (!p->load_refused)
    p->load_refused = WPE_STARTPLAN_LOAD_REFUSED;
   return -1;
  }
 }
 free(p->text);
 p->text = NULL;
 return p->ninput + p->nword + p->ninit - before;
}
