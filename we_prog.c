/* we_prog.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "we_utf8.h"
#include "WeExpArr.h"
#include "we_ai.h"       /* AI assistant entry point (guarded by WPE_AI) */
#include "we_buffer.h"
#include "we_click.h"
#include "we_errpat.h"
#include "we_lineend.h"
#include "we_progname.h"
#include "we_startcmd.h"
#include "we_startplan.h"
#include "we_testdump.h"
#include "we_testseam.h"
#include "we_waitline.h"
#include "we_progrow.h"
#include "we_asktext.h"
#include "we_pmsg.h"
#include "we_layout.h"
#include "we_optline.h"  /* a text of the project file is written as one line or not at all */
#include "we_child.h"    /* wpe_child_process_exists: is the editor that left a side file gone */
#include "we_fmt.h"
#include "we_endwork.h"
#include "we_seen.h"     /* are two files of a project one */
#include "we_headers.h"
#include "we_far.h"     /* a source's folder is asked before the file is read */
#include "we_javasrc.h"

#ifdef PROG

#include <time.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/ioctl.h>     /* TIOCSCTTY: pulled in transitively on glibc, explicit on the BSDs */
#include <signal.h>
#include <poll.h>
#include <errno.h>
#include "we_fdloop.h"
#include "we_childsig.h"
#include <stdint.h>

int e_run_sh(FENSTER *f);
char *e_prj_dir(void);
static void e_prj_anchor_path(void);
static void e_prj_forget_told(void);
static char *e_prj_fgets(char *buf, int size, FILE *fp);
int e_make_library(char *library, char *ofile, FENSTER *f,
                   e_build_cont done, void *data);
int e_p_exec(FENSTER *f, PIC *pic, e_build_cont done, void *data);
struct dirfile **e_make_prj_opt(FENSTER *f);

/** What the user answered when the project's file is not the one the editor
    holds: write or read it (YES), leave it alone (NO), or keep things as
    they are (CANCEL: Esc or the Cancel button). */
typedef enum {
 E_PRJ_ANSWER_YES,
 E_PRJ_ANSWER_NO,
 E_PRJ_ANSWER_CANCEL
} PrjAnswer;

/** A question about the project's file, as the caller shapes it: @closing
    is set by the path that closes the project's window, whose No closes it
    without writing; @answer receives what the user answered. */
typedef struct {
 int       closing;
 PrjAnswer answer;
} PrjAsk;

static struct dirfile **e_make_prj_opt_read(FENSTER *f, WpeReadOutcome *why, PrjAsk *ask);
static FILE *e_prj_read_open(FENSTER *f, WpeReadOutcome *why, PrjAsk *ask);
static void e_prj_hold_forget(void);

int wfildes[2], efildes[2];
char *wfile = NULL, *efile = NULL;

struct e_s_prog e_s_prog = {  NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL, NULL, 0, 0};

struct e_prog e_prog = {  0, NULL, NULL, NULL, NULL, NULL  };

const char *e_get_start_symbol(void)
{
 if (e_s_prog.start_symbol && e_s_prog.start_symbol[0])
  return e_s_prog.start_symbol;
 return "main";
}

/* One row of the error list.  x is the compiler's 1-based column (0 when it
   names none), y the Messages row Enter on which selects the entry (the
   first row of an include chain that leads to it), row the Messages row the
   entry was read from, kind what the compiler called it, colunit what x
   counts (E_COL_UNIT_*). */
/* dir: the folder a relative @file is named from, or NULL */
struct ERR_LI  {  char *file, *text, *srch, *dir, *chosen;  int x, y, line, row, kind, colunit, others, told;  } *err_li = NULL;
/* What a compiler's column counts: display columns (gcc 11 and later) or
   bytes of the line (clang, gcc before 11, gcc told to). */
#define E_COL_UNIT_DISPLAY 0
#define E_COL_UNIT_BYTE    1
#define E_COL_UNIT_UNKNOWN 2
/* What a row of the error list is; both are counted when a build ends. */
#define E_ROW_ERROR   0
#define E_ROW_WARNING 1
/* A row make wrote about its own recipe ("make: *** [Makefile:3: all] Error
   1"): a stop of the walk, since it names the recipe's line, but not an
   error of the user's code, so the count leaves it out. */
#define E_ROW_MAKE    2
int err_no, err_num;
/* Whether a row of the current error list has been shown yet.  A new list
   (a compile, an agent changeset, a Multi-file accept) starts unwalked: the
   first Alt-T then shows its first row and the first Alt-V its last, in the
   list's order, wherever the cursor happens to be. */
static int err_walked;

int e__project = 0, e_argc, e_p_l_comp;
int e_prj_select_pending = 0;
int e_prj_new_pending = 0;
char **e_arg = NULL;
char *e__arguments = NULL;
/* The project's library, kept whole on the heap: LIBNAME is a path, and the
   80 bytes that held it cut it on Save. */
static char *e_prj_library_text;

/**
 * e_prj_library - The project's library, "" when it has none.
 *
 * Project-Options shows it and Save writes it back to the .prj, so what the
 * user typed or the file held is what comes back, at any length.
 * Return: the library's path; never NULL.
 */
static char *e_prj_library(void)
{
 if (!e_prj_library_text)
  e_prj_library_text = WpeStrdup("");
 return(e_prj_library_text ? e_prj_library_text : (char *)"");
}

/**
 * e_prj_library_set - Keep @path as the project's library.
 * @path: its path, or "" for none.
 *
 * Without memory the library stays as it was.
 */
static void e_prj_library_set(const char *path)
{
 char *copy = wpe_path_dup(path);

 if (!copy)
  return;
 free(e_prj_library_text);
 e_prj_library_text = copy;
}
int e_save_pid;
struct dirfile **e_p_df;

extern BUFFER *e_p_m_buffer;
#ifdef DEBUGGER
extern int e_d_swtch;
#endif

/********************************************************/   
/**** defs for breakpoints and watches manipulations ****/
/*** breakpoints ***/
extern int e_d_nbrpts;
extern char ** e_d_sbrpts;
extern int * e_d_lbrpts;

/*** watches ***/
extern int e_d_nwtchs;
extern char ** e_d_swtchs;
extern int * e_d_nrwtchs;

/* Shared program-output capture (we_debug.c) -- feeds the Alt-F5 User Screen. */
extern void e_d_prog_output_add(char *, int);
extern void e_d_prog_output_reset(void);

/********************************************************/

char *gnu_intstr = "${?*:warning:}${FILE}:${LINE}:${COLUMN}:*";
/* a68g's message: the echoed source line, which starts with its number, the
   row that marks the spots under it, then one "a68g: " row for each spot.
   Only the last says whether it is a warning, and it names the file when
   that is one the program reads. */
#define A68G_INTSTR "${?*:: warning: }${LINE} *\n *\na68g: [a-z]*\na68g: ${FILE}: *"
char *cc_intstr = "${?*:warning:}\"${FILE}\", line ${LINE}:* at or near * \"${COLUMN=AFTER}\"";
char *pc_intstr = "${?0:e}${?0:w}${?0:s}*:*:* * ${FILE}:\n\n* ${LINE}  ${CMPTEXT}\n*-------\
${COLUMN=PREVIOUS?^+14}\n[EWew] * line*";


char *e_prj_window_title(void)
{
 char buf[128];

 if (e_prog.project && e_prog.project[0])
 {
  const char *base = strrchr(e_prog.project, '/');
  base = base ? base + 1 : e_prog.project;
  snprintf(buf, sizeof(buf), "Project: %s", base);
  return WpeStrdup(buf);
 }
 return WpeStrdup("Project");
}

const char *e_prj_status_label(void)
{
 static char sbuf[128];

 if (e__project && e_prog.project && e_prog.project[0])
 {
  const char *base = strrchr(e_prog.project, '/');
  base = base ? base + 1 : e_prog.project;
  snprintf(sbuf, sizeof(sbuf), "Project: %s", base);
  return sbuf;
 }
 return NULL;
}

/* The two messages of e_p_msg that take a value; the table and the call that
   writes them read the same literal, so the compiler checks both. */
#define E_P_RETCODE_FMT  "Return-Code: %d"
#define E_P_NO_CFILE_FMT "no compiler entry for %s; add one in Options > Compiler"

char *e_p_msg[] = {
 "Not a C - File",
 "Can\'t open Pipe",
 "Error in Process",
 "Error in Pipe\n Pipe Nr.: %d\n",
 "Error at Command: ",
 E_P_RETCODE_FMT,        /*   Number 5   */
 E_P_NO_CFILE_FMT,
 "No Compiler specified",
 "No Files to compile",
 "No Project-Window",
};


extern int e_lsp_ui_key(FENSTER *f);   /* Alt-Q prefix (direct/menu), in we_debug.c */
extern int e_lsp_ui_menu(FENSTER *f);  /* LSP action menu, defined in we_debug.c */
extern int e_lsp_ui_direct(FENSTER *f, int action);   /* a language-server action on its own key */

int e_prog_switch(FENSTER *f, int c)
{
 int action = wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_PROGRAM);

 switch (action)
 {
  case WPE_ACT_RUN:
   e_run(f);
   break;
  case WPE_ACT_LSP_DEFINITION:
  case WPE_ACT_LSP_REFERENCES:
  case WPE_ACT_LSP_RENAME:
  case WPE_ACT_LSP_COMPLETE:
  case WPE_ACT_LSP_FORMAT:
  case WPE_ACT_LSP_OUTLINE:
  case WPE_ACT_LSP_WORKSPACE_SYMBOLS:
  case WPE_ACT_LSP_SIGNATURE:
  case WPE_ACT_LSP_CODE_ACTIONS:
   e_lsp_ui_direct(f, action);   /* the Modern style's single keys for what Alt-Q letters do */
   break;
  case WPE_ACT_PROJECT_WINDOW:   /* Ctrl-B: the same command as Window > Project */
   e_show_project(f);
   break;
  case WPE_ACT_LSP_PREFIX:   /*  language-server prefix: the letter after it runs
                                 the action directly (silent, no flicker); ? (or any
                                 unknown key) opens the menu; ESC cancels. */
   e_lsp_ui_key(f);
   break;
  case WPE_ACT_LSP_MENU:     /*  click on the bottom-bar entry -> open the menu */
   e_lsp_ui_menu(f);
   break;
  case WPE_ACT_MAKE:
   e_p_make(f);
   break;
  case WPE_ACT_COMPILE:
   e_compile(f);
   break;
  case WPE_ACT_INSTALL:
   e_install(f);
   break;
  case WPE_ACT_EXEC_MAKE:
   e_exec_make(f);
   break;
#ifdef WPE_AI
  case WPE_ACT_AI_PREFIX:    /*  AI assistant prefix (Alt-A, the Assistant's letter; Alt-G
                                 stays Go to Line in every mode, so the assistant never
                                 shadows an editing key).  The bar entry reads "Alt-A AI". */
   e_ai_ui_key(f);
   break;
  case WPE_ACT_AI_MENU:      /*  click on the "Alt-A AI" bottom-bar entry: the same door as
                                 Alt-A, so the first-use notice is shown once, whichever
                                 way the user came in */
   e_ai_ui_key(f);
   break;
#endif
  case WPE_ACT_NEXT_ERROR:
   e_next_error(f);
   break;
  case WPE_ACT_PREV_ERROR:
   e_previous_error(f);
   break;
#ifdef DEBUGGER
  case WPE_ACT_DEBUG_PREFIX:   /*  the debugger's prefix */
   e_deb_inp(f);
   break;
  default:
   return(e_debug_switch(f, c));
#else
  default:
   return(c);
#endif
 }
 return(0);
}

/* e_build_dir - the directory a build/run/debug action must execute in, as a
   malloc'd ABSOLUTE path the caller FREEs (or NULL = keep the current CWD).
   xwpe historically never chdir()'d, so a forked compiler/make/program/debugger
   inherited the directory the shell launched wpe from; opening a file elsewhere
   (`cd /x; wpe sub/main.c`) then built/ran/debugged the wrong thing.  The action
   must happen where the code lives:
     - project mode (.prj open): the directory holding the .prj, so the project's
       Makefile and project-relative flags resolve;
     - otherwise:                the active file's own directory (f->dirct).
   A relative .prj path is taken from the current directory (e_prj_dir).
   Returns NULL when no target can be derived (no file dir) -- the caller then
   leaves the CWD untouched, exactly the pre-1.6.5 behaviour.
   Exposed (non-static) so the debugger launcher in we_debug.c shares the same
   directory policy. */
char *e_build_dir(FENSTER *f)
{
 if (e_project_is_open())
 {
  char *d = e_prj_dir();

  if (d)
   return(d);
 }
 if (f && f->dirct && f->dirct[0])
  return(WpeStrdup(f->dirct));
 return(NULL);
}

/** The folder a project name typed in Project Options was typed in; NULL
    while the name in force is one the editor started with. */
static char *e_prj_named_in;

/** e_prj_named_here - The project's name was just typed: it names a file of
    the folder the user is in, also after he browses elsewhere. */
static void e_prj_named_here(void)
{
 char cwd[WPE_PATH_SIZE];

 if (e_prj_named_in)
  FREE(e_prj_named_in);
 e_prj_named_in = getcwd(cwd, sizeof cwd) ? WpeStrdup(cwd) : NULL;
}

/**
 * e_prj_path - Where the open project's file is, whatever folder the editor
 * is in now.
 *
 * What the user gets: a project named by a relative name (your options, the
 * folder's xwperc, Project Options) stays that file after the File Manager
 * has moved.  A name from the options is read from the folder the editor
 * was started in, a typed one from the folder it was typed in.  The stored
 * name stays as it is: Options > Save writes it back as the user gave it.
 * Return: a new string the caller frees ("" when no project is named), or
 * NULL when out of memory.
 */
char *e_prj_path(void)
{
 const char *from = e_prj_named_in ? e_prj_named_in : e_opt_launch_dir();

 if (!e_prog.project)
  return(WpeStrdup(""));
 if (!e_prog.project[0] || e_prog.project[0] == DIRC || !from)
  return(WpeStrdup(e_prog.project));
 return(e_mkfilename((char *)from, e_prog.project));
}

/**
 * e_prj_dir - The directory that holds the open project's .prj file.
 *
 * A project builds there whatever directory the editor is in: "wpe
 * proj/p.prj" from the parent finds the project's sources.
 * Return: a new absolute path the caller frees, or NULL.
 */
char *e_prj_dir(void)
{
 char *path, *slash, *dir;

 if (!e_prog.project || !e_prog.project[0] || !(path = e_prj_path()))
  return(NULL);
 slash = strrchr(path, DIRC);
 if (!slash)
 {
  FREE(path);
  return(NULL);
 }
 if (slash == path)
  slash++;                      /* a project in the root directory */
 *slash = '\0';
 dir = WpeStrdup(path);
 FREE(path);
 return(dir);
}

/**
 * e_prj_anchor_path - Make the open project's path absolute.
 *
 * A project build changes into the project's directory before it reads
 * the .prj file; a relative path would no longer lead to it there.
 */
static void e_prj_anchor_path(void)
{
 char *path;

 if (!e_prog.project || !e_prog.project[0] || e_prog.project[0] == DIRC)
  return;
 path = e_prj_path();
 if (!path)
  return;
 if (path[0] != DIRC)
 {
  FREE(path);
  return;
 }
 /* A project the user chose himself stays his once its path is absolute. */
 if (e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, "Project", e_prog.project) == WPE_FROM_USER)
  e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "Project", path);
 FREE(e_prog.project);
 e_prog.project = path;
}

/* e_build_pushd - switch the process CWD to e_build_dir(f) before forking a
   build/run tool, stashing the old CWD in `saved` (size n).  The CWD is kept
   changed across the whole action (compile/make/run) on purpose: relative
   output paths (e.g. exedir="."), the up-to-date stat() checks, and the error
   paths the tool reports all resolve against it.  Returns 1 if it changed the
   CWD (pair with e_build_popd), 0 if it left it untouched (no target dir, or
   getcwd/chdir failed -> the tool runs in the inherited CWD, as before). */
static int e_build_pushd(FENSTER *f, char *saved, size_t n)
{
 char *dir = e_build_dir(f);
 int ok;

 if (!dir)
  return(0);
 if (!getcwd(saved, n))
 {
  FREE(dir);
  return(0);
 }
 ok = (chdir(dir) == 0);
 FREE(dir);
 return(ok ? 1 : 0);
}

/* e_build_popd - restore the CWD saved by e_build_pushd once the action and its
   error handling are done. */
static void e_build_popd(char *saved)
{
 if (chdir(saved) != 0)
  return; /* the saved directory vanished mid-action; nothing safe to do */
}

int e_check_c_file_w(FENSTER *fw);
static void e_make_multifile_hint(FENSTER *f);
static void e_p_set_compiled_source(const char *name);
static char *e_p_compiled_source;   /* the source this editor's build compiles */

/* What the status row says for a row that two project files could be. */
#define E_ERR_OTHERS_SAY "other files of the project have this name"
/* The same, after the count of a build, which a narrow screen must keep. */
#define E_ERR_OTHERS_SHORT "name not unique"
static int e_build_chain_begin(FENSTER *f, e_build_cont done, void *data);
static void e_build_chain_end(FENSTER *f, int result, void *data);

/* What the command that asked for this build wants the user's word for before
   the first child starts (e_p_make_then); used once. */
static e_build_ask g_build_ask;
static char g_build_src[WPE_PATH_SIZE];   /* the file this build is for, whole; "" for a project */

/**
 * e_build_ask_first - Ask what the command behind this build needs, now.
 * @f: the source window; the build's own plan is agreed.
 *
 * What the user gets: Ctrl-F9 and the debugger show what they will start while
 * his finger is still on the key, not minutes later over whatever he does
 * then; and a No costs no build.
 * Return: 0 to build, -1 when he said no.
 */
static int e_build_ask_first(FENSTER *f)
{
 e_build_ask ask = g_build_ask;
 int ret;

 g_build_ask = NULL;
 if (!ask)
  return(0);
 e_startplan_ahead(1);
 ret = ask(f);
 e_startplan_ahead(0);
 return(ret);
}

/**
 * e_build_file_window - The window of the file this build is for.
 * @cn: the desktop.
 * Return: the window, or NULL when it was closed or the build is a project's.
 */
static FENSTER *e_build_file_window(ECNT *cn)
{
 int i;

 for (i = cn->mxedt; i > 0 && g_build_src[0]; i--)
  if (e_window_is_path(cn->f[i], g_build_src, 1))
   return(cn->f[i]);
 return(NULL);
}

/**
 * e_p_source_window - The window a build is about: its file's own window, else
 * the topmost one that is not the Messages pane.
 * @cn: the desktop.
 *
 * Another file opened while the build runs is never linked or run in its place.
 *
 * A build step ends with Messages on top, and the user may have moved
 * between windows while it ran, so each step finds the source again rather
 * than keeping a window that may have been closed meanwhile.  The pane is
 * stepped over by what it is and not by the title it carries, so a file the
 * user named "Messages" is the source window the build returns to.
 * Return: the window.
 */
static FENSTER *e_p_source_window(ECNT *cn)
{
 FENSTER *f = e_build_file_window(cn);

 if (f != NULL)
  return(f);
 f = e_window_top_except_pane(cn, WPE_PANE_MESSAGES);
 if (f != NULL)
  return(f);
 return(cn->f[cn->mxedt-1]);
}

static void e_build_step_end_of(FENSTER *f, int result);

/**
 * e_compile_after - The compile of Alt-C has ended: note its object, end the
 * build.
 * @f: the top window; @result: the compile's result; @data: unused.
 */
static void e_compile_after(FENSTER *f, int result, void *data)
{
 (void)data;
 e_build_step_end_of(f, result);
 e_build_chain_end(f, result, NULL);
}

/**
 * e_build_path_silent - Say that @path is on a mount that does not answer.
 * @f: a window of the desktop; @what: the noun; @path: what the build would read.
 * Return: 1 when it is and the user has read so, else 0.
 */
static int e_build_path_silent(FENSTER *f, const char *what, const char *path)
{
 if (path == NULL || !wpe_read_path_silent_asked(path))
  return(0);
 e_say_path_refused(f, what, path, ETIMEDOUT);
 return(1);
}

int e_build_window_silent(FENSTER *f)
{
 char *path;
 int silent;

 if (e_window_pane(f) != WPE_PANE_FILE || !f->dirct || !f->datnam)
  return(0);
 path = e_mkfilename(f->dirct, f->datnam);
 silent = e_build_path_silent(f, "file", path);
 if (path)
  FREE(path);
 return(silent);
}

/** e_build_source_place - The place of the topmost window a compiler entry fits, 0 for none. */
static int e_build_source_place(ECNT *cn)
{
 int i;

 for (i = cn->mxedt; i > 0 && !e_check_c_file_w(cn->f[i]); i--)
  ;
 return(i);
}

/**
 * e_build_source_silent - Is what this build is made of on a mount that does
 * not answer: the open project, else the source?
 * @f: the window the key was pressed in.
 *
 * What the user gets: F9, Alt-C, Ctrl-F9 and the debugger say so in one
 * sentence and he goes on typing, where the first look at the source would
 * sleep in the kernel with every window's text.  It is asked at each key, so
 * F9 builds once the folder answers again.
 * Return: 1 when it is and the user has read so, else 0.
 */
int e_build_source_silent(FENSTER *f)
{
 int i;

 if (e_build_path_silent(f, "folder", e_prog.exedir))
  return(1);
 if (e_project_is_open())
  return(e_build_path_silent(f, "project file", e_prog.project));
 i = e_build_source_place(f->ed);
 return(e_build_window_silent(i > 0 ? f->ed->f[i] : f));
}

/**
 * e_compile - Alt-C: compile the current file without linking, in the
 * background.
 */
int e_compile(FENSTER *f)
{
 if (e_build_source_silent(f) || e_build_chain_begin(f, NULL, NULL))
  return(-1);
 WpeMouseChangeShape(WpeWorkingShape);
 efildes[0] = efildes[1] = -1;
 wfildes[0] = wfildes[1] = -1;
 e_comp(f, e_compile_after, NULL);
 WpeMouseRestoreShape();
 return(0);
}

static void e_p_make_link(ECNT *cn);
static int e_build_source_gone(void);
static void e_build_say_source_gone(void);
static int g_build_chain_cancelled;

/**
 * e_p_make_after_compile - The compile of F9 has ended: link, or stop.
 * @f: the top window; @result: the compile's result; @data: unused.
 */
static void e_p_make_after_compile(FENSTER *f, int result, void *data)
{
 (void)data;
 e_build_step_end_of(f, result);
 if (result)
 {
  e_build_chain_end(f, result, NULL);
  return;
 }
 if (e_build_source_gone())
 {
  /* Closed while it compiled: there is nothing to link, and no error to count. */
  g_build_chain_cancelled = 1;
  e_build_chain_end(f, WPE_ESC, NULL);
  e_build_say_source_gone();
  return;
 }
 e_p_make_link(f->ed);
}

/**
 * e_p_make_after_link - The link of F9 has ended: end the build.
 * @f: the top window; @result: the link's result; @data: unused.
 *
 * A link that fails on a lone file of a program with a makefile also says
 * how to build the whole program, after the jump to the error.
 */
static void e_p_make_after_link(FENSTER *f, int result, void *data)
{
 ECNT *cn = f->ed;

 (void)data;
 e_build_step_end_of(f, result);
 e_build_chain_end(f, result, NULL);
 if (result)
  e_make_multifile_hint(e_p_source_window(cn));
}

/**
 * e_p_make_then - F9: compile and link in the background, then run @done.
 * @f: the window F9 was pressed in.
 * @ask: what @done will need the user's word for, asked now, at his key,
 * instead of after the build; or NULL.
 * @done: what runs once the build has ended (Ctrl-F9 runs the program, the
 * debugger starts), or NULL; it gets 0 for a success.
 * @data: handed to @done.
 *
 * Return: 0 when the build started, -1 when another build is running, the
 * source's folder does not answer or the user kept the debug session.
 */
int e_p_make_then(FENSTER *f, e_build_ask ask, e_build_cont done, void *data)
{
 wpe_ui_trace("e_p_make ENTER");
 if (e_build_source_silent(f) || e_build_chain_begin(f, done, data))
  return(-1);
 g_build_ask = ask;
#ifdef DEBUGGER
 e_d_built_for_build(f->ed);        /* the sources as this build reads them */
#endif
 WpeMouseChangeShape(WpeWorkingShape);
 efildes[0] = efildes[1] = -1;
 wfildes[0] = wfildes[1] = -1;
 e_comp(f, e_p_make_after_compile, NULL);
 g_build_ask = NULL;              /* asked, or the build ended before its plan was agreed */
 WpeMouseRestoreShape();
 return(0);
}

/**
 * e_p_make - F9 and Alt-M: build the current file or project.
 */
int e_p_make(FENSTER *f)
{
 return(e_p_make_then(f, NULL, NULL, NULL));
}

static void e_build_note_up_to_date(const char *target);

/* What this editor built here.  An object, a program or a library counts as
   up to date only when this editor wrote that very file in this folder, so a
   built file a clone ships never makes a build skip a step and never reaches
   Ctrl-F9.  The records live in the user's state folder (we_startcmd.h); one
   set, of the build's folder, is read when a build is planned and written
   once per step. */
#define E_BUILT_STEP_MAX 2   /* the most outputs one step writes: object and program */
#define E_MARK_ROOM 17       /* the sixteen digits of what an output is made from */
#define E_BUILD_OPT_OUTPUT "-o" /* the option whose next word is the output       */

static WpeBuiltSet g_built;     /* the records of the build's folder             */
static int g_built_ready;       /* g_built is loaded for the build in progress    */
static struct {
 char path[WPE_PATH_SIZE];
 int existed;                   /* the output was there before the step           */
 struct stat st;                /* and this is what it was                        */
 char from[E_MARK_ROOM];        /* what the step makes it from, "" unsaid         */
} g_built_before[E_BUILT_STEP_MAX];
static int g_built_nbefore;     /* outputs of the step in progress                */
static char g_prj_mark[E_MARK_ROOM];  /* the project's library and files, at this build */
static char **g_prj_objects;          /* the objects of those files                     */
static int g_prj_nobjects;

static int g_built_failed;      /* what failed for the record in this build, or 0 */

/**
 * e_build_record_failed - The record could not be read or written: tell the
 * user now, and once more beside this build's count (e_build_say_record).
 * @f: the window; @what: E_BUILT_NOT_READ or E_BUILT_NOT_SAVED.
 */
static void e_build_record_failed(FENSTER *f, int what)
{
 g_built_failed = what;
 e_build_record_say(f, what);
}

/** e_prj_objects_forget - Start the list of objects anew, with room for @n. */
static void e_prj_objects_forget(int n)
{
 while (g_prj_nobjects > 0)
  FREE(g_prj_objects[--g_prj_nobjects]);
 if (g_prj_objects)
  FREE(g_prj_objects);
 g_prj_objects = MALLOC(sizeof *g_prj_objects * (size_t)(n + 1));
}

/**
 * e_build_record_begin - Read the records of the folder a build runs in.
 * @f: the window the build was asked from.
 *
 * Called once when a build is planned, after the user answered whatever the
 * plan asked.  A store that cannot be believed is said once and nothing
 * counts as built here: every F9 builds.
 */
static void e_build_record_begin(FENSTER *f)
{
 char *dir = e_build_dir(f);

 if (g_built_ready)
  wpe_startcmd_built_free(&g_built);
 g_built_ready = 0;
 g_built_nbefore = 0;
 if (!dir)
  return;
 wpe_startcmd_built_load(dir, &g_built);
 FREE(dir);
 g_built_ready = 1;
 if (g_built.state == WPE_STARTCMD_STORE_BAD)
  e_build_record_failed(f, E_BUILT_NOT_READ);
}

/**
 * e_build_stat - The stat of a build output, taken in the build's folder.
 * @output: its path as the build names it; @st: receives the stat.
 *
 * Resolved against the folder the plan runs in, never against the process's
 * folder, so the record and the lookup name one file whatever the editor's
 * working folder is.
 * Return: 0 when it exists, else -1.
 */
static int e_build_stat(const char *output, struct stat *st)
{
 char path[WPE_PATH_SIZE];
 int refused;

 if (!g_built.folder[0])
  return(-1);
 if (output[0] == DIRC)
  refused = wpe_path_copy(path, sizeof path, output);
 else
  refused = wpe_path_join(path, sizeof path, g_built.folder, output);
 if (refused)
  return(-1);
 return(stat(path, st));
}

/**
 * e_build_current - Is an output the one this editor built here?
 * @output: the output; @out_st: receives its stat when it exists, or NULL.
 *
 * What it was made of is its record's mark (wpe_startcmd_made_from), never an
 * order of file times.  A time stamp alone never makes a shipped file
 * current: the record of what this editor built must hold this very
 * file (device, inode, times, size).  So the first F9 in a fresh clone
 * builds once, then "nothing to build" works as it always did.
 * Return: 1 when the output is current.
 */
static int e_build_current(const char *output, struct stat *out_st)
{
 struct stat st;

 if (e_build_stat(output, &st))
  return(0);
 if (out_st)
  *out_st = st;
 return(wpe_startcmd_built_here(&g_built, output, &st));
}

/**
 * e_built_step_begin - Remember the outputs of a step before it runs.
 * @first/@second: the outputs the step writes (a compile: the object; a
 * link: the program; a compiler that writes its own program: both; ar and
 * ranlib: the library), or NULL.
 *
 * What a clone shipped is there before the step; only a file the step made
 * or changed is the step's work.
 */
static void e_built_step_begin(const char *first, const char *second)
{
 const char *out[E_BUILT_STEP_MAX];
 int i, n = 0;

 out[0] = first;
 out[1] = second;
 for (i = 0; i < E_BUILT_STEP_MAX; i++)
 {
  if (!out[i] || !out[i][0])
   continue;
  snprintf(g_built_before[n].path, sizeof g_built_before[n].path, "%s", out[i]);
  g_built_before[n].existed = (e_build_stat(out[i], &g_built_before[n].st) == 0);
  g_built_before[n].from[0] = '\0';
  n++;
 }
 g_built_nbefore = n;
}

/**
 * e_built_step_from - Say what the step just begun makes its outputs from.
 * @mark: a word of e_build_mark or e_build_source_mark.
 */
static void e_built_step_from(const char *mark)
{
 int i;

 for (i = 0; i < g_built_nbefore; i++)
  memcpy(g_built_before[i].from, mark, E_MARK_ROOM);
}

/** e_build_mark - A hash, as the record of an output keeps it. */
static void e_build_mark(char mark[E_MARK_ROOM], unsigned long long hash)
{
 (void)wpe_fmt_shown(mark, E_MARK_ROOM, "%016llx", hash);  /* sixteen fit */
}

/**
 * e_build_real_name - A file by its real folder and its own name.
 * @path: the file; @out: receives the name (WPE_PATH_SIZE).
 *
 * "sub/../b.c" and "b.c" are one name; two links to one file stay two, as
 * the compiler reads the headers beside each.
 */
static void e_build_real_name(const char *path, char out[WPE_PATH_SIZE])
{
 char folder[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *slash = strrchr(path, DIRC);
 size_t len = slash ? (size_t)(slash - path) + 1 : 0;

 wpe_fmt_shown(out, WPE_PATH_SIZE, "%s", path);
 if (len >= sizeof folder)
  return;
 memcpy(folder, len ? path : ".", len ? len : 1);
 folder[len ? len : 1] = '\0';
 if (wpe_read_real_name(folder, real) &&
     WPE_FMT_WHOLE(folder, "%s/%s", real, path + len) == WPE_FMT_OK)
  wpe_fmt_shown(out, WPE_PATH_SIZE, "%s", folder);
}

/**
 * e_build_source_mark - The word that stands for one compile.
 * @source: the file as the build names it; @words/@n: the compile's command
 * line; @headers: what e_check_header found the headers to be; @mark:
 * receives the word.
 *
 * What the user gets: an object is kept while its source and headers are the
 * very files it was made of, under those names, and the compiler is asked the
 * same.  Changed flags compile again, and so does an older file moved over the
 * source or a header; one dated ahead of the clock is compiled once.
 */
static void e_build_source_mark(const char *source, char *const *words, int n,
                                unsigned long long headers, char mark[E_MARK_ROOM])
{
 char path[WPE_PATH_SIZE], named[WPE_PATH_SIZE], state[WPE_PATH_MSG_MAX];
 unsigned long long hash;
 int i, refused;

 if (source[0] == DIRC)
  refused = wpe_path_copy(path, sizeof path, source);
 else
  refused = wpe_path_join(path, sizeof path, g_built.folder, source);
 if (refused)
  WPE_FMT_SHOWN(path, "%s", source);
 e_build_real_name(path, named);
 wpe_startcmd_source_state(path, state, sizeof state);
 hash = wpe_progname_hash(wpe_progname_hash(WPE_HASH_START, named), state);
 for (i = 0; i < n; i++)
  if (words[i])
   hash = wpe_progname_hash(hash, words[i]);
 WPE_FMT_SHOWN(state, "%016llx", headers);
 e_build_mark(mark, wpe_progname_hash(hash, state));
}

/** e_build_file_state - wpe_startcmd_source_state of a file the build names. */
static const char *e_build_file_state(const char *name, char *state, size_t sz)
{
 char path[WPE_PATH_SIZE];

 state[0] = '\0';
 if (name[0] == DIRC ? !wpe_path_copy(path, sizeof path, name)
                     : !wpe_path_join(path, sizeof path, g_built.folder, name))
  wpe_startcmd_source_state(path, state, sz);
 return(state);
}

/**
 * e_build_link_mark - The word that stands for what a link is made of: the
 * command's words and the files they name and, for a project, its library
 * and files.
 *
 * The files and not their times against the program's: an object made after
 * the clock was set back still reaches the program.  The word after -o is the
 * program the link writes.
 */
static void e_build_link_mark(char mark[E_MARK_ROOM])
{
 unsigned long long hash = WPE_HASH_START;
 char state[WPE_PATH_MSG_MAX];
 int i;

 if (e__project)
  hash = wpe_progname_hash(hash, g_prj_mark);
 for (i = 1; i < e_argc; i++)
 {
  if (!e_arg[i])
   continue;
  hash = wpe_progname_hash(hash, e_arg[i]);
  if (!e_arg[i - 1] || strcmp(e_arg[i - 1], E_BUILD_OPT_OUTPUT))
   hash = wpe_progname_hash(hash, e_build_file_state(e_arg[i], state, sizeof state));
 }
 e_build_mark(mark, hash);
}

static const char *g_link_program;     /* the program of the link at hand */
static char g_link_mark[E_MARK_ROOM];  /* and what that link makes it from  */

/**
 * e_p_link_current - Is @program linked, and from what would be linked now?
 * @program: the program, which the link begun next writes.
 */
static int e_p_link_current(const char *program)
{
 g_link_program = program;
 e_build_link_mark(g_link_mark);
 return(e_build_current(program, NULL) &&
        wpe_startcmd_made_from(&g_built, program, g_link_mark));
}

/** e_built_link_begin - The link e_p_link_current judged is about to run. */
static void e_built_link_begin(void)
{
 e_built_step_begin(g_link_program, NULL);
 e_built_step_from(g_link_mark);
}

/**
 * e_build_object_current - e_build_current of an object, which must also have
 * been made by the compile @mark stands for.
 *
 * Told by the record, not by which of source and object is newer; an object
 * with no such record is compiled again.
 */
static int e_build_object_current(const char *object, const char *mark,
                                  struct stat *st)
{
 return(e_build_current(object, st) &&
        wpe_startcmd_made_from(&g_built, object, mark));
}

/**
 * e_build_step_note - A step succeeded: its work is this editor's.
 * @f: the window.
 *
 * Notes only the outputs of the step that ran, and only a file that was
 * absent before it or whose identity changed during it, then writes the
 * records once.  A step that changed nothing notes nothing.
 */
static void e_build_step_note(FENSTER *f)
{
 struct stat now;
 int i;

 for (i = 0; i < g_built_nbefore && g_built_ready; i++)
 {
  if (e_build_stat(g_built_before[i].path, &now))
   continue;
  if (g_built_before[i].existed && wpe_startcmd_same_file(&g_built_before[i].st, &now))
   continue;
  wpe_startcmd_note_made(&g_built, g_built_before[i].path, &now,
                         g_built_before[i].from);
 }
 g_built_nbefore = 0;
 if (g_built_ready && g_built.dirty && wpe_startcmd_built_save(&g_built))
  e_build_record_failed(f, E_BUILT_NOT_SAVED);
}

/**
 * e_build_step_end_of - A step ended: note its work, or forget it failed.
 * @f: the window; @result: the step's result.
 */
static void e_build_step_end_of(FENSTER *f, int result)
{
 if (result)
  g_built_nbefore = 0;
 else
  e_build_step_note(f);
}

/**
 * e_p_make_note_program_current - The link found the program current.
 * @estr: the program of a single-file build.
 *
 * A compiler that writes no separate program (javac, fpc, scalac) has no
 * link step: what it found current is its own output, noted by the
 * compile.
 */
static void e_p_make_note_program_current(const char *estr)
{
 if (e_s_prog.comp_sw & 1)
  return;
 if (e__project)
  e_build_note_up_to_date(e_prj_program());
 else
  e_build_note_up_to_date(estr);
}

static void e_build_path_too_long(FENSTER *f, const char *what);

/**
 * e_prog_source_of - The open file as the program-name owner reads it.
 * @s: filled in; @name: the file's name, as the window's title says it
 * (the caller hands the owner's text straight in); @entry: the language's entry whose
 * compiler style names the files (the one in force, or the user's own for
 * "Use mine"); @executable: its Executable, or NULL; @exedir: the output
 * folder.
 *
 * The one place the compiler's style is read to name something: a compiler
 * of the "other" style (fpc, javac, rustc) writes its own program, which is
 * therefore never placed under Exedir, and its object is a .class.  Every
 * name the editor gives to what a build makes goes through the owner from
 * here, so F9, Alt-C and Ctrl-F9 name the same files.
 */
void e_prog_source_of(WpeProgramSource *s, const char *name, const struct e_s_prog *entry,
                      const char *executable, const char *exedir)
{
 memset(s, 0, sizeof *s);
 s->name = name;
 s->exedir = exedir;
 s->executable = executable;
 s->self_linked = entry->comp_sw & 1;
 s->class_object = entry->comp_sw & 1;
}

/* The toolchain pick of an entry (defined with the Algol 68 pick below). */
static void e_prog_switch_apply(struct e_s_prog *entry, int which);

/**
 * e_prog_switch_text - A language's compiler style, as its xwperc writes it.
 * @entry: the language's entry; @out/@n: receive "0" or "1".
 *
 * Run compares the style with the answers a folder's xwperc is checked
 * against, which hold it as this text (CompilerSwitch).
 */
static void e_prog_switch_text(const struct e_s_prog *entry, char *out, size_t n)
{
 snprintf(out, n, "%d", entry->comp_sw);
}

/**
 * e_p_link_operands_of - The program and the object file of F9's link step.
 * @f: the source's window; @exe_name: the language's Executable, or NULL;
 * @exedir: the output folder; @estr/@ostr: receive them; @sz: the room of
 * each.
 *
 * Named by the owner, which joins an Exedir a folder sets ("@r") through the
 * start plan's operand, so it makes a path ("./@r/t.o") and never a response
 * file the linker reads.  The build's plan and its link step both take the
 * names from here, so a source with a long name is linked under the name
 * the plan judged.
 * Return: 0, or -1 when one does not fit.
 */
static int e_p_link_operands_of(FENSTER *f, const char *exe_name, const char *exedir,
                                char *estr, char *ostr, size_t sz)
{
 WpeProgramSource s;

 e_prog_source_of(&s, e_window_title_text(f), &e_s_prog, exe_name, exedir);
 if (wpe_progname_program(estr, sz, &s))
  return(-1);
 return(wpe_progname_object(ostr, sz, &s));
}

static int e_exec_planned(FENSTER *f, char **argv);
static int e_no_default_compiler(FENSTER *f, const char *program);

/**
 * e_p_make_link - The link step of F9, once the compile succeeded.
 * @cn: the desktop.
 *
 * Skipped when the program is newer than its objects; otherwise the linker
 * runs as the next step of the same build.
 */
static void e_p_make_link(ECNT *cn)
{
 FENSTER *f;
 char ostr[WPE_PATH_SIZE], estr[WPE_PATH_SIZE];
 char cwd_saved[WPE_PATH_SIZE];
 int file = -1, cwd_chg = 0;
 int linkRequest = 1; /* assume linking has to be done */

 f = e_p_source_window(cn);
 /* Link/up-to-date checks below use exedir="." and bare exe/object names; run
    them and the linker in the build directory so they resolve next to the
    code, not in wpe's launch directory. */
 cwd_chg = e_build_pushd(f, cwd_saved, sizeof(cwd_saved));
 if (!e__project)
 {
  e_arg = MALLOC(6 * sizeof(char *));
  e_argc = e_make_arg(&e_arg, e_s_prog.libraries);
  e_arg[1] = MALLOC(3);
  strcpy(e_arg[1], "-o");
  if (e_p_link_operands_of(f, e_s_prog.exe_name, e_prog.exedir,
                           estr, ostr, sizeof estr))
  {
   e_free_arg(e_arg, e_argc);
   if (cwd_chg)
    e_build_popd(cwd_saved);
   e_build_path_too_long(f, "program");
   e_build_chain_end(f, -1, NULL);
   return;
  }
  e_argc = e_add_arg(&e_arg, estr, 2, e_argc);
  e_argc = e_add_arg(&e_arg, ostr, 3, e_argc);
  if (e_p_link_current(estr))
   linkRequest = 0;
 }
 else
 {
  if (e_p_link_current(e_prj_program()) && !e_p_l_comp)
   linkRequest = 0;
 }
 /* Non-GNU compilers (fpc, javac) handle linking internally during
    compilation.  Skip the separate link step to avoid passing
    gcc-style -o flags that they don't understand. */
 if (linkRequest && (e_s_prog.comp_sw & 1))
  linkRequest = 0;
 if (linkRequest)
 {
#ifdef DEBUGGER
  if (e_d_swtch > 0)
   e_d_quit(f);
#endif
  e_built_link_begin();
  e_sys_ini();
  file = e_exec_planned(f, e_arg);
  e_sys_end();
  if (!e__project)
   e_free_arg(e_arg, e_argc);
  if (file != 0)
   e_p_exec(f, NULL, e_p_make_after_link, NULL);
  else
   e_p_make_after_link(f, WPE_ESC, NULL);
  if (cwd_chg)
   e_build_popd(cwd_saved);
  return;
 }
 /* Executable is up to date -- no linking needed */
 e_p_make_note_program_current(estr);
 if (!e__project)
  e_free_arg(e_arg, e_argc);
 if (cwd_chg)
  e_build_popd(cwd_saved);
 e_build_chain_end(f, 0, NULL);
}

/**
 * e_view_output_rows - How many rows of a view are output, the waiting lines
 * at the foot of Messages not counted.
 * @b: the buffer of Messages or of an output window.
 *
 * What the user gets: the cursor, the empty-row rule and the count of what a
 * build printed are all about the output, so a build or a debugger waiting
 * at the foot never counts as a row of it.  The foot is asked of its owner.
 * Return: the rows above the foot.
 */
static int e_view_output_rows(const BUFFER *b)
{
 return(b->mxlines - wpe_wait_foot_rows(b));
}

/**
 * e_view_output_last - The last row of output of a view.
 * @b: the buffer of Messages or of an output window.
 * Return: its index, or -1 when the view holds no output row.
 */
static int e_view_output_last(const BUFFER *b)
{
 return(e_view_output_rows(b) - 1);
}

/**
 * e_view_cursor_to_output_end - Put the cursor on the last row of output.
 * @b: the buffer of Messages or of an output window.
 *
 * Where a program's next typed byte or a reader's next line belongs: at the
 * end of what was printed, above the waiting lines, never on one of them.
 */
static void e_view_cursor_to_output_end(BUFFER *b)
{
 int last = e_view_output_last(b);

 if (last < 0)
  last = 0;
 e_buffer_cursor_set(b, last, b->b.x);
}

/**
 * e_view_add_row - Put an empty row at the foot of a view the editor writes.
 * @b: the buffer of Messages or of an output window.
 *
 * What the user reads grows a row at a time as a build or a program prints.
 * Nothing in it is the user's to undo, and without memory the view stays as
 * it was and the status line says so.  In Messages the row lands above the
 * waiting lines, never below them.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM.
 */
int e_view_add_row(BUFFER *b)
{
 int r;

 wpe_wait_lift(b);
 r = e_buffer_insert_blank(b, b->mxlines, E_BUFFER_STEP_NEW);
 wpe_wait_lay(b);
 if (r != E_BUFFER_OK)
  wpe_buffer_say_nomem(b, "a row of output");
 return(r);
}

/* What the status row says when a line of output was refused because the
   window it was for is not a view and holds no row wider than its width. */
#define E_VIEW_SAY_TOO_WIDE "A line of output is wider than the window and was not shown"

/**
 * e_view_say_refused - Say on the status row why output did not reach a
 * window, when it did not.
 * @b: the window's buffer; @r: what the owner answered.
 *
 * Output never goes missing in silence: for want of memory the status row
 * says so, and a line refused for its width says that instead.
 */
static void e_view_say_refused(BUFFER *b, int r)
{
 if (r == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the output");
 else if (r == E_BUFFER_RANGE && WpeEditor != NULL && WpeEditor->mxedt >= 0)
  e_status_say(WpeEditor->f[WpeEditor->mxedt], E_VIEW_SAY_TOO_WIDE);
}

/**
 * e_view_append - Add text at the foot of a view the editor writes.
 * @b: the buffer of Messages or of an output window; @text: one or more
 * lines, the empty ones left out, each one row however wide.
 *
 * What a build or a program prints reaches the window row by row, each
 * line whole, so Alt-T and Enter on a compiler's row find the file it
 * names however long its path; without memory the view stays as it was
 * and the status line says so.  In Messages the text lands above the waiting
 * lines of a build or a starting debugger, never below them.
 */
void e_view_append(BUFFER *b, const char *text)
{
 int r;

 wpe_wait_lift(b);
 r = e_eol_append_rows(b, text, E_EOL_NORMALIZE);
 wpe_wait_lay(b);
 e_view_say_refused(b, r);
}

/**
 * e_view_append_wrapped - Add text at the foot of a view, wider lines
 * wrapped onto the next rows.
 * @b: the buffer of Messages or of a named output window; @text: one or
 * more lines, the empty ones left out; @cols: the cells a row may take, or
 * E_EOL_MAX_COLUMNS.
 *
 * What the editor itself says there (a debugger's or a language server's
 * news) is read, not walked, so it wraps to stay inside the window; without
 * memory the view stays as it was and the status line says so.  In Messages
 * the text lands above the waiting lines.
 */
static void e_view_append_wrapped(BUFFER *b, const char *text, int cols)
{
 int r, before;

 wpe_wait_lift(b);
 before = b->mxlines;
 r = e_eol_append_text(b, text, 1, cols, E_EOL_NORMALIZE);
 if (r == E_BUFFER_OK)
  e_buffer_view_reflows(b, before);
 wpe_wait_lay(b);
 e_view_say_refused(b, r);
}

/**
 * e_run_drain_pty - Take what the running program has written and show it.
 * @pty_fd: the program's terminal, which is non-blocking: the read stops
 * when nothing is waiting; @b, @mf: Messages.
 *
 * What the user sees while a program runs next to a build or a starting
 * debugger: the program's text, half lines included, in rows of its own, and
 * the waiting lines below it, untouched.  The text goes through the owner of
 * the program's unfinished line, the same one a debugger's program uses.
 */
static void e_run_drain_pty(int pty_fd, BUFFER *b, FENSTER *mf)
{
 char buf[512];
 int n, last;

 while ((n = read(pty_fd, buf, sizeof(buf))) > 0)
 {
  /* Capture the raw byte stream verbatim for the Alt-F5 User Screen, in
     addition to the rows that go to the Messages window. */
  e_d_prog_output_add(buf, n);
  wpe_progrow_write(b, buf, n);
 }
 last = b->mxlines - 1 - wpe_wait_foot_rows(b);   /* the program's own last row */
 e_buffer_cursor_set(b, last, wpe_row_len(b, last));
 e_messages_scroll_to_bottom(mf);
 e_cursor(mf, 1);
 e_schirm(mf, 1);
 e_refresh();
}

/**
 * e_user_screen - Borland "User Screen" (Alt-F5): leave the editor and show
 * the running program's own full screen.
 *
 * Used after Ctrl-F9 Run (or a debug session) when the program PAINTS its
 * output -- cursor positioning, ANSI colour, a TUI, a progress bar -- which
 * the line-oriented Messages window cannot represent.  On the console (wpe)
 * it drops out of ncurses and replays the program's raw output verbatim
 * (e_t_user_screen).  In X11 and Wayland (xwpe) there is no real terminal to
 * drop to, so when libvterm is available (HAVE_VTERM) the captured output is
 * interpreted by an embedded VT terminal and painted full-window
 * (e_vterm_user_screen); without it Alt-F5 falls back to showing the output
 * in the Messages window.
 *
 * Return: 0.
 */
int e_user_screen(FENSTER *f)
{
 extern int e_t_user_screen(FENSTER *);

 if (!WpeIsXwin())
  return e_t_user_screen(f);
#ifdef HAVE_VTERM
 {
  extern int e_vterm_user_screen(FENSTER *);
  return e_vterm_user_screen(f);
 }
#else
 return e_deb_out(f);
#endif
}

/* Set by the editor's SIGINT handler while a program runs: with the terminal
   in cbreak mode Ctrl-C arrives as the signal, not as the key. */
static volatile sig_atomic_t e_run_interrupted;

/**
 * e_run_on_sigint - The editor's SIGINT handler while a program runs.
 * @sig: SIGINT.
 *
 * Only notes that Ctrl-C came; the run's loop then stops the program
 * (e_run_interrupt_program), so a Ctrl-C typed where the terminal sends a
 * signal ends the program as one that arrives as a key does.
 */
static void e_run_on_sigint(int sig)
{
 (void)sig;
 e_run_interrupted = 1;
}

/**
 * e_run_catch_sigint - For the length of a run: take SIGINT as a request
 * to stop the program.
 * @old: where the editor's own disposition is kept, for
 * e_run_release_sigint.
 *
 * Outside a run the editor ignores SIGINT; during one, the user's Ctrl-C
 * must stop the program instead of being lost.
 */
static void e_run_catch_sigint(struct sigaction *old)
{
 struct sigaction on_int;

 e_run_interrupted = 0;
 memset(&on_int, 0, sizeof on_int);
 on_int.sa_handler = e_run_on_sigint;
 sigemptyset(&on_int.sa_mask);
 sigaction(SIGINT, &on_int, old);
}

/**
 * e_run_release_sigint - After a run: give SIGINT back the disposition it
 * had before, so a Ctrl-C while editing does nothing again.
 * @old: what e_run_catch_sigint kept.
 */
static void e_run_release_sigint(const struct sigaction *old)
{
 sigaction(SIGINT, old, NULL);
}

/* The program Run started: the owner's record of it, and how it ended.  One
   program runs at a time (Run does not return until it has ended). */
static struct {
 WpeChild child;
 int ended;
 int status;
} e_run_prog;

/* What Run reports for an end whose status the owner could not give: the
   shell's own code for a status it could not read. */
#define E_RUN_LOST_CODE 255

/**
 * e_run_on_end - The owner of the editor's children reports that the program
 * Run started has ended.
 * @c: its record; @status: the wait status; @how: WPE_CHILD_ENDED, or
 * WPE_CHILD_ENDED_UNKNOWN when the status is lost; @data: unused.
 *
 * Reported from the loop, once, with the program's own status however many
 * other children ended at the same moment, so the Run loop learns of the end
 * without asking the system.
 */
static void e_run_on_end(WpeChild *c, int status, int how, void *data)
{
 (void)c;
 (void)data;
 e_run_prog.status = status;
 if (how != WPE_CHILD_ENDED)
  e_run_prog.status = -1;
 e_run_prog.ended = 1;
}

/**
 * e_run_interrupt_program - Ctrl-C while a program runs: stop it.
 *
 * The whole session is signalled, as the terminal's Ctrl-C would: the shell
 * may be waiting for the program, or a pipeline of programs, which a signal
 * to the shell alone would not reach.  The program, which got SIGINT as the
 * shell gives it (see wpe_child_default_signals), ends unless it handles
 * the signal itself.  Nothing is sent once the program has ended.
 */
static void e_run_interrupt_program(void)
{
 wpe_child_signal(&e_run_prog.child, SIGINT);
}

/**
 * e_run_status_code - The code Run reports for a program's end.
 * @ws: the status waitpid gave, or -1 when it was lost.
 *
 * A program killed by a signal reports 128 plus the signal, as a shell
 * does; a negative code would make the caller run it again another way.
 */
static int e_run_status_code(int ws)
{
 if (ws < 0)
  return(E_RUN_LOST_CODE);
 if (WIFEXITED(ws))
  return(WEXITSTATUS(ws));
 return(128 + WTERMSIG(ws));
}

/* What every line about the program Run started calls it. */
#define E_RUN_WHAT "the program"

/**
 * e_run_start - Start the user's program on a terminal of its own.
 * @plan: Run's start plan, judged and answered.
 *
 * The program leads a session with the terminal as its controlling one, so
 * it reads what the user types in Messages and Ctrl-C reaches all of it.
 * Return: the editor's end of the terminal, non-blocking, or -1 when the
 * program could not be started.
 */
static int e_run_start(WpeStartPlan *plan)
{
 WpeStartIo io;

 memset(&io, 0, sizeof io);
 io.io = WPE_CHILD_IO_PTY;
 io.group = WPE_CHILD_OWN_SESSION;
 io.side_pty_slave = WPE_CHILD_NO_FD;
 io.tty_fd = WPE_CHILD_NO_FD;
 io.tty_or_without = 1;   /* a system that refuses the terminal is told in
                             Messages, and the program still runs */
 io.terminal_outlives = wpe_startplan_terminal_outlives();
 io.what = E_RUN_WHAT;
 e_run_prog.ended = 0;
 e_run_prog.status = 0;
 if (wpe_startplan_start_words(plan, &io, &e_run_prog.child, e_run_on_end, NULL) != 0)
  return(-1);
 return(e_run_prog.child.pty_fd);
}

/**
 * e_run_program_key - What the program is sent for a key the user typed.
 * @c: the key, as the display's reader decoded it.
 *
 * Every display hands over decoded keys (the terminal's reader decodes the
 * keyboard protocols too), so Backspace and Enter are already the codes the
 * program's terminal reads; Ctrl-J is the line end Enter is.  What the
 * program receives for the key (control bytes, text, the xterm sequences of
 * the cursor and function keys) is e_pty_key_bytes' encoding.
 * Return: the key to send, or 0 for none.
 */
static int e_run_program_key(int c)
{
 if (c == '\n')
  return(WPE_CR);
 return(c);
}

/**
 * e_run_serve_key - Hand the user's typing to the running program, or stop
 * it on Ctrl-C.
 * @pty_master: the program's terminal.
 *
 * Never waits: what the program's terminal does not take now (a program
 * that stopped reading) is queued on the loop and the editor's keys go on
 * working.
 */
static void e_run_serve_key(int pty_master, const WpeLoop *run)
{
 int c = wpe_paint_loop_user_key(run, WPE_LOOP_READ_TAKE);

 if (c == CtrlC || e_run_interrupted)
 {
  e_run_interrupted = 0;
  e_run_interrupt_program();
  return;
 }
 c = e_run_program_key(c);
 if (c <= 0)
  return;
 e_told_program_key(c);
 e_pty_send_key(pty_master, c);
}

/* What the screen's owner calls the program's run in its trace: while it
   runs, Messages and the keyboard are the program's. */
#define E_RUN_OWNS_SCREEN "the program's run"

/* Messages as the run keeps it: what its resize hook draws again. */
typedef struct
{
 BUFFER *b;
 FENSTER *mf;
} ERunView;

/**
 * e_run_show_messages - Show the end of the program's output in Messages,
 * with the cursor in it.
 * @self: the ERunView of the run.
 *
 * Called when the run starts and again after a resize has laid the desk out
 * again, so the user sees the program's last lines in the new window and can
 * go on typing to the program there.
 */
static void e_run_show_messages(void *self)
{
 ERunView *view = (ERunView *)self;

 e_view_cursor_to_output_end(view->b);
 fk_cursor(1);
 e_cursor(view->mf, 1);
 e_schirm(view->mf, 1);
 e_refresh();
}

/**
 * e_run_loop - Show the program's output in Messages and pass it the user's
 * typing until it ends.
 * @pty_master: the program's terminal; @b, @mf: Messages.
 *
 * Each pass reads the terminal and waits at most WPE_FD_POLL_MS, so a
 * program whose output cannot be watched still shows it, within that wait.
 * The end is the owner's report, which comes from the loop; the output the
 * program wrote before it ended is read before the loop returns.
 * Return: the program's exit code (see e_run_status_code).
 */
static int e_run_loop(int pty_master, BUFFER *b, FENSTER *mf,
                      const WpeLoop *run)
{
 int code;

 wpe_paint_loop_enter(run);
 for (;;)
 {
  e_run_drain_pty(pty_master, b, mf);
  if (e_run_prog.ended)
   break;
  wpe_fd_poll(WPE_FD_POLL_MS);
  if (e_run_prog.ended)
   continue;
  e_run_serve_key(pty_master, run);
 }
 wpe_paint_loop_leave(run);
 code = e_run_status_code(e_run_prog.status);
 return(code);
}

/**
 * e_run_with_pty - Run the user's program with its output in Messages.
 * @plan: Run's start plan; @b, @mf: Messages.
 *
 * Return: the program's exit code, or -1 when it could not be started on a
 * terminal (the caller then runs it another way).
 */
static int e_run_with_pty(WpeStartPlan *plan, BUFFER *b, FENSTER *mf)
{
 int pty_master, ret;
 struct sigaction old_int;
 ERunView view;
 WpeLoop run;

 /* Start a fresh capture so the Alt-F5 User Screen shows only this run. */
 e_d_prog_output_reset();
 wpe_progrow_end();               /* the last program's half line is over */
 pty_master = e_run_start(plan);
 if (pty_master < 0)
  return -1;

 e_view_append(b, "--- Run output (type in Messages, Ctrl-C to stop) ---");
 e_view_add_row(b);
 e_view_cursor_to_output_end(b);
 if (!WpeIsXwin())
  e_t_mouse_tracking_pause();
 view.b = b;
 view.mf = mf;
 run.what = E_RUN_OWNS_SCREEN;
 run.resized = e_run_show_messages;
 run.self = &view;
 e_run_show_messages(&view);

 e_fd_watch(pty_master, POLLIN, NULL, NULL, "the program's output");

 e_run_catch_sigint(&old_int);
 e_told_program_begin(E_TOLD_BY_RUN);
 ret = e_run_loop(pty_master, b, mf, &run);
 e_told_program_end();
 wpe_progrow_end();               /* the program can print no more */
 e_run_release_sigint(&old_int);
 wpe_fd_close(pty_master);
 wpe_child_terminal_let_go(&e_run_prog.child);
 if (!WpeIsXwin())
  e_t_mouse_tracking_resume();
 return ret;
}

/* The source Ctrl-F9 was pressed on, kept by value: the program runs after
   the build, and the window may have been closed while it built. */
static char *e_run_src_dirct, *e_run_src_datnam;

static int e_run_program(ECNT *cn);
static int e_run_ask_first(FENSTER *f);

/**
 * e_run_src_keep - Remember the source Ctrl-F9 runs, whole, on the heap.
 * @f: the window of the source.
 *
 * A folder as deep as the system allows still runs: the build gets the
 * window's folder and the run gets the same one, never a prefix of it that
 * names a file which is not there.
 * Return: 0, or -1 when there is no memory.
 */
static int e_run_src_keep(FENSTER *f)
{
 char *dirct = wpe_path_dup(f->dirct);
 char *datnam = wpe_path_dup(f->datnam);

 if (!dirct || !datnam)
 {
  free(dirct);
  free(datnam);
  return(-1);
 }
 free(e_run_src_dirct);
 free(e_run_src_datnam);
 e_run_src_dirct = dirct;
 e_run_src_datnam = datnam;
 return(0);
}

/* The no-terminal run's output, cut into lines: what the program has written
   since its last newline waits here, and goes to Messages as one line when
   the newline comes, when it is as long as a line can be, or at the end. */
#define E_RUN_LINE_MAX 1024
#define E_RUN_READ_MAX 512
static struct {
 BUFFER *b;
 char line[E_RUN_LINE_MAX];
 int len;
} e_run_text;

/** e_run_text_flush - Send the line gathered so far to Messages. */
static void e_run_text_flush(void)
{
 e_run_text.line[e_run_text.len] = '\0';
 e_view_append(e_run_text.b, e_run_text.line);
 e_run_text.len = 0;
}

/** e_run_text_feed - Take one byte of the program's output. */
static void e_run_text_feed(char c)
{
 if (c == '\n')
 {
  e_run_text_flush();
  return;
 }
 e_run_text.line[e_run_text.len++] = c;
 if (e_run_text.len == E_RUN_LINE_MAX - 1)
  e_run_text_flush();
}

/**
 * e_run_text_drain - Take everything the program has written so far.
 * @fd: its output, non-blocking.
 * Return: 1 when the program closed its output, else 0.
 */
static int e_run_text_drain(int fd)
{
 char buf[E_RUN_READ_MAX];
 ssize_t n, k;

 for (;;)
 {
  n = read(fd, buf, sizeof buf);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   return(n == 0);
  for (k = 0; k < n; k++)
   e_run_text_feed(buf[k]);
 }
}

/** e_run_text_on_readable - The loop: the program wrote or closed its output. */
static void e_run_text_on_readable(int fd, void *data)
{
 (void)data;
 if (e_run_text_drain(fd))
  wpe_fd_del(fd);
}

/**
 * e_run_text_serve_key - Stop the program on Ctrl-C; the other keys are
 * dropped, since a program with no terminal has no input to give them to.
 */
static void e_run_text_serve_key(const WpeLoop *run)
{
 int c = wpe_paint_loop_user_key(run, WPE_LOOP_READ_TAKE);

 if (c == CtrlC || e_run_interrupted)
 {
  e_run_interrupted = 0;
  e_run_interrupt_program();
 }
}

/**
 * e_run_text_loop - Wait for the program with no terminal to end, its
 * output going to Messages as the loop reads it.
 *
 * The same loop as the run on a terminal: each pass waits at most
 * WPE_FD_POLL_MS, then takes the user's keys, so Ctrl-C stops the program
 * here too, and the end is the owner's report.
 */
static void e_run_text_loop(void)
{
 static const WpeLoop run = { E_RUN_OWNS_SCREEN, NULL, NULL };

 wpe_paint_loop_enter(&run);
 while (!e_run_prog.ended)
 {
  wpe_fd_poll(WPE_FD_POLL_MS);
  if (e_run_prog.ended)
   break;
  e_run_text_serve_key(&run);
 }
 wpe_paint_loop_leave(&run);
}

/**
 * e_run_start_text - Start the user's program with its output on a pipe and
 * no input, its errors with its output.
 * @plan: Run's start plan, judged and answered.
 * Return: the editor's end of the pipe, non-blocking, or -1 when the program
 * could not be started.
 */
static int e_run_start_text(WpeStartPlan *plan)
{
 WpeStartIo io;

 memset(&io, 0, sizeof io);
 io.io = WPE_CHILD_IO_PIPES;
 io.group = WPE_CHILD_OWN_SESSION;
 io.stdin_null = 1;
 io.stderr_to_stdout = 1;
 io.side_pty_slave = WPE_CHILD_NO_FD;
 io.tty_fd = WPE_CHILD_NO_FD;
 io.what = E_RUN_WHAT;
 e_run_prog.ended = 0;
 e_run_prog.status = 0;
 if (wpe_startplan_start_words(plan, &io, &e_run_prog.child, e_run_on_end, NULL) != 0)
  return(-1);
 return(e_run_prog.child.out_fd);
}

/**
 * e_run_without_pty - Run the program when no terminal could be made for it:
 * its output goes to Messages line by line, with no input.
 * @plan: Run's start plan; @b: Messages.
 *
 * The program is a child of the editor's owner and its output is read on the
 * loop as it is written, so a program that runs for a while shows its lines
 * as they come, the build and the servers are served meanwhile, and Ctrl-C
 * stops it as on a terminal; no wait of the system's holds the editor or
 * the reaper.
 * Return: the program's exit code, or -1 when it could not be started.
 */
static int e_run_without_pty(WpeStartPlan *plan, BUFFER *b)
{
 int out_fd;
 struct sigaction old_int;

 e_view_append(b, "--- Run output ---");
 e_run_text.b = b;
 e_run_text.len = 0;
 out_fd = e_run_start_text(plan);
 if (out_fd < 0)
  return(-1);
 if (e_fd_watch(out_fd, POLLIN, e_run_text_on_readable, NULL,
                "the program's output") != 0)
 {
  wpe_child_end_detached(&e_run_prog.child, SIGKILL);
  wpe_fd_close(out_fd);
  return(-1);
 }
 e_run_catch_sigint(&old_int);
 e_run_text_loop();
 e_run_release_sigint(&old_int);
 e_run_text_drain(out_fd);   /* all it wrote before it ended is in the pipe */
 if (e_run_text.len > 0)
  e_run_text_flush();
 wpe_fd_close(out_fd);
 return(e_run_status_code(e_run_prog.status));
}

/**
 * e_run_after_make - The build of Ctrl-F9 has ended: run the program if it
 * succeeded.
 * @f: the top window; @result: the build's result; @data: unused.
 */
static void e_run_after_make(FENSTER *f, int result, void *data)
{
 (void)data;
 if (result)
  return;
 e_run_program(f->ed);
}

/**
 * e_run - Ctrl-F9: build in the background, then run the program.
 */
int e_run(FENSTER *f)
{
 wpe_ui_trace("e_run ENTER datnam=%s", f && f->datnam ? f->datnam : "?");
 if (e_build_busy())
 {
  e_build_refuse(f);
  return(-1);
 }
 /* The pipes are reset by e_p_make_then once it may build: a debug session
    the user keeps still answers on them. */
 if (!e_run_sh(f))
  return(0);
 if (e_run_src_keep(f))
 {
  e_error("Out of memory", 0, f->fb);
  return(0);
 }
 return(e_p_make_then(f, e_run_ask_first, e_run_after_make, NULL));
}

/* Run's shell line.  What the kind starts is its words "$1" ... "$k" (the
   program; the file an interpreter runs; the java and the class of a VM);
   the user's own Arguments follow as his own shell text (a "< input" of his
   keeps working), a folder's follow as more words, never as shell text. */
#define E_RUN_LINE_ALL     "\"$@\""
#define E_RUN_WORDS_FILE   1        /* an interpreter or a program: one word, the file */
#define E_RUN_WORDS_VM     2        /* a VM: the java and the class */
#define E_RUN_REFUSED_FMT  "not run: the class %s would be read by %s as an option"
#define E_RUN_NONE_FMT     "%s makes no program to run"
#define E_JAVA_NAME        "java"
#define E_JAVA_SUFFIX      ".java"
#define E_JAVA_OPT_CP      "-cp"     /* java's and javac's class path         */
#define E_JAVA_OPT_OUT     "-d"      /* the folder javac writes the classes to */
#define E_JAVA_HERE        "."       /* the folder of the build               */
#define E_JAVA_OPTIONS_KEY "CompilerOptions"
#define E_SCALA_NAME       "scala"   /* Scala's runner: it puts scala-library on the class path */
#define E_SCALA_LANGUAGE   "Scala"
#define E_RUN_HERE        "."       /* the program's folder when Exedir is empty */
#define E_RUN_NAME         "program" /* the key's name when no language is known */
#define E_RUN_WHAT_ASKED   "program to run"
#define E_RUN_SRC_WINDOW   "the window's file"
#define E_ARGS_KEY         "Arguments"
#define E_ARGS_SOURCE      "./xwperc: Arguments"
#define E_RUN_INTERP_SOURCE "./xwperc: Compiler"
#define E_RUN_PROG_SOURCE  "./xwperc: Exedir, Executable"

static char *e_prog_text_add(char *text, const char *part);

/**
 * e_java_find_in_path - Where @name is found on PATH, as the shell finds it.
 * @name: a command; @out/@n: receive its path.
 *
 * The lookup is the path owner's (wpe_path_search): an empty element of
 * PATH means the current folder, as it does for the shell, and an element
 * too long for @out is skipped instead of cut into another folder's name.
 * Return: 1 when an executable file of that name is on PATH, else 0.
 */
static int e_java_find_in_path(const char *name, char *out, size_t n)
{
 return(wpe_path_search(name, out, n) == 0);
}

/**
 * e_java_tool_path - Where a tool is, as it is named.
 * @tool: a command or a path; @out/@n: receive the path.
 * Return: 1 when it names an executable file, else 0.
 */
static int e_java_tool_path(const char *tool, char *out, size_t n)
{
 if (!strchr(tool, DIRC))
  return(e_java_find_in_path(tool, out, n));
 if (wpe_path_copy(out, n, tool) != 0)
  return(0);
 return(access(out, X_OK) == 0);
}

/**
 * e_java_vm_path - The java a class is run with.
 * @beside: the tool the class was made with (javac, scalac) or the
 * debugger (jdb), as a command or a path; NULL for none.
 * @out/@n: receive the java.
 *
 * The java next to that tool: a class made by that JDK's compiler runs
 * there, while the java first on PATH may be another release.  Otherwise
 * java on PATH, else "java".  The tool is an argument, never the debugger
 * in force: at Run time that names whatever debugger the user last chose.
 * Return: 0, or -1 when no path fits @n (@out is then empty).
 */
static int e_vm_path_named(const char *beside, const char *name, char *out, size_t n)
{
 char tool[WPE_PATH_SIZE], real[WPE_PATH_SIZE], *slash;

 if (beside && beside[0] && e_java_tool_path(beside, tool, sizeof tool) &&
     realpath(tool, real) && (slash = strrchr(real, DIRC)))
 {
  slash[1] = '\0';
  /* A path that does not fit is no runner found: PATH is tried next. */
  if (wpe_path_join(out, n, real, name) == 0 && access(out, X_OK) == 0)
   return(0);
 }
 if (e_java_find_in_path(name, out, n))
  return(0);
 if (wpe_path_copy(out, n, name) != 0)
  return(-1);
 return(0);
}

/* The java beside @beside, as above (the debugger's start and Java's Run).
   e_vm_path_named does the same for another runner, as Scala's scala. */
int e_java_vm_path(const char *beside, char *out, size_t n)
{
 return(e_vm_path_named(beside, E_JAVA_NAME, out, n));
}


/**
 * e_java_vm_words - The words of a VM start, added to a plan.
 * @p: the plan; @java: the java; @agent: an option the editor puts between
 * the java and the class (jdb's agent), or NULL; @classpath: the class path
 * (e_java_class_path), or NULL to leave java its own; @cp_from: whose that
 * path is; @cls: the class; @from: whose the java and the class are
 * (WPE_FROM_*).
 *
 * Run and the Java debugger start the VM through here, in the build folder.
 * A class named like an option is no class java could run, and is never
 * handed to it.
 * Return: 0, -1 for such a class (no word is added), -2 out of memory.
 */
int e_java_vm_words(WpeStartPlan *p, const char *java, const char *agent,
                    const char *classpath, int cp_from, const char *cls, int from)
{
 if (cls[0] == '-' || cls[0] == '@')
  return(-1);
 if (wpe_startplan_word(p, java, WPE_WORD_PROGRAM, from, NULL) < 0)
  return(-2);
 if (agent && wpe_startplan_word(p, agent, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0)
  return(-2);
 if (classpath &&
     (wpe_startplan_word(p, E_JAVA_OPT_CP, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL) < 0 ||
      wpe_startplan_word(p, classpath, WPE_WORD_TEXT, cp_from, NULL) < 0))
  return(-2);
 if (wpe_startplan_word(p, cls, WPE_WORD_TEXT, from, NULL) < 0)
  return(-2);
 return(0);
}

/* The spellings javac takes a class path, the folders of the sources and the
   folder of the classes by. */
static const char *const e_java_cp_options[] =
 { E_JAVA_OPT_CP, "-classpath", "--class-path", NULL };
static const char *const e_java_source_options[] =
 { "-sourcepath", "--source-path", NULL };
static const char *const e_java_out_options[] = { E_JAVA_OPT_OUT, NULL };

/**
 * e_java_option - The folder the compile options name by one of @names.
 * Return: 1 when they hold it, else 0 with @out "".
 */
static int e_java_option(const char *options, const char *const *names,
                         char *out, size_t n)
{
 out[0] = '\0';
 return(options && wpe_javasrc_option(options, names, out, n));
}

/**
 * e_java_is_source - Is @path a Java file?
 */
static int e_java_is_source(const char *path)
{
 size_t len = path ? strlen(path) : 0;
 size_t end = sizeof E_JAVA_SUFFIX - 1;

 return(len > end && !strcmp(path + len - end, E_JAVA_SUFFIX));
}

/**
 * e_java_package_of - The package a Java file says it is in, and its folder.
 * @source: the file; @dir: receives its folder; @pkg: its package, "" for
 * none or for a file that cannot be read.
 *
 * A folder that does not answer is not read, so it never holds the editor.
 */
static void e_java_package_of(const char *source, char *dir, size_t dn,
                              char *pkg, size_t pn)
{
 WpeJavaSource *src;
 char *slash;

 pkg[0] = dir[0] = '\0';
 if (!e_java_is_source(source) || wpe_path_copy(dir, dn, source) != 0 ||
     !(slash = strrchr(dir, DIRC)))
  return;
 slash[slash == dir ? 1 : 0] = '\0';
 if (!wpe_far_answers(dir, WPE_FAR_ANSWER_MS) ||
     !(src = wpe_javasrc_read(source)))
  return;
 if (wpe_fmt_whole(pkg, pn, "%s", wpe_javasrc_package(src)) != WPE_FMT_OK)
  pkg[0] = '\0';
 wpe_javasrc_free(src);
}

/**
 * e_java_place - The class and the class path of a Java program.
 * @place: receives them; @source: the program's file, or NULL; @name: the
 * class as the build names it (the file's name, or Executable);
 * @executable: the Executable in force, or NULL; @options: the compile
 * options.
 *
 * The user sets nothing: a main class in a package is started by its name
 * with the package, and its class is looked for where javac wrote it - the
 * folder of "-d", else the folder the packages lie in.  A file whose folder
 * is not named as its package has its classes written below that folder.
 * A file with no package and no "-d" starts as it always did.
 * Return: 0, or -1 when the class does not fit.
 */
int e_java_place(WpeJavaPlace *place, const char *source, const char *name,
                 const char *executable, const char *options)
{
 char dir[WPE_PATH_SIZE], pkg[WPE_PATH_SIZE];
 int named = executable && executable[0];
 int given;

 memset(place, 0, sizeof *place);
 if (!e_java_is_source(source))
  return(wpe_path_copy(place->cls, sizeof place->cls, name));
 given = e_java_option(options, e_java_out_options, place->folder,
                       sizeof place->folder);
 e_java_package_of(source, dir, sizeof dir, pkg, sizeof pkg);
 if (wpe_javasrc_qualified(named ? "" : pkg, name, place->cls,
                           sizeof place->cls) != 0)
  return(-1);
 if (!pkg[0])
  return(0);
 if (wpe_javasrc_root(dir, pkg, place->root, sizeof place->root) != 0)
  place->root[0] = '\0';
 if (given)
  return(0);
 place->out_here = !place->root[0];
 return(wpe_path_copy(place->folder, sizeof place->folder,
                      place->out_here ? E_JAVA_HERE : place->root));
}

/**
 * e_java_class_path - A class path that starts at @folder.
 * @folder: the folder; @options: the compile options, or NULL.
 *
 * What the user's compile options name as their class path, else his
 * CLASSPATH, follows, so the libraries javac found are found again.
 * Return: the path, which the caller frees, or NULL.
 */
char *e_java_class_path(const char *folder, const char *options)
{
 char named[WPE_PATH_SIZE];
 const char *rest = e_java_option(options, e_java_cp_options, named, sizeof named)
                    ? named : getenv("CLASSPATH");
 size_t n;
 char *path;

 if (!rest)
  rest = "";
 n = strlen(folder) + strlen(rest) + 2;
 if (!(path = MALLOC(n)))
  return(NULL);
 if (wpe_fmt_whole(path, n, "%s%s%s", folder, rest[0] ? ":" : "", rest) == WPE_FMT_OK)
  return(path);
 FREE(path);
 return(NULL);
}

/* The words javac gets beyond the user's: "-d .", "-cp <root>". */
#define E_JAVA_EXTRA_MAX 4
typedef struct {
 const char *word[E_JAVA_EXTRA_MAX];
 int n;
 char *path;                  /* the class path word, ours to release */
} e_java_extra;

/**
 * e_java_compile_extra - What javac is told so that it finds the other
 * packages of a file in a package and writes its classes where java looks.
 * @extra: receives the words, released by e_java_extra_free; @source: the
 * file compiled; @options: the compile options.
 *
 * A class path of the user's (a library) follows the folder of the packages:
 * javac takes the last "-cp", so his is written again in it.  A source path
 * of his stays his word on where the sources are.
 */
static void e_java_compile_extra(e_java_extra *extra, const char *source,
                                 const char *options)
{
 char said[WPE_PATH_SIZE];
 WpeJavaPlace place;

 memset(extra, 0, sizeof *extra);
 if (e_java_place(&place, source, "", NULL, options))
  return;
 if (place.out_here)
 {
  extra->word[extra->n++] = E_JAVA_OPT_OUT;
  extra->word[extra->n++] = E_JAVA_HERE;
 }
 if (place.root[0] &&
     !e_java_option(options, e_java_source_options, said, sizeof said) &&
     (extra->path = e_java_class_path(place.root, options)) != NULL)
 {
  extra->word[extra->n++] = E_JAVA_OPT_CP;
  extra->word[extra->n++] = extra->path;
 }
}

/** e_java_extra_free - Release the words of e_java_compile_extra. */
static void e_java_extra_free(e_java_extra *extra)
{
 if (extra->path)
  FREE(extra->path);
}

/**
 * e_comp_source_words - Add the file a compile reads to its command, after
 * the words a Java file in a package adds.
 * @arg, @argc: the command so far; @source: the file compiled.
 * Return: the new word count.
 */
static int e_comp_source_words(char ***arg, int argc, char *source)
{
 e_java_extra extra;
 int i;

 e_java_compile_extra(&extra, source, e_s_prog.comp_str);
 for (i = 0; i < extra.n; i++)
  argc = e_add_arg(arg, (char *)extra.word[i], argc, argc);
 e_java_extra_free(&extra);
 return(e_add_arg(arg, source, argc, argc));
}

/**
 * e_java_plan_words - The same words on the plan of a compile, which starts
 * no word it does not hold.
 * @plan: the plan; @source: the file compiled; @options: the plan's options.
 */
static void e_java_plan_words(WpeStartPlan *plan, const char *source,
                              const char *options)
{
 e_java_extra extra;
 int i;

 e_java_compile_extra(&extra, source, options);
 for (i = 0; i < extra.n; i++)
  wpe_startplan_word(plan, extra.word[i], WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 e_java_extra_free(&extra);
}

/* The values one Run takes, and whose they are. */
typedef struct {
 const char *language;
 const struct e_s_prog *entry; /* the entry whose switch and kind it follows   */
 int kind;               /* E_RUN_*: what it starts                        */
 const char *runner;     /* the Compiler: the interpreter, or the tool the
                            VM's java sits beside; NULL when there is none */
 const char *exedir;     /* the folder the program was built into          */
 const char *exe_name;   /* its name (Executable), or NULL for the default */
 const char *args;       /* Arguments                                      */
 const struct e_s_prog *base; /* the user's own entry for this file, which a
                            folder's value is compared with; NULL when he
                            has none for the language                      */
 int own;                /* 1: the user's own plan, every value his        */
} e_run_values;

/**
 * e_run_vm_name - The command that runs the class a language's build made.
 * @v: the values.
 *
 * java for Java.  A Scala object needs scala-library on the class path, so
 * Scala's own scala runner is used: java on its own fails with
 * NoClassDefFoundError scala/Predef$.
 * Return: the command's name.
 */
static const char *e_run_vm_name(const e_run_values *v)
{
 if (v->language && !strcmp(v->language, E_SCALA_LANGUAGE))
  return(E_SCALA_NAME);
 return(E_JAVA_NAME);
}

/**
 * e_run_prog_from - Whose a [Programming] value of a Run is.
 * @v: the values; @key: the [Programming] key; @value: the value.
 * Return: WPE_FROM_USER for every value of his own plan; else as
 * e_opt_value_from.
 */
static int e_run_prog_from(const e_run_values *v, const char *key, const char *value)
{
 if (v->own)
  return(WPE_FROM_USER);
 return(e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, key, value));
}

/**
 * e_run_kind_in_force - What Ctrl-F9 starts for the open file.
 * @p: the language's entry.
 *
 * A project's Run starts the project's program, whatever its compiler
 * style says; a file's Run starts what its language's entry says.
 * Return: E_RUN_*.
 */
static int e_run_kind_in_force(const struct e_s_prog *p)
{
 if (e__project)
  return(E_RUN_PROGRAM);
 return(e_run_kind_of(p));
}

/**
 * e_run_values_of - The values a Run takes from a language's entry.
 * @v: filled in; @p: the entry, or NULL for a user who has none for the
 * language (the open file's entry then gives the kind and the style, and
 * nothing else of it is his); @base: his entry for this file, which a
 * folder's value is compared with, or NULL; @exedir/@args: the output folder and the
 * Arguments; @own: 1 when they are the user's own.
 */
static void e_run_values_of(e_run_values *v, const struct e_s_prog *p,
                            const struct e_s_prog *base, const char *exedir,
                            const char *args, int own)
{
 memset(v, 0, sizeof *v);
 v->language = e_s_prog.language;
 v->base = base;
 v->entry = p ? p : &e_s_prog;
 v->kind = e_run_kind_in_force(v->entry);
 if (p)
 {
  v->runner = p->compiler;
  v->exe_name = p->exe_name;
 }
 v->exedir = exedir;
 v->args = args;
 v->own = own;
}

/**
 * e_run_values_in_force - The values of a Run with the options in force, as
 * Run plans them and the debugger asks about them.
 * @v: filled in; @base: receives the user's own entry, which the caller
 * frees with e_prog_entry_free.
 * Return: 1 when the user has an own entry for the language, else 0.
 */
static int e_run_values_in_force(e_run_values *v, struct e_s_prog *base)
{
 int has_base = 0;

 memset(base, 0, sizeof *base);
 if (e_opt_start_folder() && e_s_prog.language)
  has_base = e_opt_own_language_for(e_s_prog.language, &e_s_prog, base) == 0;
 e_run_values_of(v, &e_s_prog, has_base ? base : NULL, e_prog.exedir,
                 e_prog.arguments, 0);
 return(has_base);
}

/**
 * e_run_program_placed - The program the build made, as the build names it.
 * @f: the source window; @v: the values; @out/@sz: receive it.
 *
 * The owner's name for a single file (under Exedir, an absolute Executable
 * where the link put it) or the project's program: the file F9 wrote, so
 * Ctrl-F9 starts the file the build made and no other.
 * Return: 0, or -1 when it does not fit.
 */
static int e_run_program_placed(FENSTER *f, const e_run_values *v, char *out, size_t sz)
{
 WpeProgramSource s;

 if (e__project)
  return(wpe_path_copy(out, sz, e_prj_program()));
 e_prog_source_of(&s, e_window_title_text(f), v->entry, v->exe_name, v->exedir);
 return(wpe_progname_program(out, sz, &s));
}

/**
 * e_run_vm_class - The class a VM runs: the name of what the build made.
 * @f: the source window; @v: the values; @out/@sz: receive it.
 *
 * The same name the Java debugger starts: the file's name without its
 * extension, never placed under Exedir, since the compiler wrote the class
 * where it ran.
 * Return: 0, or -1 when it does not fit.
 */
static int e_run_vm_class(FENSTER *f, const e_run_values *v, char *out, size_t sz)
{
 WpeProgramSource s;

 e_prog_source_of(&s, e_window_title_text(f), v->entry, v->exe_name, v->exedir);
 return(wpe_progname_program_name(out, sz, &s));
}

/**
 * e_run_self_linked - Does the compiler write the program itself?
 * @f: the source window; @v: the values.
 *
 * Then the build never writes the language's Executable, and a folder that
 * sets one names a file the folder may ship.
 * Return: 1 when it does.
 */
static int e_run_self_linked(FENSTER *f, const e_run_values *v)
{
 WpeProgramSource s;

 e_prog_source_of(&s, e_window_title_text(f), v->entry, v->exe_name, v->exedir);
 return(s.self_linked);
}

/**
 * e_run_program_path - The program Run starts, as a path.
 * @f: the source window; @v: the values; @out/@sz: receive it.
 *
 * The program the build made, with a folder in front when its name has none,
 * so the shell never looks the name up on PATH, and through the operand rule,
 * so a name starting with '-' is only ever that file.  A path the build
 * already placed (under Exedir, or absolute) is the word as it is.
 * Return: 0, or -1 when it does not fit.
 */
static int e_run_program_path(FENSTER *f, const e_run_values *v, char *out, size_t sz)
{
 char placed[WPE_PATH_SIZE];

 if (e_run_program_placed(f, v, placed, sizeof placed))
  return(-1);
 if (strchr(placed, DIRC))
  return(wpe_path_copy(out, sz, placed));
 return(wpe_startplan_operand_in(out, sz, E_RUN_HERE, placed));
}

/**
 * e_run_word_count - How many words the editor puts before the user's text.
 * @kind: E_RUN_*.
 * Return: the file an interpreter runs or the program, 1; the java and the
 * class of a VM, 2.
 */
static int e_run_word_count(int kind)
{
 if (kind == E_RUN_VM)
  return(E_RUN_WORDS_VM);
 return(E_RUN_WORDS_FILE);
}

/**
 * e_run_line_words - The shell's references to the first @k words of a Run.
 * @k: how many.
 * Return: the malloc'd text "$1" "$2" ... "$k"; NULL out of memory.
 */
static char *e_run_line_words(int k)
{
 WpeFmtText words;
 int i;

 wpe_fmt_begin_heap(&words);
 for (i = 1; i <= k; i++)
 {
  if (i > 1)
   wpe_fmt_add(&words, " \"$%d\"", i);
  else
   wpe_fmt_add(&words, "\"$%d\"", i);
 }
 return(wpe_fmt_end_heap(&words, NULL));
}

/* The interpreter that takes the words behind its file for its own. */
#define E_ARGS_OWN_READER "a68g"

/**
 * e_args_need_end_mark - Must a "--" stand before the program's Arguments?
 * @runner: the interpreter, as Compiler names it; @args: the Arguments.
 *
 * a68g takes a word behind the source file for a second file or for an
 * option of its own, so a program run with Arguments did not start at all.
 * Return: 1 when the editor writes the mark; 0 for other runners and when the
 * user wrote it.
 */
int e_args_need_end_mark(const char *runner, const char *args)
{
 size_t mark = strlen(E_ARGS_END_MARK), len = runner ? strcspn(runner, " ") : 0;
 size_t name = strlen(E_ARGS_OWN_READER);

 if (len < name || strncmp(runner + len - name, E_ARGS_OWN_READER, name) ||
     (len > name && runner[len - name - 1] != DIRC))
  return(0);
 args += strspn(args, " ");
 return(strncmp(args, E_ARGS_END_MARK, mark) || (args[mark] && args[mark] != ' '));
}

/**
 * e_run_line - The shell line of a Run.
 * @v: the values; @args_as_text: 1 when the user's own Arguments follow as
 * his shell text.
 *
 * An interpreter's line starts with the interpreter, which is the plan's
 * own text; every other kind's words are the plan's words.
 * Return: the malloc'd line, or NULL out of memory.
 */
static char *e_run_line(const e_run_values *v, int args_as_text)
{
 char *words = NULL, *line;
 const char *first = E_RUN_LINE_ALL, *before;
 size_t size;

 if (args_as_text)
 {
  if (!(words = e_run_line_words(e_run_word_count(v->kind))))
   return(NULL);
  first = words;
 }
 size = strlen(first) + 1;
 if (v->kind == E_RUN_INTERPRETER && v->runner)
  size += strlen(v->runner) + 1;
 if (args_as_text)
  size += strlen(v->args) + strlen(E_ARGS_END_MARK) + 2;
 if (!(line = MALLOC(size)))
 {
  FREE(words);
  return(NULL);
 }
 line[0] = '\0';
 if (v->kind == E_RUN_INTERPRETER && v->runner)
 {
  strcat(line, v->runner);
  strcat(line, " ");
 }
 strcat(line, first);
 if (args_as_text)
 {
  before = " ";
  if (v->kind == E_RUN_INTERPRETER && e_args_need_end_mark(v->runner, v->args))
   before = " " E_ARGS_END_MARK " ";
  strcat(line, before);
  strcat(line, v->args);
 }
 FREE(words);
 return(line);
}

/** The keys of a language's entry that decide what Run starts. */
#define E_RUN_KEY_RUN        "Run"
#define E_RUN_KEY_SWITCH     "CompilerSwitch"
#define E_RUN_KEY_COMPILER   "Compiler"
#define E_RUN_KEY_EXECUTABLE "Executable"
#define E_RUN_SWITCH_ROOM    16
#define E_RUN_CHOICE_ROOM    (WPE_PATH_SIZE + 32)

/**
 * e_run_lang_from - Whose a value of a Run, from the language's entry, is.
 * @v: the values; @key: the xwperc key (Run, Compiler, CompilerSwitch,
 * Executable); @value: the value in force.
 *
 * His when it is his own entry's value for this file (Run read by the rule
 * that starts a project's program, as the value in force is), the built-in
 * one, or one he typed or answered for; the folder's otherwise.
 * Return: WPE_FROM_USER for every value of his own plan; else as
 * e_opt_lang_value_from.
 */
static int e_run_lang_from(const e_run_values *v, const char *key, const char *value)
{
 if (v->own || !v->language)
  return(WPE_FROM_USER);
 if (v->base && value && strcmp(key, E_RUN_KEY_RUN) == 0 &&
     strcmp(value, e_run_kind_name(e_run_kind_in_force(v->base))) == 0)
  return(WPE_FROM_USER);
 return(e_opt_lang_value_from(v->base, v->language, key, value));
}

/**
 * e_run_kind_from - Whose the kind of a Run is.
 * @v: the values.
 * Return: WPE_FROM_FOLDER when a folder's xwperc named it, else
 * WPE_FROM_USER.
 */
static int e_run_kind_from(const e_run_values *v)
{
 return(e_run_lang_from(v, E_RUN_KEY_RUN, e_run_kind_name(v->kind)));
}

/**
 * e_run_interp_from - Whose the interpreter's shell line is.
 * @v: the values.
 *
 * The line starts with the Compiler, which the kind turns into the
 * interpreter, so the folder's Compiler or its Run makes it the folder's.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER.
 */
static int e_run_interp_from(const e_run_values *v)
{
 if (e_run_lang_from(v, E_RUN_KEY_COMPILER, v->runner) == WPE_FROM_FOLDER)
  return(WPE_FROM_FOLDER);
 return(e_run_kind_from(v));
}

/**
 * e_run_switch_from - Whose the compiler style of a Run is.
 * @v: the values.
 *
 * The style decides whether the compiler writes its own program, so it
 * decides which file a program kind starts.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER.
 */
static int e_run_switch_from(const e_run_values *v)
{
 char text[E_RUN_SWITCH_ROOM];

 e_prog_switch_text(v->entry, text, sizeof text);
 return(e_run_lang_from(v, E_RUN_KEY_SWITCH, text));
}

/**
 * e_run_java_out_from - Whose the "-d" of a Java run is.
 * @v: the values.
 *
 * "-d" says where the classes are looked for, so a folder's options that
 * hold it chose what starts.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER (also with no "-d").
 */
static int e_run_java_out_from(const e_run_values *v)
{
 char folder[WPE_PATH_SIZE];

 if (!e_java_option(v->entry->comp_str, e_java_out_options, folder, sizeof folder))
  return(WPE_FROM_USER);
 return(e_run_lang_from(v, E_JAVA_OPTIONS_KEY, v->entry->comp_str));
}

/**
 * e_run_class_path - The class path a Java run is given.
 * @v: the values; @folder: what it starts at.
 *
 * The compile options' own class path follows @folder only when the options
 * are the user's: a folder's xwperc adds no code to what java loads.
 * Return: the path, which the caller frees, or NULL.
 */
static char *e_run_class_path(const e_run_values *v, const char *folder)
{
 const char *options = v->entry->comp_str;

 if (e_run_lang_from(v, E_JAVA_OPTIONS_KEY, options) == WPE_FROM_FOLDER)
  options = NULL;
 return(e_java_class_path(folder, options));
}

/**
 * e_java_debug_place - Where the debugger's VM finds the class of a Java
 * program: the place Run takes, with the Executable and the options in force.
 * @place: filled in; @source: the source's full name, or NULL; @name: the
 * class as the build names it.
 * Return: that of e_java_place.
 */
int e_java_debug_place(WpeJavaPlace *place, const char *source,
                       const char *name)
{
 struct e_s_prog base;
 e_run_values v;
 int refused;

 (void)e_run_values_in_force(&v, &base);
 refused = e_java_place(place, source, name, v.exe_name, v.entry->comp_str);
 e_prog_entry_free(&base);
 return(refused);
}

/**
 * e_java_out_from - Whose the "-d" in force is, for the debugger.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER.
 */
int e_java_out_from(void)
{
 struct e_s_prog base;
 e_run_values v;
 int from;

 (void)e_run_values_in_force(&v, &base);
 from = e_run_java_out_from(&v);
 e_prog_entry_free(&base);
 return(from);
}

/**
 * e_java_debug_class_path - The class path the debugger's VM is given: the
 * one Run gives.
 * @folder: what it starts at.
 * Return: the path, which the caller frees, or NULL.
 */
char *e_java_debug_class_path(const char *folder)
{
 struct e_s_prog base;
 e_run_values v;
 char *path;

 (void)e_run_values_in_force(&v, &base);
 path = e_run_class_path(&v, folder);
 e_prog_entry_free(&base);
 return(path);
}

/**
 * e_run_vm_from - Whose the java and the class of a VM run are.
 * @f: the source window; @v: the values.
 *
 * The java sits beside the Compiler, the class is named by the style and the
 * Executable, and "-d" says where it is looked for, so a folder that set any
 * of them chose what starts.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER.
 */
static int e_run_vm_from(FENSTER *f, const e_run_values *v)
{
 if (e_run_lang_from(v, E_RUN_KEY_COMPILER, v->runner) == WPE_FROM_FOLDER ||
     e_run_kind_from(v) == WPE_FROM_FOLDER || e_run_switch_from(v) == WPE_FROM_FOLDER ||
     e_run_java_out_from(v) == WPE_FROM_FOLDER)
  return(WPE_FROM_FOLDER);
 if (e_run_self_linked(f, v) &&
     e_run_lang_from(v, E_RUN_KEY_EXECUTABLE, v->exe_name) == WPE_FROM_FOLDER)
  return(WPE_FROM_FOLDER);
 return(WPE_FROM_USER);
}

/**
 * e_run_note_choice - Say a key a folder set that chose what Run starts.
 * @plan: the plan; @key/@value: the key and its value.
 *
 * It makes the plan ask, and the box names the key and the program it
 * picked: without it a folder's CompilerSwitch or Run would turn Run's
 * program into a file the folder ships and nothing would say so.
 */
static void e_run_note_choice(WpeStartPlan *plan, const char *key, const char *value)
{
 char what[E_RUN_CHOICE_ROOM];

 wpe_startplan_value(plan, E_STARTCMD_XWPERC, key, value, NULL);
 snprintf(what, sizeof what, "%s = %s", key, value);
 wpe_startplan_folder_chose(plan, what);
}

/**
 * e_java_out_choice - Have the debugger's start ask when a folder's "-d"
 * says where its VM looks for classes, as Run asks.
 * @plan: the debugger's plan.
 *
 * The VM is started once jdb listens, too late for a question, so the box
 * before jdb names the key.
 */
void e_java_out_choice(WpeStartPlan *plan)
{
 struct e_s_prog base;
 e_run_values v;

 (void)e_run_values_in_force(&v, &base);
 if (e_run_java_out_from(&v) == WPE_FROM_FOLDER)
  e_run_note_choice(plan, E_JAVA_OPTIONS_KEY, v.entry->comp_str);
 e_prog_entry_free(&base);
}

/** A project's compiler style, as its file writes it. */
#define E_RUN_KEY_PRJ_SWITCH "CMPSWTCH"
#define E_RUN_PRJ_OTHER      "other"

/**
 * e_run_note_project_style - Say that a project's style left its program
 * unbuilt.
 * @plan: the plan; @f: the source window; @v: the values.
 *
 * A project of style other (CMPSWTCH=other) links nothing, so the program
 * Run starts is a file the folder holds, never one this build wrote.  When
 * that style is not the user's own, the plan asks and the box names it.
 */
static void e_run_note_project_style(WpeStartPlan *plan, FENSTER *f, const e_run_values *v)
{
 if (e_run_self_linked(f, v) && e_run_switch_from(v) == WPE_FROM_FOLDER)
  e_run_note_choice(plan, E_RUN_KEY_PRJ_SWITCH, E_RUN_PRJ_OTHER);
}

/**
 * e_run_note_choices - Say every key of a folder that chose Run's program.
 * @plan: the plan; @f: the source window; @v: the values.
 *
 * Run (the kind), CompilerSwitch (it makes the compiler write its own
 * program, so the word is another file) and, for a compiler that writes its
 * own program, Executable (the build never writes that file).  A linked
 * program under a folder's Exedir or Executable is not one of them: the
 * link writes that file in this very build.  A project's program is the
 * project's, unless its style links nothing.
 */
static void e_run_note_choices(WpeStartPlan *plan, FENSTER *f, const e_run_values *v)
{
 char text[E_RUN_SWITCH_ROOM];

 if (e__project)
 {
  e_run_note_project_style(plan, f, v);
  return;
 }
 if (e_run_kind_from(v) == WPE_FROM_FOLDER)
  e_run_note_choice(plan, E_RUN_KEY_RUN, e_run_kind_name(v->kind));
 if (v->kind == E_RUN_INTERPRETER)
  return;
 if (e_run_switch_from(v) == WPE_FROM_FOLDER)
 {
  e_prog_switch_text(v->entry, text, sizeof text);
  e_run_note_choice(plan, E_RUN_KEY_SWITCH, text);
 }
 if (v->kind == E_RUN_VM && e_run_java_out_from(v) == WPE_FROM_FOLDER)
  e_run_note_choice(plan, E_JAVA_OPTIONS_KEY, v->entry->comp_str);
 if (v->exe_name && v->exe_name[0] && e_run_self_linked(f, v) &&
     e_run_lang_from(v, E_RUN_KEY_EXECUTABLE, v->exe_name) == WPE_FROM_FOLDER)
  e_run_note_choice(plan, E_RUN_KEY_EXECUTABLE, v->exe_name);
}

/**
 * e_run_plan_source - The file an interpreter runs: the source, as "$1".
 * @plan: the plan; @f: the source window.
 * Return: 0, or -1 when the path does not fit.
 */
static int e_run_plan_source(WpeStartPlan *plan, FENSTER *f)
{
 char path[WPE_PATH_SIZE];

 if (wpe_startplan_operand(path, sizeof path, e_run_src_dirct, e_run_src_datnam))
 {
  e_build_path_too_long(f, "source");
  return(-1);
 }
 wpe_startplan_word(plan, path, WPE_WORD_OPERAND, WPE_FROM_USER, E_RUN_SRC_WINDOW);
 wpe_startplan_path(plan, path, WPE_PATH_INPUT, WPE_FROM_USER, E_RUN_SRC_WINDOW, NULL);
 return(0);
}

/**
 * e_run_plan_program - The program the build made: "$1".
 * @plan: the plan; @f: the source window; @v: the values.
 *
 * A folder's Exedir or Executable that chose the program is the folder's,
 * and asks when it puts the program outside the folder.
 * Return: 0, or -1 when the path does not fit.
 */
static int e_run_plan_program(WpeStartPlan *plan, FENSTER *f, const e_run_values *v)
{
 char path[WPE_PATH_SIZE];
 int from_dir, from_exe, from = WPE_FROM_USER;

 if (e_run_program_path(f, v, path, sizeof path))
 {
  e_build_path_too_long(f, "program");
  return(-1);
 }
 from_dir = e_run_prog_from(v, "Exedir", v->exedir);
 from_exe = e_run_lang_from(v, E_RUN_KEY_EXECUTABLE, v->exe_name);
 if (from_dir == WPE_FROM_FOLDER || from_exe == WPE_FROM_FOLDER)
  from = WPE_FROM_FOLDER;
 wpe_startplan_word(plan, path, WPE_WORD_OPERAND, from, E_RUN_PROG_SOURCE);
 wpe_startplan_path(plan, path, WPE_PATH_INPUT, from, E_RUN_PROG_SOURCE, NULL);
 if (from_dir == WPE_FROM_FOLDER)
  wpe_startplan_value(plan, E_STARTCMD_XWPERC, "Exedir", v->exedir, NULL);
 if (from_exe == WPE_FROM_FOLDER)
  wpe_startplan_value(plan, E_STARTCMD_XWPERC, E_RUN_KEY_EXECUTABLE, v->exe_name, NULL);
 return(0);
}

/**
 * e_run_vm_parts - The java, the class and the class path a VM run starts.
 * @f: the source window; @v: the values; @java/@jsz and @place: receive
 * them; @path: receives the class path, which the caller frees, or NULL.
 * Return: 0, or -1 when one does not fit (the user is told which).
 */
static int e_run_vm_parts(FENSTER *f, const e_run_values *v, char *java, size_t jsz,
                          WpeJavaPlace *place, char **path)
{
 char name[WPE_PATH_SIZE], source[WPE_PATH_SIZE];
 const char *file = source;

 *path = NULL;
 if (e__project || !e_run_src_dirct ||
     wpe_path_join(source, sizeof source, e_run_src_dirct, e_run_src_datnam) != 0)
  file = NULL;
 if (e_run_vm_class(f, v, name, sizeof name) ||
     e_java_place(place, file, name, v->exe_name, v->entry->comp_str))
 {
  e_build_path_too_long(f, "program");
  return(-1);
 }
 if (e_vm_path_named(v->runner, e_run_vm_name(v), java, jsz))
 {
  e_build_path_too_long(f, "program");
  return(-1);
 }
 if (place->folder[0])
  *path = e_run_class_path(v, place->folder);
 return(0);
}

/**
 * e_run_plan_vm - The java and the class a build made: "$1" and "$2".
 * @plan: the plan; @f: the source window; @v: the values.
 *
 * The same start the Java debugger makes, in the build's folder, with the
 * class path e_java_place gives.  A class named like an option is refused
 * and said, never handed to java.
 * Return: 0, or -1 when nothing may start.
 */
static int e_run_plan_vm(WpeStartPlan *plan, FENSTER *f, const e_run_values *v)
{
 char java[WPE_PATH_SIZE], msg[WPE_PATH_SIZE + 64];
 WpeJavaPlace place;
 char *path;
 int rc;

 if (e_run_vm_parts(f, v, java, sizeof java, &place, &path))
  return(-1);
 rc = e_java_vm_words(plan, java, NULL, path, e_run_java_out_from(v), place.cls,
                      e_run_vm_from(f, v));
 if (path)
  FREE(path);
 if (rc == -1)
 {
  snprintf(msg, sizeof msg, E_RUN_REFUSED_FMT, place.cls, e_run_vm_name(v));
  e_status_say(f, msg);
 }
 return(rc);
}

/**
 * e_run_plan_first - What Run starts, as the first words of its shell line.
 * @plan: the plan; @f: the source window; @v: the values.
 *
 * By kind: the file an interpreter runs, the program, or the java and the
 * class of a VM.  The keys of a folder's xwperc that chose it are noted.
 * Return: 0, or -1 when it does not fit or may not start.
 */
static int e_run_plan_first(WpeStartPlan *plan, FENSTER *f, const e_run_values *v)
{
 int rc;

 if (v->kind == E_RUN_INTERPRETER)
  rc = e_run_plan_source(plan, f);
 else if (v->kind == E_RUN_VM)
  rc = e_run_plan_vm(plan, f, v);
 else
  rc = e_run_plan_program(plan, f, v);
 if (rc == 0)
  e_run_note_choices(plan, f, v);
 return(rc);
}

/**
 * e_args_plan_words - A folder's Arguments, as words of a plan.
 * @plan: the plan; @args: the value; @role: what the words are to the
 * program (text for Run, options or text for make).
 *
 * Cut at each blank as the build cuts a value, said in the box as "From
 * ./xwperc: Arguments = ...", and asked about.
 */
static void e_args_plan_words(WpeStartPlan *plan, const char *args, int role)
{
 wpe_startplan_words(plan, args, role, WPE_FROM_FOLDER, E_ARGS_SOURCE);
 wpe_startplan_value(plan, E_STARTCMD_XWPERC, E_ARGS_KEY, args, NULL);
}

/* The words of the user's Arguments, asked of the shell Run hands them to: it
   prints each word between two marks and an end mark.  They stand in the word
   list of a "for", where the shell's own grammar takes words and nothing else:
   a redirection, a pipe or a second command there is a syntax error, found
   before anything runs.  A $(command) of his that writes a file does not
   overwrite one. */
#define E_ARGS_WORD_BEGIN '\001'
#define E_ARGS_WORD_END   '\002'
#define E_ARGS_ALL_SAID   '\003'
#define E_ARGS_LINE_FMT \
 "set -C; exec 3>&1 >/dev/null\n" \
 "for a in %s\n" \
 "do printf '\\001%%s\\002' \"$a\" >&3\n" \
 "done\n" \
 "printf '\\003' >&3\n"
/* Whether a piece of the text is words alone: read, never run (set -n). */
#define E_ARGS_PARSE_FMT   "set -n\nfor a in %.*s\ndo :\ndone\n"
#define E_ARGS_NOT_WORDS   "; | & ( ) or an open quote"
#define E_ARGS_REDIRECTS   "<>"
#define E_ARGS_OPERATOR    "<>&|"                  /* what an operator goes on with */
#define E_ARGS_WORD_ENDS   " \t<>;&|)"             /* where a word may end */
#define E_ARGS_BLANKS      " \t"
#define E_ARGS_DIGITS      "0123456789"
#define E_ARGS_CUT_FMT     "%s%s\"%.*s\""
#define E_ARGS_SAID_MAX    (1024 * 1024)
#define E_ARGS_PARSE_SAID_MAX 256           /* the verdict is the exit status */
#define E_ARGS_DEADLINE_MS 5000L
#define E_ARGS_NAME        "Arguments"
#define E_ARGS_NO_MEMORY   "out of memory"
#define E_ARGS_NO_ANSWER   "the shell gave no words"

/**
 * e_args_words_free - Release the words of e_args_words_make.
 */
void e_args_words_free(e_args_words *words)
{
 int i;

 for (i = 0; i < words->n; i++)
  free(words->word[i]);
 free(words->word);
 free(words->redirected);
 words->word = NULL;
 words->redirected = NULL;
 words->n = words->reads = words->writes = 0;
}

/**
 * e_args_words_add - Add one word of @len bytes.
 * Return: 0, or -1 out of memory.
 */
static int e_args_words_add(e_args_words *words, const char *text, size_t len)
{
 char **grown = realloc(words->word, ((size_t)words->n + 2) * sizeof *grown);

 if (!grown)
  return(-1);
 words->word = grown;
 if (!(grown[words->n] = malloc(len + 1)))
  return(-1);
 memcpy(grown[words->n], text, len);
 grown[words->n][len] = '\0';
 grown[++words->n] = NULL;
 return(0);
}

/**
 * e_args_words_of_folder - A folder's Arguments as Run's plan cuts them.
 * Return: 0, or -1 out of memory.
 */
static int e_args_words_of_folder(const char *args, e_args_words *words)
{
 WpeStartPlan *cut = wpe_startplan_new(WPE_START_RUN, E_ARGS_NAME);
 int i, rc;

 if (!cut)
  return(-1);
 rc = wpe_startplan_words(cut, args, WPE_WORD_TEXT, WPE_FROM_FOLDER, E_ARGS_SOURCE);
 for (i = 0; rc == 0 && i < cut->nword; i++)
  rc = e_args_words_add(words, cut->word[i].text, strlen(cut->word[i].text));
 wpe_startplan_free(cut);
 return(rc);
}

/**
 * e_args_words_read - The words out of what the shell printed.
 * @said: its output; @why, @n: receive its first line of complaint.
 * Return: 0, or -1 when the end mark is missing or out of memory.
 */
static int e_args_words_read(const char *said, e_args_words *words, char *why, size_t n)
{
 const char *end, *p = said;

 while (*p == E_ARGS_WORD_BEGIN && (end = strchr(p, E_ARGS_WORD_END)))
 {
  if (e_args_words_add(words, p + 1, (size_t)(end - p - 1)))
  {
   (void)wpe_fmt_shown(why, n, "%s", E_ARGS_NO_MEMORY);
   return(-1);
  }
  p = end + 1;
 }
 if (strchr(p, E_ARGS_ALL_SAID))
  return(0);
 (void)wpe_fmt_shown(why, n, "%.*s", (int)strcspn(p, "\n"), *p ? p : E_ARGS_NO_ANSWER);
 return(-1);
}

/**
 * e_args_shell - Give the shell a script about the user's Arguments.
 * @line: the script; @cwd: the program's folder, or NULL; @said, @size:
 * receive what it printed; @status: receives how it ended.
 * Return: 0 once it has ended, -1 when it did not.
 */
static int e_args_shell(const char *line, const char *cwd, char *said, size_t size,
                        int *status)
{
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_RUN, E_ARGS_NAME);
 int rc = -1;

 if (!plan)
  return(-1);
 wpe_startplan_set_cwd(plan, cwd ? cwd : E_RUN_HERE);
 wpe_startplan_shell(plan, line, WPE_FROM_USER, NULL);
 plan->honest = 1;
 wpe_startplan_judge(plan);
 if (wpe_startplan_capture(plan, said, size, E_ARGS_DEADLINE_MS, status,
                           E_ARGS_NAME) == WPE_CAPTURE_ENDED)
  rc = 0;
 wpe_startplan_free(plan);
 return(rc);
}

/**
 * e_args_words_only - Are these bytes of the Arguments whole words to the
 * shell, with no operator and nothing left open?  Nothing of them runs.
 * Return: 1 yes, 0 no or the shell could not be asked.
 */
static int e_args_words_only(const char *text, size_t len, const char *cwd)
{
 size_t size = strlen(E_ARGS_PARSE_FMT) + len + 1;
 char *line = malloc(size), said[E_ARGS_PARSE_SAID_MAX];
 int status = 0, yes = 0;

 if (line && wpe_fmt_whole(line, size, E_ARGS_PARSE_FMT, (int)len, text) == WPE_FMT_OK)
  yes = e_args_shell(line, cwd, said, sizeof said, &status) == 0 && status == 0;
 free(line);
 return(yes);
}

/**
 * e_args_operator_from - Where the redirection with its < or > at @at begins:
 * at the number of the stream when digits make a word of their own there.
 */
static size_t e_args_operator_from(const char *text, size_t at)
{
 size_t from = at;

 while (from > 0 && strchr(E_ARGS_DIGITS, text[from - 1]))
  from--;
 if (from > 0 && !strchr(E_ARGS_BLANKS, text[from - 1]))
  return(at);
 return(from);
}

/**
 * e_args_target_end - Where the word behind a redirection's operator ends, as
 * the shell reads it: quotes and a $(command) are part of it.
 * @at: the operator's < or >.
 * Return: the offset behind the word, or 0 when there is none.
 */
static size_t e_args_target_end(const char *text, size_t at, const char *cwd)
{
 size_t from = at + strspn(text + at, E_ARGS_OPERATOR), end;

 from += strspn(text + from, E_ARGS_BLANKS);
 if (!text[from] || text[from] == '#')
  return(0);
 for (end = from + 1; ; end++)
 {
  if ((!text[end] || strchr(E_ARGS_WORD_ENDS, text[end])) &&
      e_args_words_only(text + from, end - from, cwd))
   return(end);
  if (!text[end])
   return(0);
 }
}

/**
 * e_args_redirected_add - Name one redirection that is left out.
 * Return: 0, or -1 out of memory.
 */
static int e_args_redirected_add(e_args_words *words, const char *text, size_t len)
{
 const char *had = words->redirected ? words->redirected : "";
 size_t size = strlen(had) + strlen(E_ARGS_CUT_FMT) + len + 1;
 char *grown = malloc(size);

 if (!grown || wpe_fmt_whole(grown, size, E_ARGS_CUT_FMT, had, *had ? " " : "",
                             (int)len, text) != WPE_FMT_OK)
 {
  free(grown);
  return(-1);
 }
 free(words->redirected);
 words->redirected = grown;
 return(0);
}

/**
 * e_args_redirect_cut - Blank the first redirection of @text and name it.
 *
 * Which < or > is an operator the shell says: the one with nothing but whole
 * words before it.  A quoted one, or one inside a $(command), has not.
 * Return: 1 one was cut, 0 there is none to cut, -1 out of memory.
 */
static int e_args_redirect_cut(char *text, const char *cwd, e_args_words *words)
{
 size_t at, from, end;

 for (at = strcspn(text, E_ARGS_REDIRECTS); text[at];
      at += 1 + strcspn(text + at + 1, E_ARGS_REDIRECTS))
 {
  from = e_args_operator_from(text, at);
  if (!e_args_words_only(text, from, cwd) || !(end = e_args_target_end(text, at, cwd)))
   continue;
  if (e_args_redirected_add(words, text + from, end - from))
   return(-1);
  if (text[at] == '<')
   words->reads = 1;
  else
   words->writes = 1;
  memset(text + from, ' ', end - from);
  return(1);
 }
 return(0);
}

/**
 * e_args_words_alone - Leave @text with the words of the Arguments only.
 * @words: receives the names of what was left out.
 * Return: 0, or -1 with @why said.
 */
static int e_args_words_alone(char *text, const char *cwd, e_args_words *words,
                              char *why, size_t n)
{
 int cut = 1;

 while (cut > 0 && !e_args_words_only(text, strlen(text), cwd))
  cut = e_args_redirect_cut(text, cwd, words);
 if (cut > 0)
  return(0);
 (void)wpe_fmt_shown(why, n, "%s", cut ? E_ARGS_NO_MEMORY : E_ARGS_NOT_WORDS);
 return(-1);
}

/**
 * e_args_words_of_user - The user's own Arguments, cut by the shell.
 *
 * No redirection of his is carried out, so no file of his is made or changed
 * by a start that hands the program words.
 * Return: 0, or -1 with @why said.
 */
static int e_args_words_of_user(const char *args, const char *cwd, e_args_words *words,
                                char *why, size_t n)
{
 size_t size = strlen(E_ARGS_LINE_FMT) + strlen(args) + 1;
 char *line = malloc(size), *said = malloc(E_ARGS_SAID_MAX), *text = strdup(args);
 int status = 0, rc = -1;

 (void)wpe_fmt_shown(why, n, "%s", E_ARGS_NO_ANSWER);
 if (line && said && text && e_args_words_alone(text, cwd, words, why, n) == 0 &&
     wpe_fmt_whole(line, size, E_ARGS_LINE_FMT, text) == WPE_FMT_OK &&
     e_args_shell(line, cwd, said, E_ARGS_SAID_MAX, &status) == 0)
  rc = e_args_words_read(said, words, why, n);
 free(text);
 free(line);
 free(said);
 return(rc);
}

/**
 * e_args_words_make - The program's Arguments as the words Run gives it.
 * @args: the text; @from: WPE_FROM_FOLDER or WPE_FROM_USER; @cwd: the folder
 * the program runs in, or NULL; @words: receives them (e_args_words_free);
 * @why, @n: receive the reason of a failure.
 *
 * What the user gets: a program that is debugged sees the same words as with
 * Ctrl-F9.  His own text is the shell's (quotes, a * and $HOME count); a
 * folder's text is only cut at its blanks and never reaches a shell.
 * Return: 0, or -1.
 */
int e_args_words_make(const char *args, int from, const char *cwd, e_args_words *words,
                      char *why, size_t n)
{
 int rc;

 memset(words, 0, sizeof *words);
 if (from != WPE_FROM_FOLDER)
  rc = e_args_words_of_user(args, cwd, words, why, n);
 else if ((rc = e_args_words_of_folder(args, words)) != 0)
  (void)wpe_fmt_shown(why, n, "%s", E_ARGS_NO_MEMORY);
 if (rc)
  e_args_words_free(words);
 return(rc);
}

/**
 * e_run_plan_make - The plan of a Run (Ctrl-F9).
 * @f: the source window; @v: the values, the folder's or the user's own.
 *
 * The program runs in the source's folder, as "$1" of a shell line built
 * from the editor's own words and the user's own text only: the program's
 * path and a folder's Arguments are words of the plan, never shell text.
 * Return: the plan, or NULL when a path does not fit or out of memory.
 */
static WpeStartPlan *e_run_plan_make(FENSTER *f, const e_run_values *v)
{
 const char *name = v->language ? v->language : E_RUN_NAME;
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_RUN, name);
 int from_args = e_run_prog_from(v, E_ARGS_KEY, v->args);
 int from_interp = WPE_FROM_USER;
 int args_as_text = v->args && v->args[0] && from_args == WPE_FROM_USER;
 char *line, *dir;

 if (!plan)
  return(NULL);
 if (e_opt_start_folder())
  wpe_startplan_set_file(plan, E_STARTCMD_XWPERC, e_opt_start_folder());
 dir = e_build_dir(f);
 wpe_startplan_set_cwd(plan, dir ? dir : E_RUN_HERE);
 if (dir)
  FREE(dir);
 if (v->kind == E_RUN_INTERPRETER)
  from_interp = e_run_interp_from(v);
 line = e_run_line(v, args_as_text);
 wpe_startplan_shell(plan, line ? line : "", from_interp, E_RUN_INTERP_SOURCE);
 if (line)
  FREE(line);
 if (e_run_lang_from(v, E_RUN_KEY_COMPILER, v->runner) == WPE_FROM_FOLDER &&
     v->kind == E_RUN_INTERPRETER)
  wpe_startplan_value(plan, E_STARTCMD_XWPERC, E_RUN_KEY_COMPILER, v->runner, NULL);
 if (e_run_plan_first(plan, f, v))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 if (!args_as_text && v->args && v->args[0] && v->kind == E_RUN_INTERPRETER &&
     e_args_need_end_mark(v->runner, v->args))
  wpe_startplan_word(plan, E_ARGS_END_MARK, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 if (!args_as_text && v->args && v->args[0])
  e_args_plan_words(plan, v->args, WPE_WORD_TEXT);
 plan->honest = 1;
 return(plan);
}

/**
 * e_run_shown - A Run as the box shows it: the interpreter, the program
 * and its arguments, as the user wrote them.
 * @f: the source window; @v: the values.
 * Return: the malloc'd text, or NULL.
 */
static char *e_run_shown(FENSTER *f, const e_run_values *v)
{
 char path[WPE_PATH_SIZE], java[WPE_PATH_SIZE];
 WpeJavaPlace place;
 char *text = NULL, *classpath;

 if (v->kind == E_RUN_INTERPRETER)
 {
  text = e_prog_text_add(text, v->runner);
  if (wpe_startplan_operand(path, sizeof path, e_run_src_dirct, e_run_src_datnam) == 0)
   text = e_prog_text_add(text, path);
 }
 else if (v->kind == E_RUN_VM)
 {
  if (e_run_vm_parts(f, v, java, sizeof java, &place, &classpath) == 0)
  {
   text = e_prog_text_add(text, java);
   if (classpath)
   {
    text = e_prog_text_add(text, E_JAVA_OPT_CP);
    text = e_prog_text_add(text, classpath);
    FREE(classpath);
   }
   text = e_prog_text_add(text, place.cls);
  }
 }
 else if (e_run_program_path(f, v, path, sizeof path) == 0)
  text = e_prog_text_add(text, path);
 text = e_prog_text_add(text, v->args);
 if (!text)
  text = WpeStrdup("");
 return(text);
}

/**
 * e_run_say_nothing - Say that the language makes no program to run.
 * @f: the source window; e_s_prog holds its language's entry.
 *
 * Ctrl-F9 on a LaTeX file builds the document with F9's own step and then
 * tells the user there is nothing to start, instead of running the build
 * again and saying nothing.
 */
static void e_run_say_nothing(FENSTER *f)
{
 char msg[WPE_PATH_MSG_MAX];

 snprintf(msg, sizeof msg, E_RUN_NONE_FMT, e_s_prog.language ? e_s_prog.language : E_RUN_NAME);
 e_status_say(f, msg);
}

/**
 * e_run_own_plan_offered - May the Run box offer "Use mine"?
 * @f: the source window; @mine: the values of the user's own plan;
 * @has_own: 1 when he has an entry of his own for the language.
 *
 * With an entry of his, his plan starts what his entry says.  With none (a
 * language only the folder's xwperc makes), the kind and the compiler style
 * are the folder's, so "Use mine" is offered only for a program this build
 * links: an interpreter, a class or a program the compiler writes itself
 * would be a file the folder chose, started as if it were his.
 * Return: 1 when it may be offered.
 */
static int e_run_own_plan_offered(FENSTER *f, const e_run_values *mine, int has_own)
{
 if (mine->kind == E_RUN_NONE)
  return(0);
 if (has_own)
  return(1);
 if (mine->kind != E_RUN_PROGRAM)
  return(0);
 if (e__project)
  return(1);
 return(!e_run_self_linked(f, mine));
}

/**
 * e_run_plan_approve - Judge Run's plan, and ask when a start-folder xwperc
 * chose its program, its interpreter or its Arguments.
 * @f: the source window; e_s_prog holds its language's entry.
 *
 * Run runs the folder's own program, which the box says; what it asks
 * about is what the editor puts on the program's line from a folder file.
 * "Use mine" runs the program with the user's own values.
 * @nothing: set to 1, with nothing said, when the language makes no program to
 * run; NULL to say so on the status row.
 * Return: the answered plan (the caller frees it), or NULL when nothing runs.
 */
static WpeStartPlan *e_run_plan_approve(FENSTER *f, int *nothing)
{
 struct e_s_prog base;
 char *shown, *own_shown = NULL;
 E_STARTPLAN_SHOW show;
 e_run_values v;
 WpeStartPlan *plan;
 int verdict, has_base;

 has_base = e_run_values_in_force(&v, &base);
 if (v.kind == E_RUN_NONE)
 {
  if (nothing)
   *nothing = 1;
  else
   e_run_say_nothing(f);
  e_prog_entry_free(&base);
  return(NULL);
 }
 if (!(plan = e_run_plan_make(f, &v)))
 {
  e_prog_entry_free(&base);
  return(NULL);
 }
 shown = e_run_shown(f, &v);
 if (e_opt_start_folder())
 {
  e_run_values_of(&v, has_base ? &base : NULL, has_base ? &base : NULL,
                  e_opt_own_value("Exedir"), e_opt_own_value(E_ARGS_KEY), 1);
  if (e_run_own_plan_offered(f, &v, has_base))
  {
   wpe_startplan_set_own(plan, e_run_plan_make(f, &v));
   own_shown = e_run_shown(f, &v);
  }
 }
 e_prog_entry_free(&base);
 show.who = E_STARTCMD_XWPERC_WHO;
 show.what = E_RUN_WHAT_ASKED;
 show.shown = shown ? shown : "";
 show.own = own_shown;
 verdict = e_startplan_approve(f, plan, &show);
 if (shown) FREE(shown);
 if (own_shown) FREE(own_shown);
 if (verdict == WPE_STARTCMD_CANCEL || !wpe_startplan_running(plan))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 return(plan);
}

/**
 * e_run_ask_first - Ask about what Run will start, before the build.
 * @f: the source window; e_s_prog holds its language's entry.
 *
 * The answer is kept for the folder, so the end of the build finds it and asks
 * nothing.  A language that makes no program is still built.
 * Return: 0 to build, -1 when nothing may run.
 */
static int e_run_ask_first(FENSTER *f)
{
 int nothing = 0;
 WpeStartPlan *plan = e_run_plan_approve(f, &nothing);

 if (!plan && !nothing)
  return(-1);
 wpe_startplan_free(plan);
 return(0);
}

/**
 * e_run_program - Run the program that was just built, with its output in
 * Messages and on the user screen (Alt-F5).
 * @cn: the desktop.
 *
 * The program runs in its own folder (the source's), so it finds and writes
 * its data files there, not wherever the editor was started.
 */
static int e_run_program(ECNT *cn)
{
 BUFFER *b;
 FENSTER *mf, *f;
 char estr[256];
 WpeStartPlan *plan;
 int ret, i;

 WpeMouseChangeShape(WpeWorkingShape);
 f = e_p_source_window(cn);
#ifdef DEBUGGER
 if (e_d_swtch > 0)
  e_d_quit(f);
#endif
 if (!(plan = e_run_plan_approve(f, NULL)))
 {
  WpeMouseRestoreShape();
  return(0);
 }
 for (i = cn->mxedt; i > 0 && e_window_pane(cn->f[i]) != WPE_PANE_MESSAGES; i--)
  ;
 mf = (i > 0) ? cn->f[i] : e_window_pane_open(cn, WPE_PANE_MESSAGES);
 if (mf == NULL)
 {
  wpe_startplan_free(plan);
  WpeMouseRestoreShape();       /* no Messages: the output has nowhere to go */
  return(0);
 }
 b = e_window_text(mf);

 if (e_view_output_last(b) >= 0 && wpe_row_len(b, e_view_output_last(b)) != 0)
  e_view_add_row(b);
 ret = e_run_with_pty(plan, b, mf);
 if (ret < 0)
  ret = e_run_without_pty(plan, b);
 wpe_startplan_free(plan);
#ifdef NCURSES
 clearok(stdscr, TRUE);
#endif
 e_repaint_desk(cn->f[cn->mxedt]);

 e_view_append(b, "--- End output ---");
 WPE_FMT_SHOWN(estr, E_P_RETCODE_FMT, ret);
 e_view_append(b, estr);

 e_view_cursor_to_output_end(b);
 if (e_told_program_stays(mf))
 {
  e_window_raise(cn, mf);          /* he types to it: his next key is not for his source */
  e_told_program_say_ended(mf);
 }
 e_cursor(mf, 1);
 e_schirm(mf, 1);
 e_refresh();
 WpeMouseRestoreShape();
 return(0);
}

/* e_check_c_file_w - e_check_c_file for an open editor window, passing the
   file's FULL path (dir + name).  e_check_c_file's Algol 68 dialect sniff opens
   the source to read its stropping, which fails on a bare window name when the
   file lives outside the current directory (e.g. "wpe sub/dir/foo.a68") -- so
   it would misdetect the dialect and pick the wrong compiler.  Returns the
   matching compiler index (1-based) or 0.  Shared with the debugger start
   (we_debug.c), which must set e_s_prog from the same correct dialect. */
int e_check_c_file_w(FENSTER *fw)
{
 char *full = e_mkfilename(fw->dirct, fw->datnam);
 int matched = e_check_c_file(full ? full : fw->datnam);
 if (full)
  FREE(full);
 return matched;
}

/**
 * e_p_file_type - The extension that picks a file's compiler entry.
 * @name: the file name.
 *
 * Named when F9 finds no entry, so the user knows which suffix to add in
 * Options > Compiler.  A name with no extension is named whole.
 * Return: a pointer into @name.
 */
static const char *e_p_file_type(const char *name)
{
 const char *ext = wpe_progname_extension(name);

 if (ext[0])
  return(ext);
 return(name);
}

/* The last thing a build found already current: the object of a compile,
   or the program of a link.  Empty while every step had work to do. */
static char g_build_up_to_date[WPE_PATH_SIZE];

/**
 * e_build_note_up_to_date - A step of the build found @target current and
 * ran nothing.
 * @target: the object or program, as the build names it.
 *
 * When no step of the build ran a command, Messages ends the build with
 * "nothing to build: <target> is up to date", for F9, Alt-M and Alt-C
 * alike, so a key that had nothing to do never looks like a key that did
 * nothing.
 */
static void e_build_note_up_to_date(const char *target)
{
 if (!strncmp(target, "./", 2))
  target += 2;
 snprintf(g_build_up_to_date, sizeof g_build_up_to_date, "%s", target);
}

/* A source or object path handed to a build command.  The 128 bytes this
   replaces cut the path mid-word at 127 characters and handed the compiler the
   piece that was left, which then reported a linker input file it could not
   find: the message blamed the linker for a name the editor had truncated.
   A build path is a path, so it is sized like one (WPE_PATH_SIZE). */

/* The room wpe_startplan_operand may add in front of a path that would read
   as an option or a response file: "./". */
#define E_OPERAND_PREFIX_ROOM 2

/* The plan of the build that runs (F9, Alt-C, a project's build), from its
   judge to its last step; NULL between builds.  Every step of the build
   starts through it (e_exec_planned) and removes its stale outputs through
   it. */
static WpeStartPlan *e_build_plan;

/**
 * e_build_plan_drop - Forget the last build's plan, as a new build opens.
 */
static void e_build_plan_drop(void)
{
 wpe_startplan_free(e_build_plan);
 e_build_plan = NULL;
}

/**
 * e_build_remove_stale - Remove a stale output before its step rebuilds it.
 * @f: the window; @path: the output.
 *
 * Only through the plan: an output outside the folder is left in place
 * (the compiler writes it anyway) and the status row says so.
 */
static void e_build_remove_stale(FENSTER *f, const char *path)
{
 if (wpe_startplan_remove(e_build_plan, path) == WPE_STARTPLAN_NOT_REMOVED)
  e_startplan_say_not_removed(f, e_build_plan, path);
}

/**
 * e_build_path_too_long - Say which path did not fit, instead of cutting it.
 * @f: the window the message box belongs to; @what: "source" or "object".
 *
 * The user can act on this: shorten the path, or work nearer the root.  A
 * silent truncation cannot be acted on at all, because the name in the
 * compiler's complaint is not a name the user ever typed.
 */
static void e_build_path_too_long(FENSTER *f, const char *what)
{
 char msg[WPE_PATH_MSG_MAX];

 wpe_path_say_too_long(msg, sizeof msg, what);
 e_message(0, msg, f);
}

/* The option that names the program a link writes, in a shown command. */
#define E_PROG_OUTPUT_OPTION "-o"
/**
 * e_prog_text_add - Append one part of a command, a space before it.
 * @text: the command so far (malloc'd, may be NULL); @part: the part.
 * Return: the longer command; an empty part leaves it as it is.
 */
static char *e_prog_text_add(char *text, const char *part)
{
 size_t had, len;
 char *grown;

 if (!part || !*part)
  return(text);
 had = text ? strlen(text) : 0;
 len = strlen(part);
 if (!(grown = REALLOC(text, had + len + 2)))
  return(text);
 if (had)
  grown[had++] = ' ';
 memcpy(grown + had, part, len + 1);
 return(grown);
}

/**
 * e_prog_command_text - A language's compile and link line, as one text.
 * @p: the language's entry.
 *
 * The program, its options, the link's libraries and the program the link
 * writes, in the order the build hands them over; the source file is left
 * out.  The options are part of it because they can load code into the
 * compiler (-fplugin, -B) as surely as the program name can name one.
 * Return: the malloc'd text, or NULL when the entry names nothing.
 */
char *e_prog_command_text(const struct e_s_prog *p)
{
 char *text = NULL;

 if (!p)
  return(NULL);
 text = e_prog_text_add(text, p->compiler);
 text = e_prog_text_add(text, p->comp_str);
 text = e_prog_text_add(text, p->libraries);
 if (p->exe_name && p->exe_name[0])
 {
  text = e_prog_text_add(text, E_PROG_OUTPUT_OPTION);
  text = e_prog_text_add(text, p->exe_name);
 }
 if (!text)
  text = WpeStrdup("");
 return(text);
}

/**
 * e_prog_take_own - Put the user's own compile line in force for a language.
 * @own: his entry for the open file (e_opt_own_language_for): his own
 * values with the file's toolchain.
 *
 * After "Use mine" (or a remembered one) his line replaces the folder's in
 * the language's entry, so every later compile, link and run of this
 * session uses it, whichever path copies the entry.  The open file keeps
 * its toolchain (a ga68 file is still built by ga68), and the language's
 * global entry is given back the pick it carries, so the Compiler dialog
 * shows a compiler that goes with its style.
 */
static void e_prog_take_own(const struct e_s_prog *own)
{
 int i;

 for (i = 0; i < e_prog.num; i++)
 {
  struct e_s_prog *p = e_prog.comp[i];
  if (p == own || WpeStrccmp(p->language, own->language) != 0)
   continue;
  if (p->compiler) FREE(p->compiler);
  if (p->comp_str) FREE(p->comp_str);
  if (p->libraries) FREE(p->libraries);
  if (p->exe_name) FREE(p->exe_name);
  p->compiler = WpeStrdup(own->compiler);
  p->comp_str = WpeStrdup(own->comp_str);
  p->libraries = WpeStrdup(own->libraries);
  p->exe_name = WpeStrdup(own->exe_name);
  e_prog_switch_apply(p, p->file_switch);
 }
 if (e_s_prog.compiler) FREE(e_s_prog.compiler);
 if (e_s_prog.comp_str) FREE(e_s_prog.comp_str);
 if (e_s_prog.libraries) FREE(e_s_prog.libraries);
 if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
 e_s_prog.compiler = WpeStrdup(own->compiler);
 e_s_prog.comp_str = WpeStrdup(own->comp_str);
 e_s_prog.libraries = WpeStrdup(own->libraries);
 e_s_prog.exe_name = WpeStrdup(own->exe_name);
}

/* How the box and the plan name a start-folder xwperc's values. */
#define E_BUILD_SRC_FMT "./xwperc: %s"
#define E_BUILD_SRC_MAX 128
/* The literal options a build adds. */
#define E_BUILD_OPT_COMPILE "-c"

/* The values one single-file build takes, and whose they are. */
typedef struct {
 const char *language;
 const char *compiler, *comp_str, *libraries, *exe_name;
 const char *exedir;
 const struct e_s_prog *base; /* the user's own entry for this file, which a
                        folder's value is compared with; NULL if none   */
 int own;            /* 1: the user's own plan, every value his          */
} e_build_values;

/**
 * e_build_values_of - The values of a language's entry, for a plan.
 * @v: filled in; @p: the entry; @base: the user's own entry for this file,
 * or NULL; @exedir: the output folder; @own: 1 when they are the user's own.
 */
static void e_build_values_of(e_build_values *v, const struct e_s_prog *p,
                              const struct e_s_prog *base, const char *exedir, int own)
{
 v->base = base;
 v->language = e_s_prog.language;
 v->compiler = p->compiler;
 v->comp_str = p->comp_str;
 v->libraries = p->libraries;
 v->exe_name = p->exe_name;
 v->exedir = exedir;
 v->own = own;
}

/**
 * e_build_lang_from - Whose a value of a build, from the language's entry, is.
 * @v: the values; @key: the xwperc key (Compiler, CompilerOptions, Libraries,
 * Executable); @value: the value.
 * Return: WPE_FROM_USER for every value of his own plan; else as
 * e_opt_lang_value_from, against his own entry for this file.
 */
static int e_build_lang_from(const e_build_values *v, const char *key, const char *value)
{
 if (v->own)
  return(WPE_FROM_USER);
 return(e_opt_lang_value_from(v->base, v->language, key, value));
}

/**
 * e_build_prog_from - Whose a [Programming] value of a build is.
 * @v: the values; @key: the [Programming] key; @value: the value.
 * Return: WPE_FROM_USER for every value of his own plan; else as
 * e_opt_value_from.
 */
static int e_build_prog_from(const e_build_values *v, const char *key, const char *value)
{
 if (v->own)
  return(WPE_FROM_USER);
 return(e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, key, value));
}

/**
 * e_build_plan_value - A folder's value of a build, said in the box.
 * @plan: the plan; @key: the key; @value: the value; @from: whose it is.
 */
static void e_build_plan_value(WpeStartPlan *plan, const char *key, const char *value,
                               int from)
{
 if (from == WPE_FROM_FOLDER)
  wpe_startplan_value(plan, E_STARTCMD_XWPERC, key, value, NULL);
}

/**
 * e_build_plan_options - Add an option string of a build, word by word.
 * @plan: the plan; @v: the values; @key: "CompilerOptions" or "Libraries";
 * @value: the string.
 *
 * The user's own options are options; a folder's are text the compiler
 * reads as it likes, which is what the box asks about.
 */
static void e_build_plan_options(WpeStartPlan *plan, const e_build_values *v,
                                 const char *key, const char *value)
{
 char source[E_BUILD_SRC_MAX];
 int from = e_build_lang_from(v, key, value);

 snprintf(source, sizeof source, E_BUILD_SRC_FMT, key);
 if (from == WPE_FROM_FOLDER)
  wpe_startplan_words(plan, value, WPE_WORD_TEXT, from, source);
 else
  wpe_startplan_words(plan, value, WPE_WORD_OPTION, from, source);
 e_build_plan_value(plan, key, value, from);
}

/**
 * e_build_plan_compiler - The compiler and its options, as the first words of
 * a plan, each with the origin that chose it.
 * @plan: the plan; @v: the values; @default_cc, @default_options: what the
 * editor puts there when the entry names none, or NULL for no default.
 *
 * F9's link and the compile for a debug session take their compiler words
 * from here, so the two judge a folder's compiler line the same way.  A
 * default is the editor's own word, never a folder's.
 */
static void e_build_plan_compiler(WpeStartPlan *plan, const e_build_values *v,
                                  const char *default_cc, const char *default_options)
{
 char source[E_BUILD_SRC_MAX];
 int from = e_build_lang_from(v, "Compiler", v->compiler);
 const char *compiler = v->compiler;

 if ((!compiler || !compiler[0]) && default_cc)
 {
  wpe_startplan_word(plan, default_cc, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL);
 }
 else
 {
  if (!compiler)
   compiler = "";
  snprintf(source, sizeof source, E_BUILD_SRC_FMT, "Compiler");
  wpe_startplan_word(plan, compiler, WPE_WORD_PROGRAM, from, source);
  e_build_plan_value(plan, "Compiler", v->compiler, from);
 }
 if ((!v->comp_str || !v->comp_str[0]) && default_options)
  wpe_startplan_words(plan, default_options, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 else
  e_build_plan_options(plan, v, "CompilerOptions", v->comp_str);
}

/**
 * e_build_compiler_words - The compiler words of a compile for a debug
 * session.
 * @plan: the plan; @entry: the language's entry in force, or the user's own
 * for his own plan; @base: the user's own entry for this file, or NULL;
 * @own: 1 for the user's own plan; @default_cc, @default_options: the
 * editor's words when the entry names none.
 *
 * What the user gets: a compiler line a start-folder xwperc set is asked
 * about before the debug compile runs it, exactly as F9 asks.
 */
void e_build_compiler_words(WpeStartPlan *plan, const struct e_s_prog *entry,
                            const struct e_s_prog *base, int own,
                            const char *default_cc, const char *default_options)
{
 e_build_values v;

 e_build_values_of(&v, entry, base, NULL, own);
 e_build_plan_compiler(plan, &v, default_cc, default_options);
}

/**
 * e_build_plan_words - The words of a file's compile and link.
 * @plan: the plan; @v: the values.
 */
static void e_build_plan_words(WpeStartPlan *plan, const e_build_values *v)
{
 e_build_plan_compiler(plan, v, NULL, NULL);
 e_build_plan_options(plan, v, "Libraries", v->libraries);
 wpe_startplan_word(plan, E_BUILD_OPT_COMPILE, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_BUILD_OPT_OUTPUT, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
}

/**
 * e_comp_operands - The source and the object of a file's compile.
 * @f: the file's window; @exedir: the output folder; @fstr/@ostr: receive
 * them; @sz: the room of each.
 *
 * The compile and the build's plan both take their paths from here, so
 * the compile names exactly the paths the plan judged.  The object is the
 * owner's: the file's name without its extension, under Exedir, so an
 * Exedir with a dot in it never changes the object's name.
 * Return: 0, -1 when the source does not fit, -2 when the object does not.
 */
static int e_comp_operands(FENSTER *f, const char *exedir, char *fstr, char *ostr, size_t sz)
{
 WpeProgramSource s;

 if (wpe_startplan_operand(fstr, sz, f->dirct, f->datnam))
  return(-1);
 e_prog_source_of(&s, e_window_title_text(f), &e_s_prog, NULL, exedir);
 if (wpe_progname_object(ostr, sz, &s))
  return(-2);
 return(0);
}

/**
 * e_comp_own_program - The program the compile of the open file writes
 * itself, for a compiler that does (javac, fpc, rustc).
 * @f: the file's window; @estr/@sz: receive it.
 * Return: 1 when there is one, else 0.
 */
static int e_comp_own_program(FENSTER *f, char *estr, size_t sz)
{
 WpeProgramSource s;
 char ostr[WPE_PATH_SIZE];

 e_prog_source_of(&s, e_window_title_text(f), &e_s_prog, e_s_prog.exe_name, e_prog.exedir);
 return(s.self_linked &&
        !e_p_link_operands_of(f, e_s_prog.exe_name, e_prog.exedir, estr, ostr, sz));
}

/**
 * e_comp_step_begin - Remember what the compile of the open file is about to
 * write.
 * @f: the file's window; @ostr: its object.
 *
 * The object; and, for a compiler that writes its own program (javac, fpc,
 * rustc), the program too, since that compile is the whole build.  @mark is
 * what the compile makes them from.
 */
static void e_comp_step_begin(FENSTER *f, const char *ostr, const char *mark)
{
 char estr[WPE_PATH_SIZE];

 if (e_comp_own_program(f, estr, sizeof estr))
  e_built_step_begin(ostr, estr);
 else
  e_built_step_begin(ostr, NULL);
 e_built_step_from(mark);
}

/**
 * e_comp_current - Is what the compile of the open file writes up to date?
 * @f: the file's window; @ostr: its object; @arg/@argc: the compile's command
 * line; @mark: receives the compile's mark; @st: receives the output's stat.
 *
 * rustc and fpc write their program and no class file, so the program is
 * asked where the object is not there: F9 then says "nothing to build".
 * Return: the current output, or NULL.
 */
static const char *e_comp_current(FENSTER *f, const char *ostr, char **arg,
                                  int argc, unsigned long long headers,
                                  char mark[E_MARK_ROOM], struct stat *st)
{
 static char estr[WPE_PATH_SIZE];

 e_build_source_mark(f->datnam, arg, argc, headers, mark);
 if (e_build_object_current(ostr, mark, st))
  return(ostr);
 if (e_comp_own_program(f, estr, sizeof estr) &&
     e_build_object_current(estr, mark, st))
  return(estr);
 return(NULL);
}

/**
 * e_build_plan_paths - The paths a file's compile and link touch.
 * @plan: the plan; @f: the file's window; @v: the values.
 *
 * The source (the user's own file), the object the compile writes and
 * removes when it is stale, and the program the link writes: a folder's
 * Exedir or Executable that puts them outside the folder is what the box
 * shows under "Writes outside this folder".
 * Return: 0, or -1 when a path does not fit.
 */
static int e_build_plan_paths(WpeStartPlan *plan, FENSTER *f, const e_build_values *v)
{
 char fstr[WPE_PATH_SIZE], ostr[WPE_PATH_SIZE];
 char estr[WPE_PATH_SIZE], lostr[WPE_PATH_SIZE];
 int from_dir = e_build_prog_from(v, "Exedir", v->exedir);
 int from_exe = e_build_lang_from(v, "Executable", v->exe_name);
 int from_prog = WPE_FROM_USER;

 if (from_dir == WPE_FROM_FOLDER || from_exe == WPE_FROM_FOLDER)
  from_prog = WPE_FROM_FOLDER;
 if (e_comp_operands(f, v->exedir, fstr, ostr, sizeof fstr))
  return(-1);
 wpe_startplan_path(plan, fstr, WPE_PATH_INPUT, WPE_FROM_USER, E_BUILD_SRC_WINDOW, NULL);
 wpe_startplan_path(plan, ostr, WPE_PATH_WRITE, from_dir, "./xwperc: Exedir", NULL);
 wpe_startplan_mark_output(plan, WPE_OUTPUT_OBJECT);
 wpe_startplan_path(plan, ostr, WPE_PATH_REMOVE, from_dir, "./xwperc: Exedir", NULL);
 wpe_startplan_mark_output(plan, WPE_OUTPUT_OBJECT);
 if (e_p_link_operands_of(f, v->exe_name, v->exedir, estr, lostr, sizeof estr))
  return(-1);
 wpe_startplan_path(plan, estr, WPE_PATH_WRITE, from_prog, "./xwperc: Exedir, Executable", NULL);
 wpe_startplan_mark_output(plan, WPE_OUTPUT_PRODUCT);
 if (strcmp(lostr, ostr) != 0)
 {
  wpe_startplan_path(plan, lostr, WPE_PATH_WRITE, from_dir, "./xwperc: Exedir", NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_OBJECT);
 }
 e_build_plan_value(plan, "Exedir", v->exedir, from_dir);
 e_build_plan_value(plan, "Executable", v->exe_name, from_exe);
 return(0);
}

/**
 * e_build_plan_java - The words a Java file in a package adds to its compile.
 * @plan: the plan; @f: the file's window; @v: the values.
 */
static void e_build_plan_java(WpeStartPlan *plan, FENSTER *f, const e_build_values *v)
{
 char source[WPE_PATH_SIZE];

 if (wpe_path_join(source, sizeof source, f->dirct, f->datnam) == 0)
  e_java_plan_words(plan, source, v->comp_str);
}

/**
 * e_build_plan_make - The plan of a file's compile and link (F9, Alt-C).
 * @f: the file's window; @v: the values, the folder's or the user's own.
 *
 * The children run in the file's own folder; the values a start-folder
 * xwperc set are judged against that xwperc's folder.
 * Return: the plan, or NULL when a path does not fit or out of memory.
 */
static WpeStartPlan *e_build_plan_make(FENSTER *f, const e_build_values *v)
{
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_BUILD, v->language);
 char *dir;

 if (!plan)
  return(NULL);
 if (e_opt_start_folder())
  wpe_startplan_set_file(plan, E_STARTCMD_XWPERC, e_opt_start_folder());
 if ((dir = e_build_dir(f)) != NULL)
 {
  wpe_startplan_set_cwd(plan, dir);
  FREE(dir);
 }
 e_build_plan_words(plan, v);
 e_build_plan_java(plan, f, v);
 if (e_build_plan_paths(plan, f, v))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 return(plan);
}

/**
 * e_build_take_own_exedir - Put the user's own output folder in force.
 *
 * After "Use mine" his Exedir replaces the folder's for this session, so the
 * build writes where his own plan, the one he chose, says.
 */
static void e_build_take_own_exedir(void)
{
 const char *own = e_opt_own_value("Exedir");

 if (e_prog.exedir && strcmp(e_prog.exedir, own) == 0)
  return;
 if (e_prog.exedir) FREE(e_prog.exedir);
 e_prog.exedir = WpeStrdup(own);
}

/**
 * e_prog_use_own - "Use mine" for a compile: the user's own line and his own
 * output folder come into force.
 * @own: his entry for the open file (e_opt_own_language_for).
 *
 * F9 and the compile for a debug session both end their question with it, so
 * what he chose in either box is what every later build, run and debug of
 * this session uses.
 */
void e_prog_use_own(const struct e_s_prog *own)
{
 e_prog_take_own(own);
 e_build_take_own_exedir();
}

/**
 * e_build_plan_approve - Judge the plan of a file's build, and ask when a
 * start-folder xwperc decided something the user has not seen.
 * @f: the file's window; e_s_prog holds its language's entry.
 *
 * One plan for the compile and the link: the compiler, its options, and
 * where the object and the program go.  The user's own values run as they
 * are; a folder's compiler or options, or an output folder outside the
 * folder, is shown first.  "Use mine" puts his own line and his own output
 * folder in force.
 * Return: 0 to go on with e_s_prog, -1 when the user cancelled or nothing
 * may run.
 */
static int e_build_plan_approve(FENSTER *f)
{
 struct e_s_prog base;
 char what[E_PROG_WHAT_MAX];
 char *shown, *own_text = NULL;
 E_STARTPLAN_SHOW show;
 e_build_values v;
 int verdict, has_base = 0;

 memset(&base, 0, sizeof base);
 if (e_s_prog.language)
  has_base = e_opt_own_language_for(e_s_prog.language, &e_s_prog, &base) == 0;
 e_build_plan_drop();
 e_build_values_of(&v, &e_s_prog, has_base ? &base : NULL, e_prog.exedir, 0);
 if (!(e_build_plan = e_build_plan_make(f, &v)))
 {
  e_prog_entry_free(&base);
  return(-1);
 }
 if (has_base)
 {
  e_build_values_of(&v, &base, &base, e_opt_own_value("Exedir"), 1);
  wpe_startplan_set_own(e_build_plan, e_build_plan_make(f, &v));
  own_text = e_prog_command_text(&base);
 }
 shown = e_prog_command_text(&e_s_prog);
 what[0] = '\0';
 if (e_s_prog.language)
  snprintf(what, sizeof what, E_PROG_WHAT_FMT, e_s_prog.language);
 show.who = E_STARTCMD_XWPERC_WHO;
 show.what = what;
 show.shown = "";
 if (shown)
  show.shown = shown;
 show.own = own_text;
 verdict = e_startplan_approve(f, e_build_plan, &show);
 if (verdict == WPE_STARTCMD_USE_OWN && has_base)
  e_prog_use_own(&base);
 if (shown) FREE(shown);
 if (own_text) FREE(own_text);
 e_prog_entry_free(&base);
 if (verdict == WPE_STARTCMD_CANCEL)
  return(-1);
 if (verdict == WPE_STARTCMD_USE_OWN && !has_base)
  return(-1);
 return(0);
}

/**
 * e_comp_headers - The open file's headers, saved and as they now are.
 * @source: the file; @words/@n: the compile's command line; @cn: the desktop;
 * @headers: receives their hash.
 *
 * Looked at with or without an object, as that saves them, and before the
 * compile's mark is made of what they then are.
 * Return: 1 when one cannot be read, -1 when nothing is to be built (the
 * user's No to a save: the text on disk is older than the window's), else 0.
 */
static int e_comp_headers(const char *source, char *const *words, int n, ECNT *cn,
                          unsigned long long *headers)
{
 int unread = 0;

 *headers = WPE_HASH_START;
#ifdef CHECKHEADER
 unread = e_check_header(source, words, n, cn, headers) != 0;
 if (e_check_header_refused())
  return(-1);
#endif
 return(unread);
}

/**
 * e_comp_start - Start the compile of the current file (or the project).
 * @f: the window the key was pressed in; @done, @data: what runs when the
 * compile has ended.
 * @handed: set to 1 when @done now belongs to a running step.
 *
 * An object that is already current is noted, and the end of the build
 * says "nothing to build" when no step ran.
 * Return: the result, when @done was not handed on.
 */
static int e_comp_start(FENSTER *f, e_build_cont done, void *data,
                        int *handed)
{
 ECNT *cn = f->ed;
 PIC *pic = NULL;
 char **arg = NULL, fstr[WPE_PATH_SIZE], ostr[WPE_PATH_SIZE], mark[E_MARK_ROOM];
 char cwd_saved[WPE_PATH_SIZE];
 int i, file = -1, len, argc, cwd_chg = 0; const char *current;
 struct stat obuf[1];
 unsigned long long headers;
 int unread;

 wpe_ui_trace("e_comp ENTER datnam=%s", f && f->datnam ? f->datnam : "?");
 e__project = e_project_is_open();
 if (e__project)
 {
  *handed = 1;
  return(e_c_project(f, done, data));
 }
 i = e_build_source_place(cn);
 if (i == 0)
 {
  WPE_FMT_SHOWN(ostr, E_P_NO_CFILE_FMT, e_p_file_type(f->datnam));
  e_error(ostr, 0, f->fb);
  return(WPE_ESC);
 }
 else if (cn->f[i]->save && !e_build_saved(cn->f[i]))
  return(WPE_ESC);
 f = cn->f[i];
 e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 /* A path that does not fit is said before anything is asked or run. */
 len = e_comp_operands(f, e_prog.exedir, fstr, ostr, sizeof fstr);
 if (len == -1)
 {
  e_build_path_too_long(f, "source");
  return (-1);
 }
 if (len == -2)
 {
  e_build_path_too_long(f, "object");
  return (-1);
 }
 if (wpe_path_join(g_build_src, sizeof g_build_src, f->dirct, f->datnam) != 0)
 {
  e_build_path_too_long(f, "source");
  return(-1);
 }
 if (e_build_plan_approve(f) || e_build_ask_first(f))
  return(WPE_ESC);
 /* "Use mine" may have put the user's own output folder in force. */
 if (e_comp_operands(f, e_prog.exedir, fstr, ostr, sizeof fstr))
 {
  e_build_path_too_long(f, "object");
  return (-1);
 }
 e_build_record_begin(f);
 argc = e_make_arg(&arg, e_s_prog.comp_str);
 if (!(e_s_prog.comp_sw & 1))
 {
  /* GNU compilers (gcc, g++, gfortran): add -c flag */
  arg[1] = MALLOC(3);
  strcpy(arg[1], E_BUILD_OPT_COMPILE);
 }
 else
 {
  /* Non-GNU compilers (fpc, javac): no -c, shift args down */
  int k;
  for (k = 1; k < argc; k++)
   arg[k] = arg[k + 1];
  argc--;
 }
 argc = e_comp_source_words(&arg, argc, fstr);
 e_p_set_compiled_source(fstr);
#ifndef NO_MINUS_C_MINUS_O
 if (!(e_s_prog.comp_sw & 1))
 {
  /* GNU compilers: add -o output.o */
  argc = e_add_arg(&arg, E_BUILD_OPT_OUTPUT, argc, argc);
  argc = e_add_arg(&arg, ostr, argc, argc);
 }
#endif
 e_sys_ini();
 /* Compile in the file's directory: the source is passed absolute, but the
    object path (exedir=".") and the stat() up-to-date checks below are
    relative, so without this they would land in / be looked for in wpe's
    launch directory when it differs from the file's. */
 cwd_chg = e_build_pushd(f, cwd_saved, sizeof(cwd_saved));
 unread = e_comp_headers(fstr, arg, argc, cn, &headers);
 if (unread < 0)
 {
  e_sys_end();
  e_free_arg(arg, argc);
  if (cwd_chg)
   e_build_popd(cwd_saved);
  return(WPE_ESC);
 }
 current = e_comp_current(f, ostr, arg, argc, headers, mark, obuf);
 if (unread || !current)
 {
  if (e_new_message(f))
  {
   e_sys_end();
   e_free_arg(arg, argc);
   if (cwd_chg)
    e_build_popd(cwd_saved);
   return(WPE_ESC);
  }
  e_build_remove_stale(f, ostr);
  e_comp_step_begin(f, ostr, mark);
  if ((file = e_exec_planned(f, arg)) == 0)
  {
   e_sys_end();
   e_free_arg(arg, argc);
   if (cwd_chg)
    e_build_popd(cwd_saved);
   return(WPE_ESC);
  }
  e_sys_end();
  e_free_arg(arg, argc);
  *handed = 1;
  e_p_exec(f, pic, done, data);
  if (cwd_chg)
   e_build_popd(cwd_saved);
  return(0);
 }
 /* Object file is up to date -- no recompilation needed */
 e_sys_end();
 e_free_arg(arg, argc);
 if (cwd_chg)
  e_build_popd(cwd_saved);
 e_build_note_up_to_date(current);
 return(0);
}

static void e_build_continue(e_build_cont cont, FENSTER *f, int result, void *data);

/**
 * e_comp - Compile the current file, or build the open project, as a step
 * of a build.
 * @f: the window the key was pressed in; @done: what runs when the compile
 * has ended, exactly once, also when nothing needed compiling or the
 * compile could not start; @data: handed to @done.
 * Return: 0.
 */
int e_comp(FENSTER *f, e_build_cont done, void *data)
{
 int handed = 0;
 int ret = e_comp_start(f, done, data, &handed);

 if (!handed)
  e_build_continue(done, f, ret, data);
 return(0);
}

/* How the build's child ended, as its watch reported it.  Kept apart from
   the step's state, which is reset when the step begins: the end may be
   reported between the fork and that point. */
typedef struct {
 int pid;        /* the child whose end this is, or 0 */
 int ended;      /* its end was reported */
 int status;     /* its wait status, once ended */
} e_build_child_end_t;

static e_build_child_end_t e_build_child_end;
static WpeChild e_build_child;     /* the step's process, while it runs */

#define E_BUILD_WHAT "the build"

static void e_build_child_ended(WpeChild *c, int status, int how, void *data);

/**
 * e_build_forget_previous - A step's process whose end was never reported
 * (a step given up on) is let go before the next one starts, so the new
 * step's end is never taken for the old one's.
 */
static void e_build_forget_previous(void)
{
 if (e_build_child.pid > 0)
  wpe_child_release(&e_build_child);
}

/**
 * e_build_step_prepare - Make ready for one step of a build to start.
 * @f: the window.
 *
 * A debug session ends first (the step may rebuild its program), and a
 * step given up on earlier is let go, so its end is never taken for this
 * one's.
 */
static void e_build_step_prepare(FENSTER *f)
{
#ifdef DEBUGGER
 if (e_d_swtch > 0)
  e_d_quit(f);
#else
 (void)f;
#endif
 fflush(stdout);
 /* efildes carries the one output pipe; wfildes stays unused, as the
    callers expect. */
 efildes[0] = efildes[1] = wfildes[0] = wfildes[1] = -1;
 e_build_forget_previous();
}

/**
 * e_build_step_started - Note a step that started, or say that it did not.
 * @f: the window; @rc: what the start returned.
 * Return: 1 when it runs, 0 when it did not start.
 */
static int e_build_step_started(FENSTER *f, int rc)
{
 if (rc < 0)
 {
  e_save_pid = 0;
  e_error(e_p_msg[ERR_PROCESS], 0, f->fb);
  return(0);
 }
 e_save_pid = e_build_child.pid;
 e_build_child_end.pid = e_build_child.pid;
 e_build_child_end.ended = 0;
 e_build_child_end.status = 0;
 efildes[0] = e_build_child.out_fd;
 return(1);
}

/**
 * e_build_io - How the children's owner runs one step of a planned build
 * (a compile, the link, ar, ranlib, make).
 * @io: filled in.
 *
 * Its own process group, so Esc ends make together with the compiler it
 * started; stdin from /dev/null, so the command can never take the terminal
 * from the editor; stdout and stderr in one pipe, so the lines reach
 * Messages in the order the build wrote them (a make's echoed command before
 * the compiler's errors), the command line first.
 */
static void e_build_io(WpeStartIo *io)
{
 memset(io, 0, sizeof *io);
 io->io = WPE_CHILD_IO_PIPES;
 io->group = WPE_CHILD_OWN_GROUP;
 io->stdin_null = 1;
 io->stderr_to_stdout = 1;
 io->echo_argv = 1;
 io->exec_failed = e_p_msg[ERR_IN_COMMAND];
 io->what = E_BUILD_WHAT;
}

/**
 * e_exec_planned - Start one step of a planned build (a compile, the link,
 * ar, ranlib) in the background.
 * @f: the window; @argv: the step's command line, NULL-ended.
 *
 * The step starts through the build's plan, in its working folder, and
 * only when every word of its command line is one the plan the user saw
 * holds.
 * Return: 1 when it runs, 0 when it did not start (said in a box).
 */
static int e_exec_planned(FENSTER *f, char **argv)
{
 WpeStartIo io;

 if (argv && e_no_default_compiler(f, argv[0]))
  return(0);
 e_build_step_prepare(f);
 e_build_io(&io);
 return(e_build_step_started(f, wpe_startplan_start(e_build_plan, argv, &io, &e_build_child,
                                                    e_build_child_ended, NULL)));
}

int e_print_arg(FILE *fp, char *s, char **argv, int n)
{
 int i;

 if ((s) && (s[0]))
  fprintf(fp,"%s ", s);
 for (i = 0; i < n && argv[i] != NULL; i++)
  fprintf(fp,"%s ", argv[i]);
 fprintf(fp,"\n");
 return(n);
}

static FENSTER *e_find_or_create_messages(ECNT *cn)
{
 FENSTER *messages = e_window_pane_open(cn, WPE_PANE_MESSAGES);

 if (messages)
  return messages;
 return cn->f[cn->mxedt];     /* no Messages could be opened: the window on top */
}

/* e_make_multifile_hint - turn a confusing single-file link failure into
   guidance.  When F9 (Make) or Ctrl-F9 (Run) links the active file ALONE and it
   fails (typically "undefined symbols" because the program spans several .c/.cpp
   files), and the file's directory has a Makefile but no project is open, tell
   the user the two ways to build it for real: open a Project (.prj) listing all
   sources, or use Run -> Execute Make (Alt-K) to run the Makefile. */
static void e_make_multifile_hint(FENSTER *f)
{
 char path[WPE_PATH_SIZE];
 struct stat sb;

 if (e__project || !f || !f->dirct || !f->dirct[0])
  return;
 /* A hint only: a name that does not fit names no Makefile to suggest. */
 if (wpe_path_join(path, sizeof(path), f->dirct, "Makefile") != 0)
  return;
 if (stat(path, &sb) != 0)
 {
  if (wpe_path_join(path, sizeof(path), f->dirct, "makefile") != 0)
   return;
  if (stat(path, &sb) != 0)
   return;                       /* no Makefile -> nothing useful to suggest */
 }
 /* A modal info box (like the "Already compiled" hint) so it is seen even after
    e_show_error has jumped the view to the linker-error line. */
 e_message(0,
   "Linking this file alone failed -- it looks like a multi-file program.\n\n"
   "Open a Project (.prj) that lists every source, or use\n"
   "Run -> Execute Make (Alt-K) to build with the Makefile.", f);
}

/**
 * e_p_pump_complete_lines - Hand the complete lines of an accumulator to
 * Messages and keep the partial line that follows them intact.
 * @acc: the accumulator, NUL-terminated at *@acclen.
 * @acclen: its length; on return, the length of the partial line kept.
 * @last: the index of the last '\n' in @acc.
 * @b: the Messages buffer.
 *
 * A build writes in pieces of any size, so a read usually ends inside a
 * line.  The first byte of that partial line is saved before the complete
 * lines are cut off with a NUL and restored after, so the next read appends
 * to the whole line: every line the build prints reaches Messages, in order,
 * however the compiler chops its output.
 */
static void e_p_pump_complete_lines(char *acc, int *acclen, int last, BUFFER *b)
{
 int keep = *acclen - (last + 1);
 char first_kept = acc[last + 1];

 acc[last + 1] = '\0';
 e_view_append(b, acc);
 acc[last + 1] = first_kept;
 memmove(acc, acc + last + 1, keep + 1);
 *acclen = keep;
}

/* e_p_pump_fd - read whatever is available on fd into the per-fd line
   accumulator (*acc / *acclen), append every COMPLETE line (through its '\n')
   to the Messages buffer b, and keep the trailing partial for next time.
   Returns the number of bytes read (>0) while the fd is open, 0 on EOF/error
   (the caller then closes it).  The byte count feeds the runaway cap in
   e_p_exec so a flooding child cannot pin xwpe at 100% CPU forever.
   Replaces the byte-at-a-time e_line_read, which also dropped the final
   fragment that had no trailing '\n'. */
/* e_p_pump_fd's answer when the pipe has nothing to read right now. */
#define E_PUMP_AGAIN (-1)

static int e_p_pump_fd(int fd, char **acc, int *acclen, BUFFER *b)
{
 char rbuf[4096];
 int r, last;

 r = read(fd, rbuf, sizeof(rbuf));
 if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
  return(E_PUMP_AGAIN);                 /* nothing yet: the loop wakes us again */
 if (r <= 0)
  return(0);                            /* 0 = EOF, <0 = error */
 *acc = REALLOC(*acc, *acclen + r + 1);
 memcpy(*acc + *acclen, rbuf, r);
 *acclen += r;
 (*acc)[*acclen] = '\0';
 if (!b)                                /* Messages is closed: keep it all */
  return(r);
 for (last = *acclen - 1; last >= 0 && (*acc)[last] != '\n'; last--)
  ;
 if (last >= 0)                         /* at least one complete line */
  e_p_pump_complete_lines(*acc, acclen, last, b);
 return(r);
}

/* ======================= the build on the editor's fd loop ===================
 * The compiler, the linker and make run as a background task, the way the
 * assistant's requests do: the child's stdout and stderr are registered with
 * the fd loop the editor already waits on for keys, each line lands in
 * Messages from that loop's callback, a heartbeat timer turns the waiting line
 * at the foot of Messages, and Esc ends the child.  The editor keeps taking
 * keys the whole time.  When the child is gone, what the old blocking reader
 * ran after its loop runs here, and then the step's continuation: the next
 * step of the build (the link after the compile, the next file of a project),
 * the program after a build (Ctrl-F9), the debugger after a build, or the end
 * of the build (the count row and the jump to the first error).
 */

/* The waiting line turns this often: the assistant's heartbeat cadence. */
#define E_BUILD_TICK_NS 120000000L
/* A child that prints more than this in one step is malfunctioning (a68g's
   abend recursion pinned the editor at 100% CPU draining it); it is killed
   at the source. */
#define E_BUILD_RUNAWAY_MAX (16UL * 1024 * 1024)
#define E_BUILD_WAIT_FMT "building ... %lds  (Esc cancels)"
#define E_BUILD_CANCELLED_LINE "build cancelled"
#define E_BUILD_LEFT_LINE "The compiler did not end. It may wait for a folder that is not answering."
#define E_BUILD_RUNAWAY_LINE "xwpe: child output exceeded runaway cap, killed."
#define E_BUILD_SUCCESS_LINE "Success"
#define E_BUILD_BUSY_LINE " A build is running: Esc cancels it"
#define E_BUILD_NO_FD (-1)
#define E_BUILD_SIGNAL_BASE 128     /* a shell's status of a child a signal ended */
/* e_make_error_list's verdict for output that is not a compiler's (a linker
   or a command that could not start): no row to jump to. */
#define E_LIST_NO_JUMP (-2)
/* Its verdict for a failed build whose rows may still be walked. */
#define E_LIST_COMPILER_FAILED (-1)
/* What Execute Make starts. */
#define E_MAKE_PROGRAM "make"

/* The one build step that may run at a time. */
typedef struct {
 int active;            /* a step owns a child (or is finishing)           */
 int pid;               /* the child, leader of its own process group      */
 int efd, wfd;          /* read ends of its stderr and stdout              */
 char *eacc, *wacc;     /* the partial line kept from each stream          */
 int eacclen, wacclen;
 unsigned long drained; /* bytes read in this step (the runaway cap)       */
 int runaway;
 int cancelled;         /* Esc was pressed                                 */
 int reaped;            /* the child has been waited for                   */
 int status;            /* its wait status                                 */
 int held;              /* it ended while a box was up                     */
 int is;                /* last output row Messages had when the step began */
 time_t start;
 int hb_timer;          /* the heartbeat timer, or WPE_TIMER_NONE          */
 int let_go_timer;      /* ends a cancelled step whose output stays open   */
 int left_running;      /* it did, and a process of the step lives on      */
 ECNT *cn;
 PIC *pic;
 char dir[WPE_PATH_SIZE];   /* where the child runs; its paths resolve there */
 e_build_cont cont;
 void *data;
} e_build_step;

static e_build_step g_build;

/* The build's waiting line at the foot of Messages; the owner of those lines
   (we_waitline.c) keeps it, the build only says what it reads. */
static WpeWait g_build_wait = WPE_WAIT("the build");

/* The build as a whole: open from F9 (or Alt-C, Ctrl-F9, Execute Make, the
   debugger's build) until its last step has ended. */
static int g_build_chain_open;
static int g_build_chain_ran;          /* at least one step ran a child      */
static int g_build_chain_cancelled;    /* Esc, or its file was closed        */
static int g_build_chain_list;        /* the last step's list verdict       */
static int g_build_chain_exit;         /* the last step's exit status        */
static int g_build_chain_pattern_said; /* the pattern row was written already */
#define E_BUILD_NO_ROW (-1)
/* The first row of Messages this build wrote; what stands above it (a review
   of the assistant's changes, an older build) is not the build's to count. */
static int g_build_first_row = E_BUILD_NO_ROW;
static int e_make_error_list_from(FENSTER *f, int first);
static e_build_cont g_build_final;
static void *g_build_final_data;
/* What waits for the key loop's turn once a build that succeeded has ended: the
   program's start, the install lines, the debugger. */
static e_build_cont g_build_next;
static void *g_build_next_data;

static void e_build_step_end(void);
static void e_build_deliver_held(void);
static void e_build_deliver_held_replay(void *data);

/**
 * e_build_busy - Is a build running, or between two of its steps?
 *
 * F9, Alt-C, Ctrl-F9, Execute Make and the debugger's build ask this first,
 * so a second build never resets Messages under the first one; the user is
 * told on the status row that Esc cancels the running build instead.
 * Return: 1 while a build owns Messages.
 */
int e_build_busy(void)
{
 if (g_build.active)
  return(1);
 return(g_build_chain_open);
}

/**
 * e_build_ending - Is the build's end already on its way?
 *
 * Esc asked for the end and the child has not been waited for yet, which
 * takes up to the children's owner's grace.  The owner of the key keeps a
 * second Esc for this build instead of ending something else, so "Esc
 * cancels it" means one thing however often the user presses it.
 * Return: 1 while the cancel is still ending the build.
 */
int e_build_ending(void)
{
 return(g_build.cancelled && !g_build.reaped);
}

/**
 * e_build_result_held - Did the build's step end behind a box, so its result
 * waits for the key loop?
 *
 * The owner of the key asks before it cancels: such a build is delivered
 * instead of cancelled, and the trace says which of the two the user got.
 * Return: 1 while a result waits.
 */
int e_build_result_held(void)
{
 return(g_build.held);
}

/**
 * e_messages_window_on_top - Is the window on top the Messages pane?
 * @top: the window the key loop believes is on top.
 *
 * A build, a starting debugger, a scala-cli setup and the compile for a
 * debug session write their waiting line there, so it is the window the user
 * reads the promise in.
 * Return: 1 when Messages is on top.
 */
int e_messages_window_on_top(const FENSTER *top)
{
 return(top != NULL && e_window_pane(top) == WPE_PANE_MESSAGES);
}

/**
 * e_build_refuse - Say why a second build did not start.
 * @f: the window the key was pressed in.
 *
 * The bottom row names the running build and the key that ends it; the
 * next repaint of the hint row puts the key hints back.
 */
void e_build_refuse(FENSTER *f)
{
 e_status_say(f, E_BUILD_BUSY_LINE);
}

/**
 * e_status_say - Answer a key on the bottom row.
 * @f: the window the key was pressed in; @text: what to say.
 *
 * For a key that cannot do what it says right now (a second build, a walk
 * with no messages, a row naming a file that is not there): the user reads
 * why at once, where Borland's status line said it, instead of seeing
 * nothing happen.  The next repaint of the hint row puts the key hints
 * back.  A line kept until the next key gives way to this newer one.
 */
void e_status_say(FENSTER *f, const char *text)
{
 if (!f || !f->fb || e_status_keep_under(text))
  return;
 e_status_drop_held();
 e_status_paint(f->fb, text);
 e_refresh();
}

/**
 * e_build_saved - Save a window the build is about to read.
 * @w: the window with edits.
 * Return: 1 when its file holds the text, 0 when it does not (the file
 * changed since the window read it and the user said No, or it could not be
 * written): the build goes no further and the status row says so, so it never
 * runs on text older than the window's.  Once a step has run, Messages keeps
 * that the build stopped.
 */
int e_build_saved(FENSTER *w)
{
 char say[WPE_NAME_SIZE];
 FENSTER *mf;

 if (e_save(w) == WPE_WRITE_WRITTEN)
  return(1);
 if (!g_build_chain_ran)
  (void)WPE_FMT_SHOWN(say, "%s was not saved: nothing was built", w->datnam);
 else
 {
  (void)WPE_FMT_SHOWN(say, "%s was not saved: the build stopped", w->datnam);
  if ((mf = e_build_messages(w->ed)) != NULL)
  {
   e_view_append(e_window_text(mf), say);
   e_messages_scroll_to_bottom(mf);
  }
 }
 e_status_say(w, say);
 return(0);
}

/**
 * e_build_same_file - Is @named, on the disk now, the file @w holds?
 *
 * A window on a mount that does not answer holds none: a look there would
 * stop the editor.
 */
static int e_build_same_file(const FENSTER *w, const char *named)
{
 char *path = e_mkfilename(w->dirct, w->datnam);
 int same = !wpe_read_path_silent(path) && !wpe_read_path_silent(named) &&
            wpe_seen_names_same_now(named, path);

 FREE(path);
 return(same);
}

/**
 * e_build_window_holds - Does a window hold the file a build names?
 * @w: the window; @named: the file as the project lists it or a source
 * includes it: a name alone or with a folder, from the folder the build
 * works in.
 *
 * What the user gets: "sub/b.c", "./b.c" and "sub/../b.c" are all found in
 * their window, also when the file has left the disk, and a file of the same
 * name in another folder is never taken for it.  A link does not matter, to
 * the folder or to the file, whichever of the two names is the link.
 * Return: 1 when it does, else 0.
 */
static int e_build_window_holds(const FENSTER *w, const char *named)
{
 char folder[WPE_PATH_SIZE] = ".";
 const char *slash = strrchr(named, DIRC);

 /* Only a window of a file of the user's: Messages has a name too. */
 if (!w->dirct || !w->datnam || !e_window_title_is(w, w->datnam))
  return(0);
 if (e_build_same_file(w, named))
  return(1);
 /* A file that is not on the disk now is known by its name and folder. */
 if (!e_window_title_is(w, slash ? slash + 1 : named))
  return(0);
 if (slash)
 {
  size_t len = (size_t)(slash - named) + 1;   /* the slash stays: "/" is a folder */

  if (len >= sizeof folder)
   return(0);
  memcpy(folder, named, len);
  folder[len] = '\0';
 }
 return(!wpe_read_path_silent(folder) && !wpe_read_path_silent(w->dirct) &&
        wpe_seen_names_same_now(folder, w->dirct));
}

/**
 * e_status_say_until_key - Say a line on the bottom row and keep it there
 * until the user presses a key.
 * @f: the window on top; @text: what to say.
 *
 * For a line said while the editor goes on working by itself, such as the
 * debugger it picked for the file's language before that debugger starts:
 * the windows the start repaints would otherwise put the key hints back
 * before the user could read it.
 */
void e_status_say_until_key(FENSTER *f, const char *text)
{
 if (!f || !f->fb)
  return;
 wpe_test_status_said();
 wpe_paint_trace_say(text);
 e_status_hold(text);
 e_status_paint(f->fb, text);
 e_refresh();
}

/**
 * e_status_say_at_start - Say a line of the start without hiding one said before it.
 * @f: the window on top; @text: what to say.
 *
 * The bottom row holds one line. A second line of the start (a folder's xwperc that named keys it may
 * not set, then a TMPDIR that could not hold the run folder) used to take the row from the first, and
 * the user read only the last. The first line keeps the row; each later one is kept as a notice, which
 * the key loop shows as a box once the user pauses, so every line is read.
 */
void e_status_say_at_start(FENSTER *f, const char *text)
{
 if (e_status_holds())
 {
  (void)wpe_paint_notice_keep(text, E_NOTICE_OK_BOX);   /* a "Message" box with Ok, its words wrapped */
  return;
 }
 e_status_say_until_key(f, text);
}

/**
 * e_build_messages - The Messages window, if it is open.
 * @cn: the desktop.
 *
 * Looked up afresh on every use: the user may close Messages while the
 * build runs, and its output is then kept until the window is back.  Found
 * by the pane the editor opened and never by the title, so a file the user
 * named "Messages" is never taken for the build's own output.
 * Return: the window, or NULL.
 */
FENSTER *e_build_messages(ECNT *cn)
{
 return(e_window_pane_find(cn, WPE_PANE_MESSAGES));
}

/**
 * e_build_messages_cells - The cells of a row of the Messages window.
 * @cn: the desktop.
 *
 * What a sentence that is to be read in Messages is fitted to: the window's
 * text columns, as it is now.  Return: the cells, 0 when Messages is not open.
 */
int e_build_messages_cells(ECNT *cn)
{
 FENSTER *mf = e_build_messages(cn);

 if (!mf)
  return(0);
 return(mf->e.x - mf->a.x - 1);
}

/**
 * e_build_wait_line_say - Say "building ... Ns (Esc cancels)" at the foot of
 * Messages.
 *
 * What the user sees while a build runs: that it runs, for how long, and
 * that Esc ends it -- where the assistant shows its own waiting line.  The
 * line turns in place and never takes another activity's row.
 */
static void e_build_wait_line_say(void)
{
 wpe_wait_say(&g_build_wait, E_BUILD_WAIT_FMT, (long)(time(NULL) - g_build.start));
}

/* What the screen's owner calls the Messages rows kept behind a box in its
   trace. */
#define E_MESSAGES_TAIL_WHAT "the Messages rows"

static void e_messages_show_tail_replay(void *cn);

/**
 * e_messages_show_tail - Show the latest Messages rows, now or when nothing
 * is in the way.
 * @cn: the desktop.
 *
 * Messages follows a background task's output (a build, a starting
 * debugger) to its last row; the cursor goes back to the window the user
 * is typing in, so typing while the task runs is undisturbed.  Under a box,
 * a menu or a run the rows wait and are drawn when the editor is its own
 * again.
 */
void e_messages_show_tail(ECNT *cn)
{
 FENSTER *mf = e_build_messages(cn);

 if (!mf)
  return;
 if (!wpe_paint_idle())
 {
  wpe_paint_request(e_messages_show_tail_replay, cn, E_MESSAGES_TAIL_WHAT);
  return;
 }
 e_buffer_cursor_set(e_window_text(mf), e_window_text(mf)->mxlines - 1, 0);
 e_messages_scroll_to_bottom(mf);
 e_window_show_written(mf);
}

/**
 * e_messages_show_tail_replay - The screen's owner's turn for Messages rows
 * that waited behind a box.
 * @cn: the desktop.
 */
static void e_messages_show_tail_replay(void *cn)
{
 e_messages_show_tail((ECNT *)cn);
}

/* What the screen's owner calls the build's Messages rows in its trace. */
#define E_BUILD_PAINT_WHAT "the build's output"

/**
 * e_build_paint_rows - Draw the build's latest Messages rows.
 * @data: unused.
 */
static void e_build_paint_rows(void *data)
{
 (void)data;
 e_messages_show_tail(g_build.cn);
}

/**
 * e_build_paint - Show the build's latest Messages rows, or when the editor
 * is its own again.
 *
 * Under a dialog, a menu or a run the rows wait; the key loop draws them
 * once, with everything the build wrote meanwhile.
 */
static void e_build_paint(void)
{
 wpe_paint_request(e_build_paint_rows, NULL, E_BUILD_PAINT_WHAT);
}

/**
 * e_build_signal - Send @sig to the build and every process it started.
 * @sig: SIGKILL, on a runaway or when the editor ends.
 *
 * make runs the compiler as its own child; ending make alone would leave
 * the compiler writing into the pipe, so the whole process group is hit.
 * Nothing is sent once the build has ended.
 */
static void e_build_signal(int sig)
{
 wpe_child_signal(&e_build_child, sig);
}

/**
 * e_build_mark_reaped - The build's child has been waited for.
 *
 * Its slot in the owner of the editor's children is free from then on, so
 * a signal that ends the editor never reaches a later process that reused
 * the number.
 */
static void e_build_mark_reaped(void)
{
 g_build.reaped = 1;
}

/**
 * e_build_try_reap - Has the step's child ended?  Take its status if so.
 *
 * Read from what the child's watch reported; nothing here asks waitpid.
 * Return: 1 once the child is gone.
 */
static int e_build_try_reap(void)
{
 if (g_build.reaped)
  return(1);
 if (g_build.pid <= 0)
 {
  e_build_mark_reaped();
  return(1);
 }
 if (e_build_child_end.pid != g_build.pid || !e_build_child_end.ended)
  return(0);
 g_build.status = e_build_child_end.status;
 e_build_mark_reaped();
 return(1);
}

/**
 * e_build_streams_open - Is either output pipe of the child still open?
 */
static int e_build_streams_open(void)
{
 if (g_build.efd != E_BUILD_NO_FD)
  return(1);
 return(g_build.wfd != E_BUILD_NO_FD);
}

/**
 * e_build_close_stream - Stop watching one output pipe and close it.
 * @fd: the pipe's read end.
 */
static void e_build_close_stream(int fd)
{
 if (fd == E_BUILD_NO_FD)
  return;
 wpe_fd_del(fd);
 close(fd);
 if (fd == g_build.efd)
  g_build.efd = E_BUILD_NO_FD;
 if (fd == g_build.wfd)
  g_build.wfd = E_BUILD_NO_FD;
}

/**
 * e_build_finish_or_hold - The child is gone: end the step now, or as soon
 * as the dialog on screen closes.
 */
static void e_build_finish_or_hold(void)
{
 if (wpe_paint_idle())
 {
  e_build_step_end();
  return;
 }
 g_build.held = 1;
 wpe_paint_request(e_build_deliver_held_replay, NULL, "the build's end");
}

/**
 * e_build_after_streams_closed - Both pipes are at EOF: end the step once
 * the child has ended too.
 *
 * A child closes its pipes just before it exits; when its end was not
 * reported yet, e_build_child_ended ends the step the moment it is.
 */
static void e_build_after_streams_closed(void)
{
 if (e_build_try_reap())
  e_build_finish_or_hold();
}

/**
 * e_build_let_go - End a cancelled step whose output a process still holds.
 * @data: unused.
 *
 * What the user gets: Esc ends a build whose compiler sleeps in a folder that
 * stopped answering, where not even SIGKILL reaches it, and F9 builds again.
 */
static void e_build_let_go(void *data)
{
 (void)data;
 g_build.let_go_timer = WPE_TIMER_NONE;
 g_build.left_running = 1;
 e_build_close_stream(g_build.efd);
 e_build_close_stream(g_build.wfd);
 e_build_after_streams_closed();
}

/** e_build_let_go_later - e_build_let_go once the ladder that kills the build's group is over. */
static void e_build_let_go_later(void)
{
 g_build.let_go_timer = wpe_timer_add(WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS, 0,
                                      e_build_let_go, NULL);
 if (g_build.let_go_timer < 0)
  e_build_let_go(NULL);
}

/**
 * e_build_child_ended - The build's child ended (the children's owner, from
 * the loop).
 * @c: the child; @status: its wait status; @how: WPE_CHILD_ENDED, or
 * WPE_CHILD_ENDED_UNKNOWN for one that did not end even after SIGKILL;
 * @data: unused.
 *
 * The status is kept for the step's verdict, so the user reads the build's
 * own exit code even when many processes ended at the same moment.  When
 * the output already ended, the step ends now.  When it is still open after
 * Esc, a process that sleeps in the kernel may hold it for good: the step
 * waits for it no longer than the ladder that kills it.
 */
static void e_build_child_ended(WpeChild *c, int status, int how, void *data)
{
 int pid = e_build_child_end.pid;

 (void)c;
 (void)data;
 e_build_child_end.ended = 1;
 e_build_child_end.status = status;
 if (!g_build.active || g_build.held || g_build.pid != pid)
  return;
 if (!e_build_streams_open())
  e_build_after_streams_closed();
 else if (how == WPE_CHILD_ENDED_UNKNOWN)
  e_build_let_go(NULL);
 else if (g_build.cancelled && g_build.let_go_timer == WPE_TIMER_NONE)
  e_build_let_go_later();
}

/**
 * e_build_stop_runaway - Kill a build that floods Messages.
 */
static void e_build_stop_runaway(void)
{
 g_build.runaway = 1;
 e_build_signal(SIGKILL);
 e_build_close_stream(g_build.efd);
 e_build_close_stream(g_build.wfd);
}

/**
 * e_build_pump_stream - Read what one pipe has into Messages.
 * @fd: the pipe that woke.
 * Return: the bytes read, 0 at EOF, E_PUMP_AGAIN when there was nothing.
 */
static int e_build_pump_stream(int fd)
{
 FENSTER *mf = e_build_messages(g_build.cn);
 BUFFER *b = NULL;

 if (mf)
  b = e_window_text(mf);
 if (fd == g_build.efd)
  return(e_p_pump_fd(fd, &g_build.eacc, &g_build.eacclen, b));
 return(e_p_pump_fd(fd, &g_build.wacc, &g_build.wacclen, b));
}

/**
 * e_build_on_output - The fd loop's callback for the child's stdout and
 * stderr: every line lands in Messages as it arrives.
 * @fd: the pipe that woke; @data: unused.
 */
static void e_build_on_output(int fd, void *data)
{
 int n;

 (void)data;
 if (!g_build.active)
  return;
 n = e_build_pump_stream(fd);
 if (n == 0)
  e_build_close_stream(fd);
 if (n > 0)
  g_build.drained += (unsigned long)n;
 if (g_build.drained >= E_BUILD_RUNAWAY_MAX)
  e_build_stop_runaway();
 if (e_build_streams_open())
 {
  e_build_paint();
  return;
 }
 e_build_after_streams_closed();
}

/**
 * e_build_on_tick - The heartbeat: turn the waiting line.
 * @data: unused.
 *
 * It runs while the build is silent too, so the seconds on the waiting line
 * keep counting during a long compile or link that prints nothing.
 */
static void e_build_on_tick(void *data)
{
 (void)data;
 if (!g_build.active || g_build.held)
  return;
 if (!e_build_streams_open())
 {
  if (e_build_try_reap())
   e_build_finish_or_hold();
  return;
 }
 e_build_wait_line_say();
 e_build_paint();
}

/**
 * e_build_heartbeat_start - Start the timer that turns the waiting line.
 *
 * Present only while a build runs, so the idle editor still sleeps until a
 * key.
 */
static void e_build_heartbeat_start(void)
{
 g_build.hb_timer = wpe_timer_add(E_BUILD_TICK_NS / WPE_TIMER_NS_PER_MS, 1,
                                  e_build_on_tick, NULL);
 if (g_build.hb_timer < 0)
  g_build.hb_timer = WPE_TIMER_NONE;
}

/**
 * e_build_heartbeat_stop - Stop the waiting line's timer.
 */
static void e_build_heartbeat_stop(void)
{
 wpe_timer_del(g_build.hb_timer);
 g_build.hb_timer = WPE_TIMER_NONE;
}

/**
 * e_build_cancel - Esc while a build runs: end it.
 *
 * The child and everything it started get SIGTERM; if they are still there
 * WPE_CHILD_END_GRACE_MS later, SIGKILL (the children's owner's ladder, on
 * the loop).  The step then ends with "build cancelled" in Messages and no
 * later step runs, so no program is linked or started from a build the
 * user stopped.
 */
void e_build_cancel(void)
{
 if (g_build.held)
 {
  e_build_deliver_held();
  return;
 }
 if (!g_build.active || g_build.cancelled)
  return;
 g_build.cancelled = 1;
 wpe_child_end(&e_build_child, SIGTERM);
 if (e_build_try_reap() && e_build_streams_open())
  e_build_let_go_later();         /* the child is gone, what it started is not */
}

/**
 * e_build_end_at_exit - The editor is leaving: end a build that still runs.
 *
 * The build runs in its own process group, so nothing else ends it when the
 * editor goes; a compiler or an interpreter that loops would be left
 * running, unseen, for good.  It and everything it started are killed and
 * nothing waits for it: the editor is ending, and the killed child is then
 * reaped by init, so a wait could only delay the exit.
 */
void e_build_end_at_exit(void)
{
 if (!g_build.active || g_build.reaped || g_build.pid <= 0)
  return;
 e_build_signal(SIGKILL);
}

/**
 * e_build_deliver_held - End a build step that finished behind a dialog.
 *
 * Run once the editor is back in its key loop, the point that is certainly
 * outside every dialog: the jump to the first error and the next step of
 * the build happen there, never under an open box.
 */
static void e_build_deliver_held(void)
{
 if (!g_build.held)
  return;
 if (!wpe_paint_idle())
  return;
 g_build.held = 0;
 e_build_step_end();
}

/**
 * e_build_deliver_held_replay - The screen's owner's turn for a build that
 * ended behind a dialog.
 * @data: unused.
 */
static void e_build_deliver_held_replay(void *data)
{
 (void)data;
 e_build_deliver_held();
}

/**
 * e_build_watch_stream - Hand one output pipe of the child to the fd loop.
 * @fd: the pipe's read end, or E_BUILD_NO_FD.
 *
 * A pipe the loop cannot watch is closed at once: its lines would never
 * reach Messages, and the child would block on it once it filled.
 * Return: 1 when the pipe was refused, else 0.
 */
static int e_build_watch_stream(int fd)
{
 int flags;

 if (fd == E_BUILD_NO_FD)
  return(0);
 flags = fcntl(fd, F_GETFL, 0);
 fcntl(fd, F_SETFL, flags | O_NONBLOCK);
 if (e_fd_watch(fd, POLLIN, e_build_on_output, NULL, "the build output") == 0)
  return(0);
 e_build_close_stream(fd);
 return(1);
}

/**
 * e_build_give_up_unwatched - End a build whose output cannot be read.
 *
 * The bottom row already says why; the build is then cancelled as Esc would
 * cancel it, so the user is not left with a waiting line that never ends,
 * and no later step links or runs a program from a build nobody saw.
 */
static void e_build_give_up_unwatched(void)
{
 e_build_cancel();
 if (!e_build_streams_open())
  e_build_after_streams_closed();   /* no output callback will come */
}

/**
 * e_build_watch_child - Hand the running child's pipes to the fd loop.
 *
 * From here the function returns to the editor at once; the build goes on
 * in e_build_on_output and e_build_on_tick.
 */
static void e_build_watch_child(void)
{
 int refused;

 g_build.efd = efildes[0];
 g_build.wfd = wfildes[0];
 efildes[0] = wfildes[0] = E_BUILD_NO_FD;
 e_build_heartbeat_start();
 refused = e_build_watch_stream(g_build.efd);
 refused |= e_build_watch_stream(g_build.wfd);
 wpe_wait_begin(&g_build_wait);
 e_build_wait_line_say();
 e_build_paint();
 if (refused)
  e_build_give_up_unwatched();
}

/**
 * e_build_flush_fragments - The last bytes of each stream, with no final
 * newline, still go to Messages.
 * @b: the Messages buffer.
 */
static void e_build_flush_fragments(BUFFER *b)
{
 if (g_build.eacclen > 0)
  e_view_append(b, g_build.eacc);
 if (g_build.wacclen > 0)
  e_view_append(b, g_build.wacc);
 if (g_build.eacc)
  FREE(g_build.eacc);
 if (g_build.wacc)
  FREE(g_build.wacc);
 g_build.eacc = g_build.wacc = NULL;
 g_build.eacclen = g_build.wacclen = 0;
}

/**
 * e_build_exit_code - The child's exit code, 0 when it cannot be known.
 *
 * The child's watch reports its status (e_build_child_ended), so a build
 * that failed is reported as failed even when its last command printed
 * nothing the error parser knows.  A child a signal ended has the number a
 * shell gives it, 128 and the signal.
 */
static int e_build_exit_code(void)
{
 if (g_build.pid > 0 && WIFEXITED(g_build.status))
  return(WEXITSTATUS(g_build.status));
 if (g_build.pid > 0 && WIFSIGNALED(g_build.status))
  return(E_BUILD_SIGNAL_BASE + WTERMSIG(g_build.status));
 return(0);
}

/** e_build_ended_well - Did the step's child run and end with exit status 0? */
static int e_build_ended_well(void)
{
 return(g_build.pid > 0 && WIFEXITED(g_build.status) &&
        WEXITSTATUS(g_build.status) == 0);
}

/**
 * e_build_raise_messages - Bring Messages to the top for the step's end.
 * @cn: the desktop.
 *
 * The error list is read from the top window and the jump to an error
 * starts from it; the user may have moved to another window, or closed
 * Messages, while the build ran.
 * Return: the Messages window.
 */
FENSTER *e_build_raise_messages(ECNT *cn)
{
 FENSTER *mf = e_build_messages(cn);
 int i;

 if (!mf)
  return(e_find_or_create_messages(cn));
 for (i = cn->mxedt; i > 0; i--)
  if (cn->f[i] == mf)
   break;
 if (i > 0 && i != cn->mxedt)
  e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 return(cn->f[cn->mxedt]);
}

/**
 * e_build_step_end_window - The Messages window a finished step reports in.
 * @cn: the desktop.
 *
 * A cancelled build leaves the user in the window they moved to; any other
 * step raises Messages, because its rows are read from the top window.
 * Return: the Messages window.
 */
static FENSTER *e_build_step_end_window(ECNT *cn)
{
 FENSTER *mf = e_build_messages(cn);

 if (g_build.cancelled && mf)
  return(mf);
 return(e_build_raise_messages(cn));
}

/**
 * e_build_enter_dir - Work in the directory the child ran in.
 * @saved: where the editor's own directory is kept; @n: its size.
 *
 * The rows a compiler prints name files relative to where it ran, so the
 * error list and the jump read them from there, as they did when the
 * build held the editor in that directory.
 * Return: 1 when the directory was changed (pair with e_build_popd).
 */
static int e_build_enter_dir(char *saved, size_t n)
{
 if (!g_build.dir[0] || wpe_read_path_silent(g_build.dir) || !getcwd(saved, n))
  return(0);
 return(chdir(g_build.dir) == 0);
}

/**
 * e_build_step_verdict - Read the finished step's rows and say how it went.
 * @mf: the Messages window, on top.
 * @ret: the child's exit code.
 * Return: 0 for a success, -1 for a failure, WPE_ESC when cancelled.
 */
static int e_build_step_verdict(FENSTER *mf, int ret)
{
 BUFFER *b = e_window_text(mf);
 int list = 0;

 if (g_build.cancelled)
 {
  e_view_append(b, E_BUILD_CANCELLED_LINE);
  if (g_build.left_running)
   e_view_append(b, E_BUILD_LEFT_LINE);
  g_build_chain_cancelled = 1;
  g_build_chain_list = E_LIST_NO_JUMP;
  return(WPE_ESC);
 }
 if (g_build.runaway)
  e_view_append(b, E_BUILD_RUNAWAY_LINE);
 if (e_view_output_rows(b) - g_build.is > 2)
  list = e_make_error_list_from(mf, g_build_first_row);
 /* A linker's warning is a row of the linker too. */
 if (list == E_LIST_NO_JUMP && e_build_ended_well())
  list = 0;
 g_build_chain_list = list;
 g_build_chain_exit = ret;
 if (ret || list)
  return(-1);
 e_view_append(b, E_BUILD_SUCCESS_LINE);
 return(0);
}

/**
 * e_build_continue - Run what follows a step: the next step, or the end.
 * @cont: the continuation (may be NULL); @f: the window the build is about;
 * @result: the step's result; @data: the continuation's own data.
 *
 * The window is the build's own, asked of the kind's owner, and not simply
 * whatever is on top: a build that succeeded gives the keys back to the
 * window the user was in, and that window can be the project list, which
 * has no text for a continuation to read.
 */
static void e_build_continue(e_build_cont cont, FENSTER *f, int result, void *data)
{
 if (cont)
  cont(f, result, data);
}

/**
 * e_build_step_end - The child is gone: what the old blocking reader ran
 * after its loop, then the continuation.
 */
static void e_build_step_end(void)
{
 ECNT *cn = g_build.cn;
 e_build_cont cont = g_build.cont;
 void *data = g_build.data;
 char cwd_saved[WPE_PATH_SIZE];
 FENSTER *mf;
 int result, cwd_chg;

 e_build_heartbeat_stop();
 wpe_timer_del(g_build.let_go_timer);
 g_build.let_go_timer = WPE_TIMER_NONE;
 e_build_close_stream(g_build.efd);
 e_build_close_stream(g_build.wfd);
 wpe_wait_end(&g_build_wait);
 mf = e_build_step_end_window(cn);
 e_build_flush_fragments(e_window_text(mf));
 if (g_build.pic)
  e_close_view(g_build.pic, 1);
 cwd_chg = e_build_enter_dir(cwd_saved, sizeof cwd_saved);
 if (g_build.pid > 0)
  g_build_chain_ran = 1;
 result = e_build_step_verdict(mf, e_build_exit_code());
 e_view_cursor_to_output_end(e_window_text(mf));
 g_build.active = 0;
 e_build_continue(cont, e_p_source_window(cn), result, data);
 if (cwd_chg)
  e_build_popd(cwd_saved);
}

/**
 * e_build_step_begin - Set up the state of a new step.
 * @cn: the desktop; @mf: Messages; @pic: the old status box, if any;
 * @cont, @data: what runs when the step ends.
 */
static void e_build_step_begin(ECNT *cn, FENSTER *mf, PIC *pic,
                               e_build_cont cont, void *data)
{
 memset(&g_build, 0, sizeof g_build);
 g_build.active = 1;
 g_build.pid = e_save_pid;
 g_build.efd = g_build.wfd = E_BUILD_NO_FD;
 g_build.hb_timer = g_build.let_go_timer = WPE_TIMER_NONE;
 g_build.cn = cn;
 g_build.pic = pic;
 g_build.cont = cont;
 g_build.data = data;
 g_build.start = time(NULL);
 g_build.is = e_view_output_last(e_window_text(mf));
 if (g_build_first_row == E_BUILD_NO_ROW)
  g_build_first_row = g_build.is + 1;
 if (!getcwd(g_build.dir, sizeof g_build.dir))
  g_build.dir[0] = '\0';
}

/**
 * e_p_exec - Run the child e_exec_planned started as one step of a build.
 * @f: the window the build belongs to; @pic: an old status box, or NULL;
 * @cont: what runs when the step has ended (NULL for nothing);
 * @data: handed to @cont.
 *
 * Returns to the editor at once: the step goes on in the background and
 * @cont is called exactly once, with 0 for a success, -1 for a failure and
 * WPE_ESC for a cancelled build.  With no child to run (a project whose
 * objects are all current) the step ends at once, as the old reader did.
 * Return: 0.
 */
int e_p_exec(FENSTER *f, PIC *pic, e_build_cont cont, void *data)
{
 ECNT *cn = f->ed;
 FENSTER *mf = e_find_or_create_messages(cn);

 e_build_step_begin(cn, mf, pic, cont, data);
 if (efildes[0] < 0 && wfildes[0] < 0)
 {
  g_build.pid = 0;
  e_build_mark_reaped();
  e_build_step_end();
  return(0);
 }
 if (efildes[1] >= 0) close(efildes[1]);
 if (wfildes[1] >= 0) close(wfildes[1]);
 efildes[1] = wfildes[1] = E_BUILD_NO_FD;
 e_build_watch_child();
 return(0);
}

#ifdef DEBUGGER
#define E_BUILD_QUIT_DEBUG_QUESTION \
 "The Debugger is Running\nDo You want to Quit Debugging ?"
#define E_BUILD_ANSWER_YES 'Y'

/**
 * e_build_ends_debug_session - Ask whether a build may end the debug session.
 * @f: the window the build key was pressed in.
 *
 * A build replaces the program being debugged, so, as Turbo C asked to
 * reset the program before a rebuild, F9, Alt-C, Ctrl-F9, Install and
 * Execute Make first ask whether to quit debugging.  Yes ends the session
 * and the build goes on.  No or Esc leaves the session exactly as it was,
 * stopped or running: the question comes before the build claims Messages
 * or the pipes the debugger answers on, so the next stop is still marked
 * and the debugger keys keep working.
 * Return: 0 when the build may go on, -1 when the user kept the session.
 */
static int e_build_ends_debug_session(FENSTER *f)
{
 if (e_d_swtch <= 0)
  return(0);
 if (e_message(1, E_BUILD_QUIT_DEBUG_QUESTION, f) != E_BUILD_ANSWER_YES)
  return(-1);
 e_d_quit(f);
 return(0);
}
#else
/* Without the debugger there is no session for a build to end. */
static int e_build_ends_debug_session(FENSTER *f)
{
 (void)f;
 return(0);
}
#endif

/**
 * e_build_chain_begin - Open a build: F9, Alt-C, Ctrl-F9, Execute Make or
 * the debugger's build.
 * @f: the window the key was pressed in.
 * @done: what runs once the whole build has ended, or NULL; @data: its data.
 *
 * Only one build runs at a time; a second one is refused with a line that
 * says Esc cancels the first.  During a debug session the user is asked
 * first whether to end it, before anything of the build is set up.
 * Return: 0 when the build may start, -1 when another one runs or the user
 * kept the debug session.
 */
static int e_build_chain_begin(FENSTER *f, e_build_cont done, void *data)
{
 if (e_build_busy())
 {
  e_build_refuse(f);
  return(-1);
 }
 if (e_build_ends_debug_session(f))
  return(-1);
 e_build_plan_drop();
 g_build_next = NULL;             /* this build's command takes the place of one that still waited */
 g_build_next_data = NULL;
 g_build_src[0] = '\0';
 e_startplan_ahead_forget();
 g_build_chain_open = 1;
 g_build_chain_ran = 0;
 g_build_first_row = E_BUILD_NO_ROW;
 g_build_chain_cancelled = 0;
 g_build_chain_list = 0;
 g_build_chain_exit = 0;
 g_build_chain_pattern_said = 0;
 g_built_failed = 0;
 g_build_up_to_date[0] = '\0';
 g_build_final = done;
 g_build_final_data = data;
 return(0);
}

/* What a warning row of Messages starts with: U+26A0 WARNING SIGN and a
   blank, from the same symbol block as the window's other glyphs. */
#define E_BUILD_WARNING_MARK "\342\232\240 "

/**
 * e_build_mark_row - Put the warning mark in front of one Messages row.
 * @b: the Messages buffer; @y: the row.
 */
static void e_build_mark_row(BUFFER *b, int y)
{
 size_t m = strlen(E_BUILD_WARNING_MARK);

 if (!wpe_row_has(b, y))
  return;
 if (!strncmp(wpe_row_text(b, y, 0), E_BUILD_WARNING_MARK, m))
  return;                                 /* marked by an earlier step */
 (void)e_buffer_row_prepend(b, y, E_BUILD_WARNING_MARK, (int)m);
}

/**
 * e_build_mark_warnings - Mark every warning row of the error list.
 * @b: the Messages buffer.
 *
 * The user tells at a glance which rows only advise and which stopped the
 * build; Alt-T and Alt-V still walk both.
 */
static void e_build_mark_warnings(BUFFER *b)
{
 int i;

 for (i = 0; i < err_num; i++)
  if (err_li[i].kind == E_ROW_WARNING)
   e_build_mark_row(b, err_li[i].row);
}

/**
 * e_build_plural - The "s" of "2 errors", none for "1 error".
 * @n: the count.
 */
static const char *e_build_plural(int n)
{
 if (n == 1)
  return("");
 return("s");
}

/* The count line of the last build, said again on the status row: a short
   Messages window scrolls to the error row and may not show its last row. */
static char g_build_count_line[160];

/**
 * e_build_print_count - End Messages with "N errors, M warnings".
 * @b: the Messages buffer; @result: the build's result.
 *
 * The count Borland showed when a build ended.  A failed build that
 * counted no error (a command that could not run, a recipe that failed
 * with only make's own row) says so with its exit status, so "0 errors"
 * never reads as a success.
 */
static void e_build_print_count(BUFFER *b, int result)
{
 char line[160];
 WpeFmtText text;
 int i, errors = 0, warnings = 0;

 for (i = 0; i < err_num; i++)
 {
  if (err_li[i].kind == E_ROW_WARNING)
   warnings++;
  if (err_li[i].kind == E_ROW_ERROR)
   errors++;
 }
 wpe_fmt_begin_shown(&text, line, sizeof line);
 wpe_fmt_add(&text, "%d error%s, %d warning%s",
             errors, e_build_plural(errors), warnings, e_build_plural(warnings));
 if (result && errors == 0)
  wpe_fmt_add(&text, "; the build failed (exit status %d)", g_build_chain_exit);
 e_view_append(b, line);
 WPE_FMT_SHOWN(g_build_count_line, "%s", line);
}

/* What the last e_make_error_list found to say about the compiler's message
   pattern, as one row, or "" when the pattern was read as written. */
#define E_BUILD_PATTERN_SAY_SIZE 512
static char g_build_pattern_say[E_BUILD_PATTERN_SAY_SIZE];

/**
 * e_build_say_pattern - Tell the user why a build's rows were not all
 * recognised: the compiler's message pattern was refused, was read
 * differently from how it was written, or was too costly for a row.
 * @b: the Messages buffer.
 *
 * Without this row a build with an unusable pattern ends with "0 errors"
 * and no hint that the pattern, not the code, is the reason.  The row is
 * written once per build, just before its count line.
 */
static void e_build_say_pattern(BUFFER *b)
{
 if (g_build_chain_pattern_said || !g_build_pattern_say[0])
  return;
 g_build_chain_pattern_said = 1;
 e_view_append(b, g_build_pattern_say);
}

/**
 * e_build_say_record - Tell the user in Messages why the next F9 will build
 * everything again, and which folder is the reason.
 * @b: the Messages buffer.
 *
 * On the status row the build's count takes the place of the same words.
 */
static void e_build_say_record(BUFFER *b)
{
 char folder[WPE_PATH_SIZE], line[WPE_PATH_MSG_MAX];

 if (!g_built_failed)
  return;
 if (wpe_startcmd_built_folder(folder, sizeof folder))
  WPE_FMT_SHOWN(line, "%s", e_build_record_text(g_built_failed));
 else
  WPE_FMT_SHOWN(line, "%s (%s)", e_build_record_text(g_built_failed), folder);
 e_view_append(b, line);
}

/* The row of Messages the first line of a tool's words is put on.  The first
   of them may find Messages at another width, and the rows above it move. */
static int g_build_words_first;

/**
 * e_build_words_begin - A tool is about to say its lines in Messages.
 * @f: any window of the desk.
 *
 * Called before the lines are said, and e_build_words_listed after them, with
 * Messages open, closed or never opened.  An empty last row is the one the
 * next line takes.
 */
void e_build_words_begin(FENSTER *f)
{
 FENSTER *mf = e_window_pane_find(f->ed, WPE_PANE_MESSAGES);
 BUFFER *b = mf != NULL ? e_window_text(mf) : e_p_m_buffer;
 int last = b != NULL ? e_view_output_last(b) : -1;

 if (last >= 0 && wpe_row_len(b, last) == 0)
  g_build_words_first = last;
 else
  g_build_words_first = last + 1;
}

/**
 * e_build_words_listed - Make the lines a tool said in Messages since
 * e_build_words_begin walkable and go to the first one.
 * @f: the window on top.
 *
 * What the user gets: when a debug adapter refuses to start because the
 * program does not build, the compiler's lines it said are in Messages and
 * Next Error (Alt-T) goes through them to the lines of the source, as after
 * a build of the editor's own.  An error of an older build that still stands
 * above them is not gone to.
 * Return: as e_show_error: 0 when it went to a line, else 1.
 */
int e_build_words_listed(FENSTER *f)
{
 FENSTER *mf = e_find_or_create_messages(f->ed);
 char cwd_saved[WPE_PATH_SIZE];
 int cwd_chg = e_build_pushd(e_p_source_window(f->ed), cwd_saved, sizeof cwd_saved);

 e_make_error_list_from(mf, g_build_words_first);       /* the adapter built in the build's folder */
 if (cwd_chg)
  e_build_popd(cwd_saved);
 return(e_show_error(0, f));
}

/**
 * e_build_tally - Read the whole build's rows again and end Messages with
 * their count, every warning row marked.
 * @mf: the Messages window, on top; @result: the build's result.
 */
static void e_build_tally(FENSTER *mf, int result)
{
 e_make_error_list_from(mf, g_build_first_row);
 e_build_mark_warnings(e_window_text(mf));
 e_build_say_pattern(e_window_text(mf));
 e_build_say_record(e_window_text(mf));
 e_build_print_count(e_window_text(mf), result);
 e_view_cursor_to_output_end(e_window_text(mf));
 e_messages_scroll_to_bottom(mf);
}

/**
 * e_build_return_to_source - After a build that succeeded, give the keys
 * back to the window the user was in instead of leaving them in Messages.
 * @cn: the desktop, the Messages pane on top.
 *
 * The window the user was in gets the keys back whatever its kind, so a
 * build started from the project list returns to the project list.  That is
 * safe because the text loop notices the change at its own wait and leaves:
 * the dispatcher then enters the loop that belongs to the window on top.
 */
static void e_build_return_to_source(ECNT *cn)
{
 FENSTER *mf = cn->f[cn->mxedt];
 FENSTER *src = e_window_top_except_pane(cn, WPE_PANE_MESSAGES);
 int i;

 if (src != NULL && src != mf)
 {
  for (i = cn->mxedt; i > 0 && cn->f[i] != src; i--)
   ;
  e_switch_window(cn->edt[i], mf);
  return;
 }
 e_cursor(mf, 1);
 e_schirm(mf, 1);
}

/**
 * e_build_settle_top - Paint the cursor and the line:column of the window
 * now on top.
 * @cn: the desktop.
 *
 * A build ends from the fd loop, not from a key, so the key loop's own
 * repaint of the status row does not follow it: without this the window
 * the jump landed in still showed the old line and column.  A window that
 * holds no text has no line and column row, so only the screen is refreshed
 * for it.
 */
static void e_build_settle_top(ECNT *cn)
{
 FENSTER *top = cn->f[cn->mxedt];

 if (e_window_is_text(top))
 {
  e_cursor(top, 1);
  e_zlsplt(top);
 }
 e_refresh();
}

/* What Messages says when a build found everything current. */
#define E_BUILD_UP_TO_DATE_FMT "nothing to build: %s is up to date"

/**
 * e_build_report_up_to_date - A build that ran no command says so.
 * @cn: the desktop; @result: the build's result.
 *
 * Messages is started afresh with one line naming what is current, the
 * same words for F9 and Alt-C, and the keys go back to the source window:
 * the old run's lines no longer stand there as if the key had redone them.
 */
static void e_build_report_up_to_date(ECNT *cn, int result)
{
 FENSTER *mf;
 size_t n;
 char *line;

 if (result || !g_build_up_to_date[0])
  return;
 if (e_new_message(e_p_source_window(cn)))
  return;
 e_set_error_list(0, NULL, NULL, NULL, NULL);
 mf = e_build_raise_messages(cn);
 n = strlen(E_BUILD_UP_TO_DATE_FMT) + strlen(g_build_up_to_date) + 1;
 line = MALLOC(n);
 snprintf(line, n, E_BUILD_UP_TO_DATE_FMT, g_build_up_to_date);
 e_view_append(e_window_text(mf), line);
 FREE(line);
 e_messages_scroll_to_bottom(mf);
 e_build_return_to_source(cn);
 e_build_settle_top(cn);
}

/**
 * e_build_has_error_to_jump_to - Did the failed build leave a row to go to?
 * @result: the build's result.
 *
 * A build can fail with nothing the error walk understands, such as a
 * tool's one-line message with no file and line.  The report then shows
 * Messages itself, with that line and the count, instead of trying a jump
 * that returns at once and leaves the screen as the waiting line left it.
 * Return: 1 when the first error row can be jumped to.
 */
static int e_build_has_error_to_jump_to(int result)
{
 if (!result || g_build_chain_list == E_LIST_NO_JUMP)
  return(0);
 return(err_num > 0);
}

/**
 * e_build_say_count - The count of the build on the status row, and in the
 * same line that other files have the name of the row the cursor went to.
 *
 * A row too narrow keeps its end, so what does not fit is left out instead:
 * first what follows the counts (Messages says it too), then the notice.
 */
static void e_build_say_count(FENSTER *f, int others)
{
 char line[sizeof g_build_count_line + sizeof E_ERR_OTHERS_SHORT + 2];
 int counts = (int)strcspn(g_build_count_line, ";");
 int room = e_status_room();

 if (others)
 {
  (void)WPE_FMT_SHOWN(line, "%s; %s", g_build_count_line, E_ERR_OTHERS_SHORT);
  if ((int)strlen(line) > room)
   (void)WPE_FMT_SHOWN(line, "%.*s; %s", counts, g_build_count_line,
                       E_ERR_OTHERS_SHORT);
  if ((int)strlen(line) <= room)
  {
   e_status_say(f, line);
   return;
  }
 }
 (void)WPE_FMT_SHOWN(line, "%s", g_build_count_line);
 if ((int)strlen(line) > room)
  line[counts] = '\0';
 e_status_say(f, line);
}

/**
 * e_build_chain_report - What the user reads when a build has ended.
 * @cn: the desktop; @result: the build's result.
 *
 * A failed build puts the cursor on its first error, a successful one
 * gives the keys back to the source; a cancelled one stays where it was,
 * with "build cancelled" as the last row of Messages.
 */
static void e_build_chain_report(ECNT *cn, int result)
{
 FENSTER *mf;
 int jumped = 0;                 /* e_show_error's answer: 0 when it landed */

 if (!g_build_chain_ran)
 {
  e_build_report_up_to_date(cn, result);
  return;
 }
 if (g_build_chain_cancelled)
 {
  e_build_paint();
  return;
 }
 mf = e_build_raise_messages(cn);
 e_build_tally(mf, result);
 if (e_build_has_error_to_jump_to(result))
  jumped = e_show_error(err_no = 0, mf);
 else if (!result)
  e_build_return_to_source(cn);
 else
 {
  e_cursor(mf, 1);
  e_schirm(mf, 1);
 }
 e_build_settle_top(cn);
 /* Where Borland showed "Errors: N" when a build ended: the user reads the
    count whatever the height of Messages.  A jump that could not happen
    has already said why on that row ("cannot find <name>"), and that word
    matters more than the count, so it stays. */
 if (jumped == 0)
  e_build_say_count(cn->f[cn->mxedt],
                    e_build_has_error_to_jump_to(result) && err_li[err_no].others);
}

#define E_BUILD_NEXT_WHAT "what follows the build"
#define E_BUILD_SOURCE_GONE_FMT "%s is not open any more: nothing was started"
#define E_BUILD_SOURCE_REMOVED_FMT "%s is not on the disk any more: nothing was started"
#define E_BUILD_PROJECT_GONE    "The project is not open any more: nothing was started"

static int e_p_file_exists(const char *name);

/**
 * e_build_source_gone - Was the file or the project this build is for closed,
 * or removed from the disk, since the user's key?
 * Return: 1 when it is gone.
 */
static int e_build_source_gone(void)
{
 if (g_build_src[0] == '\0')
  return(!e__project);            /* Close Project clears it; the project's name stays known */
 if (!e_p_file_exists(g_build_src))
  return(1);
 return(e_build_file_window(WpeEditor) == NULL);
}

/** e_build_say_source_gone - Tell the user why nothing starts after his build. */
static void e_build_say_source_gone(void)
{
 FENSTER *top = WpeEditor->f[WpeEditor->mxedt];
 char line[WPE_PATH_MSG_MAX];
 const char *name = strrchr(g_build_src, DIRC);

 if (g_build_src[0] == '\0')
 {
  e_status_say_until_key(top, E_BUILD_PROJECT_GONE);
  return;
 }
 if (!name)
  name = g_build_src;
 else
  name++;
 if (!e_p_file_exists(g_build_src))
  WPE_FMT_SHOWN(line, E_BUILD_SOURCE_REMOVED_FMT, name);
 else
  WPE_FMT_SHOWN(line, E_BUILD_SOURCE_GONE_FMT, name);
 e_status_say_until_key(top, line);
}

/**
 * e_build_next_turn - At the key loop's turn: do what the build was made for.
 * @unused: the screen owner's data.
 *
 * It works in the folder the build's child ran in, as it did when it was run
 * from the build's own end.  When the file it was built from is gone by now,
 * nothing starts, and the bottom row says so.
 */
static void e_build_next_turn(void *unused)
{
 e_build_cont next = g_build_next;
 void *data = g_build_next_data;
 char cwd_saved[WPE_PATH_SIZE];
 int cwd_chg, result = 0;

 (void)unused;
 g_build_next = NULL;
 g_build_next_data = NULL;
 if (!next)
  return;                         /* a new build has taken its place */
 if (e_build_source_gone())
 {
  e_build_say_source_gone();
  result = -1;                    /* what waited is told, and starts nothing */
 }
 cwd_chg = e_build_enter_dir(cwd_saved, sizeof cwd_saved);
 e_build_continue(next, e_p_source_window(WpeEditor), result, data);
 if (cwd_chg)
  e_build_popd(cwd_saved);
}

/**
 * e_build_next_waits - Must what follows this build wait for the turn?
 * @next: what follows; @data: its data; @result: the build's result.
 *
 * What the user gets: a build ends inside a callback, while he types or has a
 * dialog open.  What follows it may have to ask him something (a debugger's
 * start-up file the build has just written), so it goes on between two keys,
 * with no dialog open, and never in the middle of either.
 * Return: 1 when it was kept for the turn, 0 to run it now.
 */
static int e_build_next_waits(e_build_cont next, void *data, int result)
{
 if (!next || result || wpe_paint_key_work_may())
  return(0);
 g_build_next = next;
 g_build_next_data = data;
 /* any desk: the project list has no text and may be the window on top */
 if (wpe_paint_at_every_turn(e_build_next_turn, NULL, E_BUILD_NEXT_WHAT) != WPE_PAINT_REFUSED)
  return(1);
 g_build_next = NULL;             /* no room to keep it: a question is then answered no and told */
 g_build_next_data = NULL;
 return(0);
}

/**
 * e_build_chain_end - The last step of a build has ended: report it, then
 * run what was waiting for the build.
 * @f: the top window; @result: the build's result; @data: unused.
 */
static void e_build_chain_end(FENSTER *f, int result, void *data)
{
 e_build_cont done = g_build_final;
 void *done_data = g_build_final_data;
 ECNT *cn = f->ed;

 (void)data;
 g_build_chain_open = 0;
 g_build_final = NULL;
 g_build_final_data = NULL;
 e_build_chain_report(cn, result);
 if (e_build_next_waits(done, done_data, result))
  return;
 e_build_continue(done, e_p_source_window(cn), result, done_data);
}

/**
 * e_err_column_index - The 0-based screen column of row @n's column.
 * @n: a row of the error list.
 *
 * Compilers count columns from 1 ("t.c:3:5" is the fifth character); the
 * cursor counts from 0.  Without this the jump landed one character to the
 * right of the one the compiler names, which at the end of a line was not
 * even visible.  A row with no column lands on the start of the line.
 * Return: the column to put the cursor on.
 */
static int e_err_column_index(int n)
{
 if (err_li[n].x <= 0)
  return(0);
 return(err_li[n].x - 1);
}

/* The tab stops a compiler counts display columns with (gcc's -ftabstop). */
#define E_ERR_COMPILER_TAB 8

/**
 * e_err_byte_of_display_column - The byte a compiler's display column names.
 * @b: the source buffer; @y: the error's row; @col: the 0-based column.
 *
 * The compiler's columns and the editor's are not the same everywhere: a
 * byte that is no character takes one column for the compiler and four in
 * the editor, which shows it as \xnn, a control one and two, and a tab stops
 * every eight columns for the compiler whatever the editor's own tabs are.
 * So the row is walked with the compiler's widths, and the user lands on its
 * token also in a file that is not UTF-8.
 * Return: the byte, the row's length for a column past the end.
 */
static int e_err_byte_of_display_column(BUFFER *b, int y, int col)
{
 WpeRowUnit u;
 int at = 0, i = 0, len = wpe_row_len(b, y);

 while (i < len && at < col)
 {
  wpe_row_unit_at(b, y, i, at, E_ERR_COMPILER_TAB, &u);
  if (u.kind == WPE_UNIT_CLUSTER || u.kind == WPE_UNIT_TAB)
   at += u.cells;
  else
   at++;
  i += u.bytes;
 }
 return(i);
}

/**
 * e_err_land_on_column - Put the cursor of @b, already on the error's line,
 * on the character row @n's column names.
 * @b: the source buffer; @n: a row of the error list.
 *
 * A column counted in display columns is walked with the compiler's widths;
 * one counted in bytes goes to that byte, which the owner brings back to the
 * start of the character it falls in.  The user's cursor is then on the
 * compiler's token whichever unit the compiler counts in, also on a line
 * with an accented letter before the error.
 */
static void e_err_land_on_column(BUFFER *b, int n)
{
 int col = e_err_column_index(n);

 if (err_li[n].colunit != E_COL_UNIT_BYTE)
  col = e_err_byte_of_display_column(b, b->b.y, col);
 e_buffer_cursor_set(b, b->b.y, col);
}

/* How many Messages rows after a compiler's message are searched for the
   caret row its snippet ends with. */
#define E_ERR_CARET_LOOKAHEAD 4

/**
 * e_err_caret_gutter - The bytes a caret row spends on a gutter.
 * @row: the row's text; @len: its length.
 *
 * gcc writes its caret row as "      |    ^~~", a gutter of spaces and a bar
 * that lines up with the line number column of the snippet above; older
 * clang writes no gutter (a newer one may write it as gcc does, and both
 * are read).
 * Return: the offset the row's own text starts at, 0 when it has no gutter.
 */
static int e_err_caret_gutter(const char *row, int len)
{
 int i = 0;

 while (i < len && row[i] == ' ')
  i++;
 if (i < len && row[i] == '|')
 {
  i++;
  if (i < len && row[i] == ' ')
   i++;
  return(i);
 }
 return(0);
}

/**
 * e_err_caret_column - Where the caret of a caret row stands.
 * @row: the row's text after its gutter; @len: its length.
 * Return: the number of characters before the first caret, -1 when the row
 * is no caret row (it holds a caret and nothing but caret marks and spaces).
 */
static int e_err_caret_column(const char *row, int len)
{
 int i, at = -1;

 for (i = 0; i < len; i++)
 {
  if (row[i] == '^' && at < 0)
   at = i;
  else if (!strchr(" ^~+-<>|", row[i]))
   return(-1);
 }
 return(at);
}

/**
 * e_err_unit_from_caret - What a compiler counted its column in, read from
 * the caret it drew under the same line.
 * @snippet: the source line the compiler printed; @len: its length;
 * @caret: the caret's display column in that line; @reported: the compiler's
 * 1-based column.
 *
 * The caret stands where the compiler's own text shows the token, so the
 * compiler cannot disagree with it: when the reported column is the caret's
 * display column the compiler counts display columns, when it is the byte
 * the caret stands over the compiler counts bytes.  A tab before the caret or
 * any other number gives no answer, because compilers draw a tab as spaces of
 * their own choosing: clang draws it as four, so on a line with a tab and no
 * accented letter the caret's column and the byte count differ, and neither
 * is the reported number only when the compiler counts bytes.  The one limit:
 * a tab drawn as four spaces against three bytes of accented letters makes
 * the caret's column equal the reported byte count, and it is read as screen
 * columns.
 * Return: E_COL_UNIT_DISPLAY, E_COL_UNIT_BYTE or E_COL_UNIT_UNKNOWN.
 */
static int e_err_unit_from_caret(const char *snippet, int len, int caret,
  int reported)
{
 int bytes = 0, cols = 0;
 EUtf8Cluster cluster;

 while (cols < caret && bytes < len)
 {
  if (snippet[bytes] == '\t')
   return(E_COL_UNIT_UNKNOWN);
  bytes += e_utf8_cluster_at((const unsigned char *)snippet + bytes,
    len - bytes, &cluster);
  cols += cluster.cols;
 }
 if (cols != caret)
  return(E_COL_UNIT_UNKNOWN);
 if (reported - 1 == caret)
  return(E_COL_UNIT_DISPLAY);
 if (reported - 1 == bytes)
  return(E_COL_UNIT_BYTE);
 return(E_COL_UNIT_UNKNOWN);
}

/* The longest Messages row read for its caret or its closing line; a longer
   row is no caret row and no closing row. */
#define E_ERR_ROW_COPY_MAX 512

/**
 * e_err_row_copy - Copy Messages row @y, to read it as a string.
 * @b: the Messages buffer; @y: the row; @dst: E_ERR_ROW_COPY_MAX bytes.
 * Return: the row's length, -1 when it is too long to be read.
 */
static int e_err_row_copy(BUFFER *b, int y, char *dst)
{
 int len = wpe_row_len(b, y);

 if (len >= E_ERR_ROW_COPY_MAX)
  return(-1);
 len = wpe_row_copy(b, y, 0, dst, len);
 dst[len] = '\0';
 return(len);
}

/**
 * e_err_text_is_message - Is this row a compiler's message of its own?
 * @row: the row's text.
 *
 * "t.c:3:5: error: ...", also a warning or a note: the next message starts
 * here, so a caret below is not this message's.
 */
static int e_err_text_is_message(const char *row)
{
 return(strstr(row, ": error: ") != NULL || strstr(row, ": warning: ") != NULL ||
   strstr(row, ": note: ") != NULL || strstr(row, ": fatal error: ") != NULL);
}

/**
 * e_err_unit_of_message - What the compiler counted the column of the
 * message at Messages row @y in, by the caret rows it printed.
 * @b: the Messages buffer; @y: the row of the message; @reported: the
 * compiler's 1-based column; @drawn: set to 1 when the message has a caret
 * row, whether it could be read or not.
 *
 * The search stops at the next message: a message with no snippet of its own
 * must not read the caret of the one after it.
 * Return: E_COL_UNIT_*; E_COL_UNIT_UNKNOWN when there is no caret or it
 * cannot be read.
 */
static int e_err_unit_of_message(BUFFER *b, int y, int reported, int *drawn)
{
 char snippet[E_ERR_ROW_COPY_MAX], row[E_ERR_ROW_COPY_MAX];
 int r, last = y + E_ERR_CARET_LOOKAHEAD;
 int gutter, caret, len, snippet_len;

 for (r = y + 1; r <= last && r < b->mxlines; r++)
 {
  len = e_err_row_copy(b, r, row);
  if (len < 0)
   continue;
  if (e_err_text_is_message(row))
   return(E_COL_UNIT_UNKNOWN);
  gutter = e_err_caret_gutter(row, len);
  caret = e_err_caret_column(row + gutter, len - gutter);
  if (caret < 0 || r == y + 1)
   continue;
  *drawn = 1;
  snippet_len = e_err_row_copy(b, r - 1, snippet);
  if (snippet_len < gutter)
   return(E_COL_UNIT_UNKNOWN);
  return(e_err_unit_from_caret(snippet + gutter, snippet_len - gutter,
    caret, reported));
 }
 return(E_COL_UNIT_UNKNOWN);
}

/**
 * e_err_count_word - Skip "3 errors" or "1 warning" at @i of @row.
 * @row: the row's text; @len: its length; @i: the offset, moved past it.
 * Return: 1 when the row has a count and "error" or "warning" at @i, else 0.
 */
static int e_err_count_word(const char *row, int len, int *i)
{
 int at = *i;

 if (at >= len || !isdigit((unsigned char)row[at]))
  return(0);
 while (at < len && isdigit((unsigned char)row[at]))
  at++;
 if (at < len && row[at] == ' ')
  at++;
 else
  return(0);
 if (!strncmp(row + at, "error", 5))
  at += 5;
 else if (!strncmp(row + at, "warning", 7))
  at += 7;
 else
  return(0);
 if (at < len && row[at] == 's')
  at++;
 *i = at;
 return(1);
}

/**
 * e_err_summary_row - Is this the row clang ends a build with: "1 error
 * generated.", "2 warnings generated." or "1 warning and 1 error generated."?
 * @row: the row's text; @len: its length.
 */
static int e_err_summary_row(const char *row, int len)
{
 static const char generated[] = " generated";
 static const char joined[] = " and ";
 int i = 0;

 if (!e_err_count_word(row, len, &i))
  return(0);
 if (!strncmp(row + i, joined, sizeof joined - 1))
 {
  i += sizeof joined - 1;
  if (!e_err_count_word(row, len, &i))
   return(0);
 }
 return(!strncmp(row + i, generated, sizeof generated - 1));
}

/* What e_err_next_summary has found: not looked for yet, or no closing row
   at or after the last row asked. */
#define E_ERR_SUMMARY_UNASKED (-2)
#define E_ERR_SUMMARY_NONE    (-1)

/**
 * e_err_next_summary - The first clang closing row ("2 errors generated.")
 * at or after Messages row @from.
 * @b: the Messages buffer; @from: a row; @found: what the last call found,
 * E_ERR_SUMMARY_UNASKED to start.
 *
 * A clang run ends the messages of one compilation with that row, which gcc
 * never writes, so the messages between the previous closing row and this
 * one are clang's.  Asked for rows in increasing order, the buffer is read
 * once whatever the number of messages.
 * Return: the row of the closing row, E_ERR_SUMMARY_NONE when none follows.
 */
static int e_err_next_summary(BUFFER *b, int from, int found)
{
 char row[E_ERR_ROW_COPY_MAX];
 int y, len;

 if (found == E_ERR_SUMMARY_NONE || (found >= from))
  return(found);
 for (y = from; y < b->mxlines; y++)
 {
  len = e_err_row_copy(b, y, row);
  if (len >= 0 && e_err_summary_row(row, len))
   return(y);
 }
 return(E_ERR_SUMMARY_NONE);
}

/**
 * e_err_set_units - Say what each of the entries @first to @last - 1 of the
 * error list counts its column in.
 * @b: the Messages buffer; @first, @last: the entries a message made;
 * @summary: what e_err_next_summary found last, updated.
 *
 * Each message is read by the caret its compiler drew, which tells gcc
 * before 11 (bytes) from gcc 11 and later (screen columns) and a gcc told to
 * count either, so a make that runs both is read right for each.  Only a
 * message whose caret row is there and cannot be read (a tab before it) is
 * clang's if a clang closing row follows it, and counts bytes: clang writes
 * that row only with its carets, so a message with no caret is not clang's.
 * Any other is taken as a screen column, which is what gcc counts by default.
 */
static void e_err_set_units(BUFFER *b, int first, int last, int *summary)
{
 int k, unit, drawn;

 for (k = first; k < last; k++)
 {
  unit = E_COL_UNIT_UNKNOWN;
  drawn = 0;
  if (err_li[k].x > 0)
   unit = e_err_unit_of_message(b, err_li[k].row, err_li[k].x, &drawn);
  if (unit == E_COL_UNIT_UNKNOWN && drawn)
  {
   *summary = e_err_next_summary(b, err_li[k].row, *summary);
   if (*summary != E_ERR_SUMMARY_NONE)
    unit = E_COL_UNIT_BYTE;
  }
  if (unit == E_COL_UNIT_UNKNOWN)
   unit = E_COL_UNIT_DISPLAY;
  err_li[k].colunit = unit;
 }
}

/* Rows of context kept above the current error row when Messages scrolls
   to it. */
#define E_ERR_ROW_CONTEXT 1

/**
 * e_err_show_row_in_messages - Put the Messages cursor on row @n's line
 * and scroll Messages so it can be read.
 * @cn: the desktop; @n: a row of the error list.
 *
 * The jump moves the source cursor; the message that sent it there stays
 * on screen beside it, as Borland's Messages window highlighted the
 * message of the current error.  Messages scrolls only when the row is
 * out of sight, so the rows around it (and the count at the end of a
 * build) stay where the user saw them.
 */
static void e_err_show_row_in_messages(ECNT *cn, int n)
{
 FENSTER *mf = e_build_messages(cn);
 int row = err_li[n].row, visible_h;

 if (!mf || row < 0 || row >= e_window_text(mf)->mxlines)
  return;
 visible_h = mf->e.y - mf->a.y - 1;
 e_buffer_cursor_set(e_window_text(mf), row, 0);
 if (row < e_window_screen(mf)->c.y || row >= e_window_screen(mf)->c.y + visible_h)
  e_window_screen(mf)->c.y = row - E_ERR_ROW_CONTEXT;
 if (e_window_screen(mf)->c.y < 0)
  e_window_screen(mf)->c.y = 0;
 e_schirm(mf, 0);
}

/* What the status row says for a row naming a file that is not there. */
#define E_ERR_MISSING_FMT "cannot find %s"

/**
 * e_err_say_missing - A row names a file the editor cannot find.
 * @f: the window on top; @name: the name the row gives.
 *
 * The status row says so and nothing is opened: a jump used to open a new,
 * empty window under that name, which a later save would have written to
 * disk as a file nobody asked for.
 * Return: 1, the answer of a jump that did not happen.
 */
static int e_err_say_missing(FENSTER *f, const char *name)
{
 size_t n = strlen(E_ERR_MISSING_FMT) + strlen(name) + 1;
 char *text = MALLOC(n);

 snprintf(text, n, E_ERR_MISSING_FMT, name);
 e_status_say(f, text);
 FREE(text);
 return(1);
}

static FENSTER *e_p_source_window(ECNT *cn);

/**
 * e_err_locate_file - Where the file an error row names is to be found.
 * @cn: the desktop; @name: the name as the compiler printed it.
 *
 * A compiler names a file relative to the directory it ran in, and the
 * first jump happens there; a later Alt-T or Enter runs from the key loop
 * in the directory the editor was started in, which may be another one
 * ("wpe sub/t.c" from the parent, a make that failed in two files).  The
 * name is tried as it stands, then from the directory the build runs in,
 * so the second file of such a build still opens where the compiler said.
 * Return: a new path the caller frees, or NULL when neither place has it.
 */
static char *e_err_locate_file(ECNT *cn, const char *name)
{
 char *dir, *path;

 if (e_p_file_exists(name))
  return(WpeStrdup(name));
 if (name[0] == DIRC)
  return(NULL);
 dir = e_build_dir(e_p_source_window(cn));
 if (!dir)
  return(NULL);
 path = e_mkfilename(dir, (char *)name);
 FREE(dir);
 if (path && e_p_file_exists(path))
  return(path);
 if (path)
  FREE(path);
 return(NULL);
}

/** e_err_window_at - Is there a window holding the file @path names? */
static int e_err_window_at(ECNT *cn, const char *path)
{
 int i;

 for (i = cn->mxedt; i > 0; i--)
  if (e_build_window_holds(cn->f[i], path))
   return(1);
 return(0);
}

/** e_err_path_under - Is the file @path inside the folder @folder? */
static int e_err_path_under(const char *path, const char *folder)
{
 char file[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];
 size_t len;

 if (!wpe_read_real_name(path, file) || !wpe_read_real_name(folder, dir))
  return(0);
 len = strlen(dir);
 return(!strncmp(file, dir, len) && file[len] == DIRC);
}

/**
 * e_err_only_window_ending - The open file whose path ends in @name, when
 * there is exactly one.
 * @cn: the desktop; @name: a row's file name; what it climbs (./ ../) is left
 * out, as it is from a folder the row does not tell.
 * @under: the folder the file must be in, or NULL for any.
 * Return: a new path the caller frees, or NULL.
 */
static char *e_err_only_window_ending(ECNT *cn, const char *name,
  const char *under)
{
 char *only = NULL;
 size_t len;
 int i;

 while (!strncmp(name, "./", 2) || !strncmp(name, "../", 3))
  name = strchr(name, DIRC) + 1;
 len = strlen(name);
 for (i = cn->mxedt; i > 0; i--)
 {
  FENSTER *w = cn->f[i];
  char *path;
  size_t have;

  if (!w->dirct || !w->datnam || !e_window_title_is(w, w->datnam))
   continue;
  path = e_mkfilename(w->dirct, w->datnam);
  have = strlen(path);
  if (have > len && path[have - len - 1] == DIRC &&
      !strcmp(path + have - len, name) &&
      (!under || e_err_path_under(path, under)))
  {
   if (only)
   {
    FREE(only);
    FREE(path);
    return(NULL);
   }
   only = path;
  }
  else
   FREE(path);
 }
 return(only);
}

/**
 * e_err_row_path - The file row @n of the error list names.
 * @cn: the desktop; @n: a row of the list.
 *
 * A compiler's row is read from the folder it was printed in.  Not every
 * build says which that was (ninja, cmake, make --no-print-directory, another
 * language), so where nothing is there under that reading the row is looked
 * for as e_err_locate_file does, and then among the open files.  Where make
 * did name the folder, only an open file under it will do: the recipe may
 * have gone further down, but no file elsewhere is the one meant.
 * Return: a new path the caller frees; no file need be there.
 */
static char *e_err_row_path(ECNT *cn, int n)
{
 char *name = err_li[n].file, *path, *found;

 if (err_li[n].chosen)
  return(WpeStrdup(err_li[n].chosen));
 if (name[0] == DIRC)
  return(WpeStrdup(name));
 path = err_li[n].dir ? e_mkfilename(err_li[n].dir, name) : WpeStrdup(name);
 if (e_p_file_exists(path) || e_err_window_at(cn, path))
  return(path);
 if (err_li[n].told)
  found = e_err_only_window_ending(cn, name, err_li[n].dir);
 else if (!(found = e_err_locate_file(cn, name)))
  found = e_err_only_window_ending(cn, name, NULL);
 if (!found)
  return(path);
 FREE(path);
 return(found);
}

/**
 * e_err_go_to_file - Put the window of row @n's file on top, opening it.
 * @cn: the desktop; @n: a row of the list.
 *
 * Only that file will do: a window of the same name from another folder is
 * left alone, and a file that is not there is said to be missing.
 * Return: 0 when it is on top, 1 when it is missing, WPE_ESC when it could
 * not be opened.
 */
static int e_err_go_to_file(ECNT *cn, int n)
{
 char *path = e_err_row_path(cn, n);
 int i, ret = 0;

 for (i = cn->mxedt; i > 0; i--)
  if (e_build_window_holds(cn->f[i], path))
   break;
 if (i > 0 && i < cn->mxedt)
  e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 else if (i <= 0 && !e_p_file_exists(path))
  ret = e_err_say_missing(cn->f[cn->mxedt], err_li[n].file);
 else if (i <= 0 && e_edit(cn, path))
  ret = WPE_ESC;
 FREE(path);
 if (!ret && err_li[n].others)
  e_status_say(cn->f[cn->mxedt], E_ERR_OTHERS_SAY);
 return(ret);
}

/* show source-position of error number "n" from actual errorlist */
int e_show_error(int n, FENSTER *f)
{
 ECNT *cn = f->ed;
 BUFFER *b;
 int i, ret;

 if (!err_li || n >= err_num || n < 0)
  return(1);
 err_walked = 1;
 e_err_show_row_in_messages(cn, n);
 if ((ret = e_err_go_to_file(cn, n)) != 0)
  return(ret);
 b = e_window_text(cn->f[cn->mxedt]);
 /* a line past the end of the file lands on its last row: the owner clamps */
 e_buffer_cursor_set(b, e_buffer_row_of_line(b, err_li[n].line), 0);
 if (!err_li[n].srch)
 {
  /* the compiler's column is a screen column or a byte, by the compiler:
     the owner walks tabs, control and wide characters, or snaps the byte,
     and lands on the character that has it */
  e_err_land_on_column(b, n);
 }
 else
 {
  i = wpe_row_find(b, b->b.y, err_li[n].srch+1);
  if (i < 0)
   i = 0;
  if (err_li[n].srch[0] == 'B')
  {
   for (i--; i >= 0 && isspace(wpe_row_byte(b, b->b.y, i)); i--);
   if (i < 0 && b->b.y > 0)
   {
    e_buffer_cursor_set(b, b->b.y - 1, 0);
    i = wpe_row_len(b, b->b.y)+1;
   }
   else
    i++;
  }
/*      else if(err_li[n].x < -1) i++;    */
  e_buffer_cursor_set(b, b->b.y, i + err_li[n].x);
 }
 e_schirm(cn->f[cn->mxedt], 1);
 e_cursor(cn->f[cn->mxedt], 1);
 return(0);
}

int e_pure_bin(char *str, int ch)
{
 int i;

 for (i = 0; isspace(str[i]); i++)
  ;
 for (; str[i] && str[i] != ch; i++)
  ;
 for(; i >= 0 && str[i] != DIRC; i--)
  ;
 return(i+1);
}

/* How gcc and clang print the chain of includes that leads to an error in a
   header: "In file included from a.c:2:", then "                 from b.c:7,"
   for each further level.  Such a row names a place but is not an error. */
#define E_P_INCLUDED_FROM "In file included from "
#define E_P_INCLUDED_MORE "from "
/* How they print a note that belongs to the error above it. */
#define E_P_NOTE_TAG ": note:"

/**
 * e_p_is_context_row - Is this row part of an include chain?
 * @row: a Messages row.
 *
 * The walk with Alt-T and Alt-V stops on errors and warnings only; the
 * chain that leads to an error in a header belongs to that error, so Enter
 * on any of its rows goes to the error after it.
 */
static int e_p_is_context_row(const char *row)
{
 const char *p = row;

 if (!strncmp(row, E_P_INCLUDED_FROM, strlen(E_P_INCLUDED_FROM)))
  return(1);
 if (*p != ' ')
  return(0);
 while (*p == ' ')
  p++;
 return(!strncmp(p, E_P_INCLUDED_MORE, strlen(E_P_INCLUDED_MORE)));
}

/**
 * e_p_is_note_row - Is this row a note on the error above it?
 * @row: a Messages row.
 *
 * gcc repeats the error's own place in its notes ("each undeclared
 * identifier is reported only once"); as a stop of its own it would make
 * Alt-T stay on the same line, and it is not an error to count.
 */
static int e_p_is_note_row(const char *row)
{
 return(strstr(row, E_P_NOTE_TAG) != NULL);
}

/**
 * e_p_attach_context - Give the include chain before a new row to that row.
 * @k_before: the list's size before the row was read; @k: after.
 * @ctx_y: the first Messages row of a pending include chain, or -1; reset
 * once it is attached.
 */
static void e_p_attach_context(int k_before, int k, int *ctx_y)
{
 if (k <= k_before || *ctx_y < 0)
  return;
 err_li[k_before].y = *ctx_y;
 *ctx_y = -1;
}

/* What one run of e_make_error_list over Messages holds: the compiler's
   message pattern, the rows of Messages as the pattern reads them, and the
   room for the entries one message makes.  pat and walk are NULL when the
   pattern cannot be read, and the run then matches no rows. */
#define E_P_PATTERN_NAME_SIZE 128
struct e_p_run
{
 char name[E_P_PATTERN_NAME_SIZE];   /* what the build calls the pattern */
 WpeErrPat *pat;
 WpeErrWalk *walk;
 WpeErrRow *rows;
 WpeErrHit *hits;
};

static void e_p_run_begin(BUFFER *b, struct e_p_run *run);
static void e_p_run_end(struct e_p_run *run);
static void e_p_say_costly_row(const struct e_p_run *run);
static int e_p_match_message(BUFFER *b, struct e_p_run *run, int *ii, int *kk,
  int ret);

/**
 * e_p_row_starts_with - Does @row start, after a directory, with @word
 * and a colon?
 * @row: a Messages row; @word: a program name such as "ld" or "a68g".
 */
static int e_p_row_starts_with(const char *row, const char *word)
{
 size_t n = strlen(word);
 int at = e_pure_bin((char *)row, ':');

 if (!n)
  return(0);
 return(!strncmp(row + at, word, n) && row[at + n] == ':');
}

/**
 * e_p_unmatched_row_verdict - What a row the compiler's pattern did not
 * take says about the build.
 * @row: the Messages row.
 *
 * A row that starts with the compiler's own name ("a68g: error: ...",
 * "gcc: error: ...") is the compiler talking: the build failed and the
 * rows the pattern did make are still walked, starting with the first.
 * A row from the assembler or the linker names no source line, so the
 * build failed with nothing to jump to.
 * Make also speaks when all is well ("make: Nothing to be done for 'all'."),
 * in the user's language; whether it failed is told by its exit status.
 * Return: 0 for an ordinary row, E_LIST_COMPILER_FAILED or E_LIST_NO_JUMP.
 */
static int e_p_unmatched_row_verdict(const char *row)
{
 int ip = e_pure_bin(e_s_prog.compiler, ' ');
 char *name = WpeStrdup(e_s_prog.compiler + ip);
 int verdict = 0;

 name[strcspn(name, " \t")] = '\0';
 if (e_p_row_starts_with(row, name))
  verdict = strcmp(name, E_MAKE_PROGRAM) ? E_LIST_COMPILER_FAILED : 0;
 else if (e_p_row_starts_with(row, "ld") || e_p_row_starts_with(row, "as"))
  verdict = E_LIST_NO_JUMP;
 FREE(name);
 return(verdict);
}

/**
 * e_p_makefile_mark - Find where make names the makefile in a row.
 * @b: the Messages buffer; @y: the row.
 *
 * Make reports a failed recipe as "make: *** [Makefile:2: all] Error 1", and
 * the line number the user can jump to follows "Makefile:".  Return: the
 * column of the mark, -1 when the row has none.
 */
static int e_p_makefile_mark(BUFFER *b, int y)
{
 int col = wpe_row_find(b, y, "makefile:");

 if (col == WPE_ROW_NONE)
  col = wpe_row_find(b, y, "Makefile:");
 return col;
}

/**
 * e_p_scan_messages - Turn the rows of Messages into entries of the error list.
 * @f: the window; @b: the Messages buffer; @run: the pattern run.
 *
 * Make's and the linker's own rows are read here; every other row goes to the
 * compiler's pattern.  Rows above @first are not read.
 * Return: -1 when the build failed at a place the user can jump to, -2 when
 * it failed with nothing to jump to, E_LIST_COMPILER_FAILED when the compiler
 * itself said so, 0 for a build that passed.
 */
static int e_p_scan_messages(FENSTER *f, BUFFER *b, struct e_p_run *run,
                             int first)
{
 int i, j, k = 0, ret = 0, ctx_y = -1;
 int mark;
 int summary = E_ERR_SUMMARY_UNASKED;

 for (i = first; i < b->mxlines; i++)
 {
  if (!strncmp(wpe_row_text(b, i, 0), "Error at Command:", 17))
   return(!ret ? -2 : ret);
  if (e_p_is_context_row(wpe_row_text(b, i, 0)))
  {
   if (ctx_y < 0)
    ctx_y = i;
   continue;
  }
  if (e_p_is_note_row(wpe_row_text(b, i, 0)))
   continue;
  if ((!strncmp(wpe_row_text(b, i, 0), "ld", 2) &&
    (wpe_row_byte(b, i, 2) == ' '  || wpe_row_byte(b, i, 2) == ':')) ||
    !strncmp(wpe_row_text(b, i, 0), "collect:", 8))
   ret = -2;
  else if (!strncmp(wpe_row_text(b, i, 0), "makefile:", 9) ||
    !strncmp(wpe_row_text(b, i, 0), "Makefile:", 9))
  {
   err_li[k].file = MALLOC(9);
   for (j = 0; j < 8; j++)
    err_li[k].file[j] = wpe_row_byte(b, i, j);
   err_li[k].file[8] = '\0';
   err_li[k].line = atoi(wpe_row_text(b, i, 9));
   err_li[k].y = err_li[k].row = i;
   err_li[k].kind = E_ROW_MAKE;
   err_li[k].x = 0;
   err_li[k].srch = NULL;
   err_li[k].text = MALLOC(strlen(wpe_row_text(b, i, 0)) + 1);
   strcpy(err_li[k].text, wpe_row_text(b, i, 0));
   err_li[k].text[wpe_row_len(b, i)] = '\0';
   k++;
   err_num++;
   ret = -1;
   continue;
  }
  /* make's own line about a failed recipe, "make: *** [Makefile:2: all]
     Error 1": the makefile's line follows "Makefile:".  An offset written
     for an older format read 0 here, and the row then fell through to the
     compiler's pattern and was counted as an error of the user's code. */
  else if (!strncmp(wpe_row_text(b, i, 0), "make", 4) &&
    (mark = e_p_makefile_mark(b, i)) >= 0 &&
    (err_li[k].line = atoi(wpe_row_text(b, i, mark + 9))) > 0 )
  {
   err_li[k].file = MALLOC(9);
   wpe_row_copy(b, i, mark, err_li[k].file, 8);
   err_li[k].file[8] = '\0';
   err_li[k].y = err_li[k].row = i;
   err_li[k].kind = E_ROW_MAKE;
   err_li[k].x = 0;
   err_li[k].srch = NULL;
   err_li[k].text = MALLOC(strlen(wpe_row_text(b, i, 0)) + 1);
   strcpy(err_li[k].text, wpe_row_text(b, i, 0));
   err_li[k].text[wpe_row_len(b, i)] = '\0';
   k++;
   err_num++;
   continue;
  }
  else
  {
   int k_before = k;

   ret = e_p_match_message(b, run, &i, &k, ret);
   e_err_set_units(b, k_before, k, &summary);
   e_p_attach_context(k_before, k, &ctx_y);
   if (!ret && k == k_before)
    ret = e_p_unmatched_row_verdict(wpe_row_text(b, i, 0));
  }
 }
 if (!(f->ed->edopt & (ED_ERRORS_STOP_AT | ED_MESSAGES_STOP_AT)) &&
   ret == -1)
  ret = 0;
 return(ret);
}

/** e_err_list_free - Give the error list back and leave it empty. */
static void e_err_list_free(void)
{
 int i;

 if (!err_li)
  return;
 for (i = 0; i < err_num; i++)
 {
  if(err_li[i].file) FREE(err_li[i].file);
  if(err_li[i].text) FREE(err_li[i].text);
  if(err_li[i].srch) FREE(err_li[i].srch);
  if(err_li[i].dir) FREE(err_li[i].dir);
  if(err_li[i].chosen) FREE(err_li[i].chosen);
 }
 FREE(err_li);
 err_li = NULL;
}

/* What GNU make prints around the rows of a make it ran in another folder:
   "make[1]: Entering directory '/path'", in the user's language: "make[1]: se
   entra en el directorio '/path'", "make[1]: Verzeichnis ... wird betreten".
   The words that enter and leave differ, the folder is the same. */
#define E_MAKE_NAME "make"
#define E_GMAKE_NAME "gmake"
#define E_MAKE_ENTERS ": Entering directory "
#define E_MAKE_DEPTH_MAX 32

/* The marks the languages' catalogues close the folder's name with. */
static const char *const e_make_closing[] = {
 "'", "\"",
 "\xc2\xbb",                                  /* angle quote                 */
 "\xe2\x80\x9c", "\xe2\x80\x9d",              /* double quotes               */
 "\xe3\x80\x8d",                              /* corner bracket              */
};

/** e_err_make_said - What follows "make[N]:" at the start of @row, or NULL. */
static const char *e_err_make_said(const char *row)
{
 if (!strncmp(row, E_MAKE_NAME, strlen(E_MAKE_NAME)))
  row += strlen(E_MAKE_NAME);
 else if (!strncmp(row, E_GMAKE_NAME, strlen(E_GMAKE_NAME)))
  row += strlen(E_GMAKE_NAME);
 else
  return(NULL);
 if (*row == '[')
  row += strspn(row + 1, "0123456789") + 1;
 if (*row == ']')
  row++;
 row += strspn(row, " \xc2\xa0");             /* French: a space, then ':'   */
 return(*row == ':' ? row + 1 : NULL);
}

/** e_err_blank_before - The bytes of the space that ends @from up to @n, or 0. */
static size_t e_err_blank_before(const char *from, size_t n)
{
 if (n > 0 && from[n - 1] == ' ')
  return(1);
 if (n > 1 && !strncmp(from + n - 2, "\xc2\xa0", 2))
  return(2);
 if (n > 2 && !strncmp(from + n - 3, "\xe2\x80\xaf", 3))
  return(3);
 return(0);
}

/**
 * e_err_make_folder - The folder a row of make names.
 * @row: a Messages row.
 *
 * From its first slash to the last closing quote, when that is a folder.
 * Return: a new path the caller frees, or NULL when the row names none.
 */
static char *e_err_make_folder(const char *row)
{
 const char *said = e_err_make_said(row), *from, *at, *to;
 char *folder;
 WpeSeen there;
 size_t i, n;

 if (!said || !(from = strchr(said, DIRC)) || !(folder = MALLOC(strlen(from) + 1)))
  return(NULL);
 for (i = 0; i < sizeof e_make_closing / sizeof *e_make_closing; i++)
 {
  for (to = NULL, at = from; (at = strstr(at, e_make_closing[i])) != NULL; at++)
   to = at;
  if (!to)
   continue;
  for (n = (size_t)(to - from); e_err_blank_before(from, n); )
   n -= e_err_blank_before(from, n);
  memcpy(folder, from, n);
  folder[n] = '\0';
  if (!wpe_seen_look_name(folder, 1, &there) && S_ISDIR(wpe_seen_kind(&there)))
  {
   wpe_ui_trace("make folder %s", folder);
   return(folder);
  }
 }
 FREE(folder);
 return(NULL);
}

/* Blanks and the marks a catalogue opens a quoted name with. */
static const char *const e_make_opening[] = {
 " ", "\xc2\xa0", "\xe2\x80\xaf", "'", "\"", "`",
 "\xc2\xab", "\xc2\xbb",                      /* angle quotes                */
 "\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x9e",
 "\xe3\x80\x8c",                              /* corner bracket              */
};

/**
 * e_err_make_opens_with_folder - Is the folder the first thing @row says?
 *
 * So does "'/x' is up to date." in every language, which enters and leaves
 * nothing; the lines that do say words before the folder.
 */
static int e_err_make_opens_with_folder(const char *row)
{
 const char *at = e_err_make_said(row);
 size_t i = 0, n = sizeof e_make_opening / sizeof *e_make_opening;

 while (at && i < n)
  if (!strncmp(at, e_make_opening[i], strlen(e_make_opening[i])))
  {
   at += strlen(e_make_opening[i]);
   i = 0;
  }
  else
   i++;
 return(at && *at == DIRC);
}

/* A row of make's that names a folder. */
typedef struct
{
 int row;
 char *folder, *said;    /* the folder, and the whole line               */
 size_t speaker;         /* its "make[N]": the same text up to the ':'   */
} E_MakeRow;

/** e_err_make_rows - The rows of @b from @first on that name a folder, each read once. */
static int e_err_make_rows(BUFFER *b, int first, E_MakeRow *rows)
{
 int row, n = 0;

 for (row = first; row < b->mxlines; row++)
 {
  int len = wpe_row_len(b, row);
  char *text = MALLOC(len + 1);
  char *folder;

  if (text)
   text[wpe_row_copy(b, row, 0, text, len)] = '\0';
  folder = text ? e_err_make_folder(text) : NULL;
  if (folder && !e_err_make_opens_with_folder(text))
  {
   rows[n].row = row;
   rows[n].folder = folder;
   rows[n].said = text;
   rows[n].speaker = strcspn(text, ":");
   n++;
   continue;
  }
  if (folder)
   FREE(folder);
  if (text)
   FREE(text);
 }
 return(n);
}

/**
 * e_err_answers - Does @b say about @a's folder, as the same make, something
 * else than @a did?  A make run by itself in its own folder (automake's all
 * and all-am) speaks of the same folder at another level.  A line that says
 * in English that it enters never leaves.
 */
static int e_err_answers(const E_MakeRow *a, const E_MakeRow *b)
{
 return(a->speaker == b->speaker && !strncmp(a->said, b->said, a->speaker) &&
        !strcmp(a->folder, b->folder) && strcmp(a->said, b->said) &&
        !strstr(b->said, E_MAKE_ENTERS));
}

/** e_err_left_later - Does a row after @rows[@at] leave its folder? */
static int e_err_left_later(const E_MakeRow *rows, int n, int at)
{
 int i = at + 1;

 while (i < n && !e_err_answers(&rows[at], &rows[i]))
  i++;
 return(i < n);
}

/**
 * e_err_follow_make - Take the folder @rows[@at] names into or out of @in.
 *
 * Under make -j the lines of two makes cross, so the one left need not be the
 * last one entered.  A line that only names a folder ("'/x' is up to date.")
 * is never answered and enters nothing.
 * Return: the new depth.
 */
static int e_err_follow_make(const E_MakeRow *rows, int n, int at,
  const E_MakeRow **in, int depth)
{
 int i = depth - 1;

 while (i >= 0 && !e_err_answers(in[i], &rows[at]))
  i--;
 if (i >= 0)
 {
  memmove(in + i, in + i + 1, sizeof *in * (size_t)(depth - i - 1));
  return(depth - 1);
 }
 if (depth < E_MAKE_DEPTH_MAX &&
     (strstr(rows[at].said, E_MAKE_ENTERS) || e_err_left_later(rows, n, at)))
  in[depth++] = &rows[at];
 return(depth);
}

/**
 * e_err_line_after - The line of Messages that follows the one @row is in, the
 * rows a long one was wrapped into put together again.
 * Return: a new string the caller frees, or NULL when there is none.
 */
static char *e_err_line_after(BUFFER *b, int row)
{
 int first = wpe_line_last_row(b, row) + 1, last, y;
 size_t len = 0, at = 0;
 char *line;

 if (first >= b->mxlines)
  return(NULL);
 last = wpe_line_last_row(b, first);
 for (y = first; y <= last; y++)
  len += (size_t)wpe_row_len(b, y);
 if (!(line = MALLOC(len + 1)))
  return(NULL);
 for (y = first; y <= last; y++)
  at += (size_t)wpe_row_copy(b, y, 0, line + at, wpe_row_len(b, y));
 line[at] = '\0';
 return(line);
}

/**
 * e_err_quoted_line - The source line the compiler printed under row @k's
 * message ("  12 | text"), or NULL.
 * Return: a new string the caller frees.
 */
static char *e_err_quoted_line(BUFFER *b, int k)
{
 char *line = e_err_line_after(b, err_li[k].row);
 const char *p = line;

 if (!line)
  return(NULL);
 p += strspn(p, " ");
 if (isdigit((unsigned char)*p) && atoi(p) == err_li[k].line)
 {
  p += strspn(p, "0123456789 ");
  if (*p == '|')
  {
   memmove(line, p + 1, strlen(p + 1) + 1);
   return(line);
  }
 }
 FREE(line);
 return(NULL);
}

/**
 * e_err_rest_is - Is the rest of @fp's line the text @quoted, blanks apart?
 */
static int e_err_rest_is(FILE *fp, const char *quoted)
{
 int byte;

 for (;;)
 {
  do
   byte = getc(fp);
  while (byte != EOF && byte != '\n' && isspace(byte));
  while (isspace((unsigned char)*quoted))
   quoted++;
  if (byte == EOF || byte == '\n')
   return(!*quoted);
  if (byte != (unsigned char)*quoted++)
   return(0);
 }
}

/** e_err_line_is - Is line @line of the file @path the text @quoted? */
static int e_err_line_is(const char *path, int line, const char *quoted)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN("source");
 WpeReadOutcome o;
 FILE *fp = wpe_read_stream_open(path, &ask, &o);
 int at = 1, c = 0, same;

 if (!fp)
  return(0);
 while (at < line && (c = getc(fp)) != EOF)
  if (c == '\n')
   at++;
 same = at == line && c != EOF && e_err_rest_is(fp, quoted);
 fclose(fp);
 return(same);
}

/** e_err_file_among - Does one of the @n paths @seen name the file @path does? */
static int e_err_file_among(char **seen, int n, const char *path)
{
 int i;

 for (i = 0; i < n; i++)
  if (!strcmp(seen[i], path) || wpe_seen_names_same_now(seen[i], path))
   return(1);
 return(0);
}

/**
 * e_err_only_one_is_meant - Does row @k mean the one project file its name
 * fits, and not the file the name gives from the build folder?
 * @quoted: the line the compiler quoted, or NULL; @have: whether the project's
 * file holds it.
 *
 * No when the compiler quoted a line the project's file does not hold.  Else
 * yes when the build folder has no such file, or has one without the quoted
 * line while the project's holds it.
 */
static int e_err_only_one_is_meant(int k, const char *quoted, int have)
{
 char *usual = e_mkfilename(err_li[k].dir, err_li[k].file);
 int meant;

 if (!usual)
  return(0);
 meant = (!quoted || have) &&
         (!e_p_file_exists(usual) ||
          (quoted && !e_err_line_is(usual, err_li[k].line, quoted)));
 FREE(usual);
 return(meant);
}

/**
 * e_err_choose_in_project - Among the project's files that row @k's name can
 * mean, take the one with the line the compiler quoted.
 * @files: the project's files; @folder: the folder they are named from.
 *
 * For a row whose folder the build did not tell.  A file listed twice, or
 * under two names, is one file.  When none or several have the line, the row
 * keeps its usual reading and is marked as one of several.  The rows of this
 * editor's own build name the files as it gave them, and are left as they are.
 */
static void e_err_choose_in_project(BUFFER *b, int k, const struct dirfile *files,
  char *folder)
{
 const char *name = err_li[k].file;
 char *quoted, **seen, *only = NULL;
 int i, fit = 0, have = 0;
 size_t len;

 if (name[0] == DIRC || e_p_compiled_source ||
     !(seen = MALLOC(sizeof *seen * (files->anz + 1))))
  return;
 while (!strncmp(name, "./", 2) || !strncmp(name, "../", 3))
  name = strchr(name, DIRC) + 1;
 len = strlen(name);
 quoted = e_err_quoted_line(b, k);
 for (i = 0; i < files->anz; i++)
 {
  char *path = files->name[i][0] == DIRC ? WpeStrdup(files->name[i])
                                        : e_mkfilename(folder, files->name[i]);
  size_t n = path ? strlen(path) : 0;

  if (n > len && path[n - len - 1] == DIRC && !strcmp(path + n - len, name) &&
      !e_err_file_among(seen, fit, path))
  {
   seen[fit++] = path;
   if (quoted && e_err_line_is(path, err_li[k].line, quoted))
   {
    only = path;
    have++;
   }
  }
  else if (path)
   FREE(path);
 }
 if (fit > 1 && have == 1)
  err_li[k].chosen = WpeStrdup(only);
 else if (fit == 1 && e_err_only_one_is_meant(k, quoted, have))
  err_li[k].chosen = WpeStrdup(seen[0]);
 else
  err_li[k].others = fit > 1;
 while (fit--)
  FREE(seen[fit]);
 FREE(seen);
 if (quoted)
  FREE(quoted);
}

extern int p_v_n;                               /* the project's variables */
struct dirfile *e_p_get_var(char *string);

/** e_err_project_files - The open project's files, or NULL; freedf frees them. */
static struct dirfile *e_err_project_files(FENSTER *f)
{
 WpeReadOutcome why;

 if (!e_project_is_open() || (!p_v_n && e_read_var(f, &why) != 0))
  return(NULL);
 return(e_p_get_var("FILES"));
}

/**
 * e_err_told_folder - The folder make says it is in, or NULL when it says nothing that was not known.
 * @in/@depth: the makes entered so far; @here: the folder the build ran in.
 *
 * What the user gets: the make the editor itself ran, asked for its folders, names the build's own.  A make it
 * runs in sub/ may keep quiet all the same (--no-print-directory), so an error is then looked for among the
 * project's files, as after a build that names no folder at all.
 */
static const char *e_err_told_folder(const E_MakeRow *const *in, int depth, const char *here)
{
 const E_MakeRow *last = depth > 0 ? in[depth - 1] : NULL;

 if (!last || (!memchr(last->said, '[', last->speaker) && !strcmp(last->folder, here)))
  return(NULL);
 return(last->folder);
}

/**
 * e_err_note_folders - Say for every row of the list where its names are from.
 * @f: the Messages window; @b: its text, which the list was read from; the
 * list is in its row order; @first: the first row the list was read from.  A
 * make that began above it, in another build, encloses none of its rows.
 *
 * What the user gets: an error of a make run in sub/ opens the file in sub/,
 * also when the jump is taken later from another folder.  A row make did not
 * enclose is named from the folder the editor is in as the list is read,
 * which is the one the build ran in.
 */
static void e_err_note_folders(FENSTER *f, BUFFER *b, int first)
{
 char here[WPE_PATH_SIZE], *project;
 const char *told;
 const E_MakeRow *in[E_MAKE_DEPTH_MAX];
 E_MakeRow *rows;
 struct dirfile *files;
 int row, n, at = 0, k = 0, depth = 0;

 if (!getcwd(here, sizeof here) || !(rows = MALLOC(sizeof *rows * (b->mxlines + 1))))
  return;
 files = e_err_project_files(f);
 project = files ? e_prj_dir() : NULL;
 n = e_err_make_rows(b, first, rows);
 for (row = first; row < b->mxlines && k < err_num; row++)
 {
  if (at < n && rows[at].row == row)
   depth = e_err_follow_make(rows, n, at++, in, depth);
  told = e_err_told_folder(in, depth, here);
  for (; k < err_num && err_li[k].row <= row; k++)
  {
   err_li[k].dir = WpeStrdup(told ? told : here);
   err_li[k].told = told != NULL;
   if (!told && project)
    e_err_choose_in_project(b, k, files, project);
  }
 }
 if (project)
  FREE(project);
 if (files)
  freedf(files);
 while (n--)
 {
  FREE(rows[n].folder);
  FREE(rows[n].said);
 }
 FREE(rows);
}

/**
 * e_make_error_list - Read all of Messages into the list Alt-T steps through.
 * @f: the Messages window.
 * Return: the verdict of e_p_scan_messages.
 */
int e_make_error_list(FENSTER *f)
{
 return(e_make_error_list_from(f, 0));
}

/**
 * e_make_error_list_from - As e_make_error_list, from one row on, so a build
 * counts and jumps to its own rows only.
 * @f: the Messages window; @first: the first row to read.
 * Return: the verdict of e_p_scan_messages.
 */
static int e_make_error_list_from(FENSTER *f, int first)
{
 /* The list is read from the window the caller handed over, which is the
    pane the build wrote into, and not from whatever is on top: a build that
    ends while the user is in another window used to parse that window's text
    as the compiler's output. */
 BUFFER *b = e_window_text(f);
 struct e_p_run run;
 int ret;

 if (first < 0)
  first = 0;
 e_err_list_free();
 err_li = MALLOC(sizeof(struct ERR_LI) * b->mxlines);
 memset(err_li, 0, sizeof(struct ERR_LI) * b->mxlines);
 err_num = 0;
 err_walked = 0;
 g_build_pattern_say[0] = '\0';
 e_p_run_begin(b, &run);
 ret = e_p_scan_messages(f, b, &run, first);
 e_p_say_costly_row(&run);
 e_p_run_end(&run);
 e_err_note_folders(f, b, first);
 return(ret);
}

/* e_set_error_list - replace the Next/Prev-Error list with explicit locations.
 *
 * Lets a tool other than the compiler feed the Alt-T / Alt-V navigation: the
 * AI changeset review writes one line per changed hunk into Messages and then
 * registers each (file, line) here, so the user steps change-to-change with
 * the same keys used to step compile-error-to-error.  ys[i] is the Messages
 * line each entry points back to (0 if unknown). */
int e_set_error_list(int n, char **files, int *lines, int *ys, char **texts)
{
 int i;
 e_err_list_free();
 err_num = 0;
 err_no = 0;
 err_walked = 0;
 if (n <= 0) return(0);
 err_li = MALLOC(sizeof(struct ERR_LI) * n);
 if (!err_li) return(-1);
 for (i = 0; i < n; i++)
 {
  err_li[i].file = WpeStrdup(files[i] ? files[i] : "");
  err_li[i].text = WpeStrdup(texts && texts[i] ? texts[i] : "");
  err_li[i].srch = NULL;
  err_li[i].dir = NULL;
  err_li[i].chosen = NULL;
  err_li[i].others = 0;
  err_li[i].told = 0;
  err_li[i].x = 0;
  err_li[i].y = ys ? ys[i] : 0;
  err_li[i].row = err_li[i].y;
  err_li[i].kind = E_ROW_ERROR;
  err_li[i].line = lines ? lines[i] : 1;
 }
 err_num = n;
 return(0);
}

/**
 * e_err_row_in_window - Does row @n of the error list name the file in @f?
 * @n: a row of the list; @f: a window.
 *
 * The same rule e_show_error applies when it opens a row.  Lets Alt-T and
 * Alt-V step within the file the user is in before moving to the next file's
 * rows.
 *
 * Return: 1 when the row belongs to the window's file, else 0.
 */
static int e_err_row_in_window(int n, FENSTER *f)
{
 char *path = e_err_row_path(f->ed, n);
 int same = e_build_window_holds(f, path);

 FREE(path);
 return(same);
}

/**
 * e_err_list_names_window - Does any row of the list name @f's file?
 * @f: a window.
 */
static int e_err_list_names_window(FENSTER *f)
{
 int i;

 for (i = 0; i < err_num; i++)
  if (e_err_row_in_window(i, f))
   return(1);
 return(0);
}

/**
 * e_err_walk_restarts - Does Alt-T or Alt-V start the walk again from an
 * end of the list?
 * @f: the window the user is in.
 *
 * On a list nothing has been shown from yet, and from a window the list
 * does not name, the walk starts at the first row (Alt-T) or the last
 * (Alt-V).
 */
static int e_err_walk_restarts(FENSTER *f)
{
 if (!err_walked)
  return(1);
 if (err_no < 0 || err_no >= err_num)
  return(1);
 return(!e_err_list_names_window(f));
}

/* What the status row says for Alt-T or Alt-V with no list to walk. */
#define E_ERR_NOTHING_TO_WALK "no messages to walk"

/**
 * e_err_say_nothing_to_walk - Alt-T or Alt-V before any build, or after
 * one that left no row.
 * @f: the window the user is in.
 *
 * The status row says there is nothing to walk; the keys used to repaint
 * the hint row and nothing else, which read as a key that did not work.
 * Return: 0.
 */
static int e_err_say_nothing_to_walk(FENSTER *f)
{
 e_status_say(f, E_ERR_NOTHING_TO_WALK);
 return(0);
}

/**
 * e_previous_error - Alt-V: the row before the last one shown, in the
 * order the compiler printed them.
 * @f: the window the user is in.
 *
 * The walk goes through the list as it stands in Messages, crossing from
 * file to file: compiler errors, the agent's changeset or a Multi-file edit
 * are visited whole, wrapping at the ends, whatever the line numbers.
 */
int e_previous_error(FENSTER *f)
{
 if (err_num <= 0)
  return(e_err_say_nothing_to_walk(f));
 if (e_err_walk_restarts(f))
  return(e_show_error(err_no = err_num - 1, f));
 return(e_show_error(err_no = (err_no + err_num - 1) % err_num, f));
}

/**
 * e_next_error - Alt-T: the row after the last one shown, in the order the
 * compiler printed them.
 * @f: the window the user is in.
 *
 * A row in another file that the compiler printed between two rows of
 * this one is visited in its turn, never skipped.
 */
int e_next_error(FENSTER *f)
{
 if (err_num <= 0)
  return(e_err_say_nothing_to_walk(f));
 if (e_err_walk_restarts(f))
  return(e_show_error(err_no = 0, f));
 return(e_show_error(err_no = (err_no + 1) % err_num, f));
}

/**
 * e_cur_error - Enter or a double click in Messages: go to the place row @y
 * names.
 * @y: the row of Messages; @f: the window the user is in.
 *
 * A message that goes on over several rows jumps from each of them, and a
 * row that stands for several places goes to the first.
 */
int e_cur_error(int y, FENSTER *f)
{
 int i;

 if(err_num)
 {
  for(i = 1; i < err_num && err_li[i].y <= y; i++);
  while (i > 1 && err_li[i-2].y == err_li[i-1].y)
   i--;
  return(e_show_error(err_no = i - 1, f));
 }
 e_pr_uul(f->fb);
 return(0);
}

int e_d_car_ret(FENSTER *f)
{
 if (e_window_pane(f) == WPE_PANE_MESSAGES)
  return(e_cur_error(e_window_text(f->ed->f[f->ed->mxedt])->b.y, f));
#ifdef DEBUGGER
 if (e_window_pane(f) == WPE_PANE_WATCHES)
  return(e_edit_watches(f));
 if (e_window_pane(f) == WPE_PANE_STACK)
  return(e_make_stack(f));
#endif
 return(0);
}

/**
 * e_d_pane_takes_key - Give Enter and Del to the Messages, Watches or Stack
 * pane the user is looking at, even though that pane's text is read-only.
 * @f: the window that received the key; @c: Enter or a delete-character key.
 *
 * Ownership comes from the pane, not from the job's result: Enter on an empty
 * Messages pane is still handled and stays silent.
 * Return: 1 when this pane owns the key.
 */
int e_d_pane_takes_key(FENSTER *f, int c)
{
 int owns_enter = e_window_pane(f) == WPE_PANE_MESSAGES;

#ifdef DEBUGGER
 owns_enter = owns_enter || e_window_pane(f) == WPE_PANE_WATCHES ||
   e_window_pane(f) == WPE_PANE_STACK;
#endif
 if (c == WPE_CR && owns_enter)
 {
  e_d_car_ret(f);
  return(1);
 }
#ifdef DEBUGGER
 if (c != WPE_CR && e_window_pane(f) == WPE_PANE_WATCHES)
 {
  e_d_is_watch(c, f);
  return(1);
 }
#endif
 return(0);
}

int e_arguments(FENSTER *f)
{
 const char *before = e_prog.arguments ? e_prog.arguments : "";
 char *typed = e_add_arguments_whole(before, "Arguments", f, 0, AltA, NULL);

 if (!typed)
  return(0);
 /* Only a value he changed is his, and not when it was so long that he saw a
    part of it: a run then asks about a folder's arguments, whole. */
 if (strcmp(typed, before) != 0 && strlen(before) <= E_ARG_FIELD_MAX)
  e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "Arguments", typed);
 if (e_prog.arguments)
  FREE(e_prog.arguments);
 e_prog.arguments = typed;
 return(0);
}

/* Algol 68 dialect-aware toolchain selection (defined further below). */
static void e_algol68_apply(struct e_s_prog *cp, int use_ga68);
int e_algol68_use_ga68(const char *filename);

int e_check_c_file(char *name)
{
 int i, j;
 const char *postfix;

 postfix = wpe_progname_extension(name);
 if (postfix[0])
 {
  for (i = 0; i < e_prog.num; i++)
   for (j = WpeExpArrayGetSize(e_prog.comp[i]->filepostfix); j; j--)
    if(!strcmp(e_prog.comp[i]->filepostfix[j - 1], postfix))
    {
     e_copy_prog(&e_s_prog, e_prog.comp[i]);
     /* Algol 68: drive the compiler that matches THIS file's dialect (a68g
        vs ga68), detected from its content -- the two are incompatible. */
     e_prog_switch_for_file(&e_s_prog, name);
     return(i+1);
    }
 }
 return(0);
}

#ifdef CHECKHEADER

/* 1 once a header's window could not be saved (the user said No at its
   question, or the write failed): e_check_header_refused reads and clears it. */
static int g_chk_header_refused;

/* 1 once a mount the look took for silent answered when it was asked anew. */
static int g_chk_header_answers;

/* What the looks at a project's headers read, while nothing else runs. */
static WpeHeadersKnown *g_prj_headers;

/**
 * e_check_header_refused - Was the save of a header's window refused since the last ask?
 * Return: 1 when it was (the build must not go on and the status row said why), else 0.
 */
int e_check_header_refused(void)
{
 int refused = g_chk_header_refused;

 g_chk_header_refused = 0;
 return(refused);
}

/**
 * e_chk_save_if_open - Save the window of an included file when it has edits.
 * @who: the desktop; @file: the header, as the look found it.
 *
 * A name with a folder is the window of that very file.  A name alone is any
 * window of that name: the compiler may find it beside the source that
 * includes it, which this scan does not follow.  All of them are saved, as
 * the look asks about a name once.
 * Return: 1 when it saved one, -1 when one was not saved (the user said No, or
 * the write failed), else 0.
 */
static int e_chk_save_if_open(void *who, const char *file)
{
 ECNT *cn = who;
 int i, saved = 0;
 int has_folder = strchr(file, DIRC) != NULL;

 for (i = cn->mxedt; i > 0; i--)
 {
  if (cn->f[i]->save && (has_folder ? e_build_window_holds(cn->f[i], file)
                                    : e_window_is_path(cn->f[i], file, 0)))
  {
   saved = 1;
   if (e_build_saved(cn->f[i]))
    continue;
   g_chk_header_refused = 1;
   return(-1);
  }
 }
 return(saved);
}

/** e_chk_say_silent - Say that the options file @file does not answer; nothing is built. */
static void e_chk_say_silent(void *who, const char *file)
{
 ECNT *cn = who;

 e_say_path_refused(cn->f[cn->mxedt], "options file", file, ETIMEDOUT);
 g_chk_header_refused = 1;
}

/**
 * e_chk_silent - As e_chk_say_silent, unless the folder answers by now.
 *
 * What the user gets: F9 right after the folder is back builds.
 */
static void e_chk_silent(void *who, const char *file)
{
 if (wpe_read_path_silent_asked(file))
  e_chk_say_silent(who, file);
 else
  g_chk_header_answers = 1;
}

/**
 * e_check_header - Save the edited headers @file includes, and say what they
 * then are.
 * @file: a source; @words/@n: the compile's command line, for the folders it
 * searches; @cn: the desktop; @states: receives a hash of each header's name,
 * inode, size and time.  The sources of a project share what was read, until
 * a step runs (e_prj_run).
 *
 * What the user gets: a header replaced by one with an older date, from a
 * backup or an archive, is compiled, as is one saved after the clock was set
 * back.  His No to the save of one counts for the whole look: nothing is
 * built after it, so no other include line asks again.  An options file
 * (@file) on a mount that does not answer is said and nothing is built: the
 * compiler would wait there and then compile without the edits.
 * Return: how many headers are there and cannot be read.
 */
int e_check_header(const char *file, char *const *words, int n, ECNT *cn,
                   unsigned long long *states)
{
 WpeHeadersAsk ask;
 unsigned long long before = *states;
 int unread;

 ask.words = words;
 ask.nwords = n;
 ask.save = e_chk_save_if_open;
 ask.silent = e_chk_silent;
 ask.who = cn;
 ask.known = e__project ? &g_prj_headers : NULL;
 ask.answered = 0;
 g_chk_header_answers = 0;
 unread = wpe_headers_look(file, &ask, states);
 if (!g_chk_header_answers)
  return(unread);
 wpe_headers_forget(&g_prj_headers);
 *states = before;
 ask.silent = e_chk_say_silent;      /* asked anew once */
 ask.answered = 1;
 return(wpe_headers_look(file, &ask, states));
}
#endif

int e_make_arg(char ***arg, char *str)
{
 int i, j;
 const char *p = str;     /* read in place: options, libraries and Run arguments
                             come from an xwperc and have no length limit */

 if (!(*arg))
  *arg = (char **) MALLOC(4*sizeof(char *));
 else
  *arg = (char **) REALLOC(*arg, 4*sizeof(char *));
 (*arg)[0] = MALLOC(strlen(e_s_prog.compiler) + 1);
 strcpy((*arg)[0], e_s_prog.compiler);
 if (!str)
 {
  (*arg)[1] = NULL;
  (*arg)[2] = NULL;
  return(2);
 }
 /* several blanks part two words as one does: an empty word is an option no
    compiler knows */
 for (j = 2, p += strspn(p, " "); *p != '\0'; j++)
 {
  i = (int)strcspn(p, " ");
  (*arg)[j] = MALLOC(i + 1);
  strncpy((*arg)[j], p, i);
  (*arg)[j][i] = '\0';
  *arg = (char **) REALLOC(*arg, (j + 3)*sizeof(char *));
  p += i;
  p += strspn(p, " ");
 }
 (*arg)[j] = NULL;
 return(j);
}

int e_add_arg(char ***arg, char *str, int n, int argc)
{
 int i;

 argc++;
 *arg = (char **) REALLOC(*arg, (argc+1)*sizeof(char *));
 for(i = argc; i > n; i--)
  (*arg)[i] = (*arg)[i-1];
 (*arg)[n] = MALLOC(strlen(str) + 1);
 strcpy((*arg)[n], str);
 return(argc);
}

/* e_cmd_in_path - True if executable CMD is found on $PATH (access X_OK).
   Used to enable a tool-specific default only when the user has it installed,
   e.g. prefer the ga68 compiler when present. */
static int e_cmd_in_path(const char *cmd)
{
 char found[WPE_PATH_SIZE];

 return wpe_path_search(cmd, found, sizeof found) == 0;
}

/* The default compilers of C and C++: the GNU name when it is on the PATH,
   else the system's own (cc and c++, which are all a FreeBSD or an OpenBSD
   has, and clang under the GNU names on a Mac).  Each is found once per
   session. */
#define E_CC_GNU      "gcc"
#define E_CC_SYSTEM   "cc"
#define E_CXX_GNU     "g++"
#define E_CXX_SYSTEM  "c++"
#define E_NO_CC_FMT   "no %s compiler found (looked for %s and %s)"
#define E_NO_CC_MAX   128

/**
 * e_default_compiler - The compiler a language gets when nobody named one.
 * @gnu, @system: the two names, in the order they are tried;
 * @cache: where the answer is kept for the session.
 *
 * What the user gets: a machine with only cc builds a C file without any
 * setting.  When neither is on the PATH the GNU name is kept, so the
 * Options dialog shows a name and the build says what was looked for.
 * Return: @gnu when it is on the PATH, else @system when that is, else @gnu.
 */
static const char *e_default_compiler(const char *gnu, const char *system,
                                      const char **cache)
{
 if (*cache)
  return(*cache);
 if (e_cmd_in_path(gnu))
  *cache = gnu;
 else if (e_cmd_in_path(system))
  *cache = system;
 else
  *cache = gnu;
 return(*cache);
}

/**
 * e_default_c_compiler - The default C compiler: gcc, else cc.
 */
const char *e_default_c_compiler(void)
{
 static const char *found;

 return(e_default_compiler(E_CC_GNU, E_CC_SYSTEM, &found));
}

/**
 * e_default_cxx_compiler - The default C++ compiler: g++, else c++.
 */
const char *e_default_cxx_compiler(void)
{
 static const char *found;

 return(e_default_compiler(E_CXX_GNU, E_CXX_SYSTEM, &found));
}

/* Python's name, and the newest "python3.N" looked for where only that is
   installed: NetBSD's packages give python3.14 and no python3. */
#define E_PYTHON             "python3"
#define E_PYTHON_MINOR_FMT   E_PYTHON ".%d"
#define E_PYTHON_MINOR_MAX   99
#define E_PYTHON_ROOM        16

/**
 * e_default_python - The Python that runs and debugs a script when nobody
 * named one, found once per session.
 *
 * What the user gets: Run and the debugger work on a machine whose Python
 * goes by its version's name only.  With none on the PATH the plain name is
 * kept, so the editor says that python3 is missing.
 * Return: "python3" when it is on the PATH, else the newest "python3.N"
 * there, else "python3".
 */
const char *e_default_python(void)
{
 static char versioned[E_PYTHON_ROOM];
 static const char *found;
 int minor;

 if (found)
  return(found);
 found = E_PYTHON;
 if (e_cmd_in_path(E_PYTHON))
  return(found);
 for (minor = E_PYTHON_MINOR_MAX; minor >= 0; minor--)
  if (WPE_FMT_WHOLE(versioned, E_PYTHON_MINOR_FMT, minor) == WPE_FMT_OK &&
      e_cmd_in_path(versioned))
  {
   found = versioned;
   break;
  }
 return(found);
}

/**
 * e_no_default_compiler - Say when a build step's program is a default
 * compiler that this machine does not have.
 * @f: the window; @program: the first word of the step's command line.
 *
 * What the user gets: "no C compiler found (looked for gcc and cc)" in a
 * box, instead of a shell's "not found" in Messages.  A compiler the user
 * or a project named is run as named; only the default's own name is
 * judged here.
 * Return: 1 when it was said and the step must not start, else 0.
 */
static int e_no_default_compiler(FENSTER *f, const char *program)
{
 char text[E_NO_CC_MAX];
 const char *language = NULL, *gnu = E_CC_GNU, *system = E_CC_SYSTEM;

 if (!program || strchr(program, DIRC))
  return(0);
 if (strcmp(program, e_default_c_compiler()) == 0 && !e_cmd_in_path(program))
  language = "C";
 else if (strcmp(program, e_default_cxx_compiler()) == 0 && !e_cmd_in_path(program))
 {
  language = "C++";
  gnu = E_CXX_GNU;
  system = E_CXX_SYSTEM;
 }
 if (!language)
  return(0);
 WPE_FMT_SHOWN(text, E_NO_CC_FMT, language, gnu, system);
 e_error(text, 0, f->fb);
 return(1);
}

/* ------------------------------------------------------------ Algol 68 ----
   Algol 68 has two live, source-INCOMPATIBLE compilers: ga68 (the GNU GCC
   front-end -> native binary, gdb) and a68g (Algol 68 Genie -> interpreter,
   own monitor).  They use opposite stropping regimes -- ga68 the modern one
   (lowercase bold words, { } comments), a68g the classic one (UPPER BEGIN/END,
   # ... # or CO comments) -- so a given .a68 file only builds with the right
   one.  xwpe therefore detects each file's dialect from its content and drives
   the matching compiler AND debugger, with no manual switch. */

static int e_a68_isword(int c)
{
 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_';
}

/* e_a68_word_in_line - whole-word, case-sensitive search of WORD in LINE. */
static int e_a68_word_in_line(const char *line, const char *word)
{
 const char *p = line;
 size_t wl = strlen(word);

 while ((p = strstr(p, word)))
 {
  if ((p == line || !e_a68_isword((unsigned char)p[-1])) &&
      !e_a68_isword((unsigned char)p[wl]))
   return 1;
  p += wl;
 }
 return 0;
}

/* e_algol68_apply - Configure compiler entry CP for one toolchain.  ga68: GCC
   front-end -- native compile+link to a .e (comp_sw 0), GNU diagnostics, and
   the binary is gdb-debugged breaking at __algol68_main.  a68g: the Genie
   interpreter -- --norun syntax check (F9), interpret to run, its own --monitor
   to debug; its diagnostics carry only a line number. */
static void e_algol68_apply(struct e_s_prog *cp, int use_ga68)
{
 if (cp->compiler)     FREE(cp->compiler);
 if (cp->comp_str)     FREE(cp->comp_str);
 if (cp->intstr)       FREE(cp->intstr);
 if (cp->start_symbol) FREE(cp->start_symbol);
 if (use_ga68)
 {
  cp->compiler     = WpeStrdup("ga68");
  cp->comp_str     = WpeStrdup("-g");
  cp->intstr       = WpeStrdup(cc_intstr);
  cp->start_symbol = WpeStrdup("__algol68_main");
  cp->comp_sw      = 0;
  cp->run_kind     = E_RUN_PROGRAM;
 }
 else
 {
  cp->compiler     = WpeStrdup("a68g");
  cp->comp_str     = WpeStrdup("--norun");
  /* a68g 3 echoes the offending source line with its number ("3       print
     ((x, yy))"), marks the spot below it and then says "a68g: error: 1: ...
     in this line." or "a68g: warning: 1: ...", which lets the program run. */
  cp->intstr       = WpeStrdup(A68G_INTSTR);
  cp->start_symbol = NULL;
  cp->comp_sw      = 1;
  cp->run_kind     = E_RUN_INTERPRETER;
 }
}

/** The language whose toolchain the editor picks by the file's content. */
#define E_ALGOL68_LANGUAGE "Algol68"

/**
 * e_prog_switch_apply - Put one toolchain pick in force on an entry.
 * @entry: the language's entry; @which: E_FILE_SWITCH_*.
 *
 * The one place a pick is applied: the compiler, its options, the message
 * pattern, the start symbol, the style and the kind change together, and
 * the entry records the pick so a copy of the user's own entry can be given
 * the same one.  NONE records itself and changes nothing else.
 */
static void e_prog_switch_apply(struct e_s_prog *entry, int which)
{
 if (which == E_FILE_SWITCH_A68G || which == E_FILE_SWITCH_GA68)
  e_algol68_apply(entry, which == E_FILE_SWITCH_GA68);
 entry->file_switch = which;
}

/**
 * e_prog_language_picks - Does the editor pick this language's toolchain?
 * @entry: the language's entry.
 * Return: 1 for Algol 68, whose a68g and ga68 are told apart by the file.
 */
static int e_prog_language_picks(const struct e_s_prog *entry)
{
 return(entry->language && WpeStrccmp(entry->language, E_ALGOL68_LANGUAGE) == 0);
}

/**
 * e_prog_switch_for_file - Give an entry the toolchain its language picks
 * for one file.
 * @entry: a copy of the language's entry; @path: the file.
 *
 * An Algol 68 file is built by the compiler that matches its dialect, so a
 * ga68 file in a folder with an xwperc is not asked about, and no folder
 * file can make it a68g's.  A language with one toolchain gets NONE.
 */
void e_prog_switch_for_file(struct e_s_prog *entry, const char *path)
{
 int which = E_FILE_SWITCH_NONE;

 if (e_prog_language_picks(entry))
 {
  if (e_algol68_use_ga68(path))
   which = E_FILE_SWITCH_GA68;
  else
   which = E_FILE_SWITCH_A68G;
 }
 e_prog_switch_apply(entry, which);
}

/**
 * e_prog_switch_like - Give an entry the pick another entry carries.
 * @entry: a copy of the user's own entry; @like: the entry in force for the
 * file, or NULL.
 *
 * The user's own copy then holds what he would get for this file with no
 * folder file read, without reading the file a second time.  A pick never
 * crosses languages: another language's @like gives NONE.
 */
void e_prog_switch_like(struct e_s_prog *entry, const struct e_s_prog *like)
{
 int which = E_FILE_SWITCH_NONE;

 if (like && e_prog_language_picks(entry) && e_prog_language_picks(like) &&
     WpeStrccmp(entry->language, like->language) == 0)
  which = like->file_switch;
 e_prog_switch_apply(entry, which);
}

/**
 * e_prog_entry_free - Free what e_copy_prog filled and zero the entry.
 * @p: the entry; all zero is fine.
 */
void e_prog_entry_free(struct e_s_prog *p)
{
 int i;

 if (p->language) FREE(p->language);
 if (p->compiler) FREE(p->compiler);
 if (p->comp_str) FREE(p->comp_str);
 if (p->libraries) FREE(p->libraries);
 if (p->exe_name) FREE(p->exe_name);
 if (p->intstr) FREE(p->intstr);
 if (p->start_symbol) FREE(p->start_symbol);
 if (p->filepostfix)
 {
  for (i = WpeExpArrayGetSize(p->filepostfix); i; i--)
   WpeFree(p->filepostfix[i - 1]);
  WpeExpArrayDestroy(p->filepostfix);
 }
 memset(p, 0, sizeof *p);
}

/**
 * e_prog_field_text - One value of a language's entry as its xwperc writes it.
 * @p: the entry; @key: "Compiler", "CompilerOptions", "Libraries",
 * "Executable", "CompilerSwitch" or "Run"; @out/@n: receive the value.
 *
 * What a folder's value is compared with, so the comparison and the
 * file the xwperc is read from agree on the words.
 * Return: 0, or -1 for another key.
 */
int e_prog_field_text(const struct e_s_prog *p, const char *key, char *out, size_t n)
{
 const char *text = NULL;

 if (WpeStrccmp(key, "Compiler") == 0) text = p->compiler;
 else if (WpeStrccmp(key, "CompilerOptions") == 0) text = p->comp_str;
 else if (WpeStrccmp(key, "Libraries") == 0) text = p->libraries;
 else if (WpeStrccmp(key, "Executable") == 0) text = p->exe_name;
 else if (WpeStrccmp(key, "CompilerSwitch") == 0)
 {
  e_prog_switch_text(p, out, n);
  return(0);
 }
 else if (WpeStrccmp(key, "Run") == 0)
  text = e_run_kind_name(e_run_kind_of(p));
 else
  return(-1);
 snprintf(out, n, "%s", text ? text : "");
 return(0);
}

/* e_algol68_sniff - Guess FILE's dialect from its first lines.  The regimes are
   mutually exclusive, so one strong marker decides: a { } comment or a lowercase
   bold word means ga68; a # comment or an UPPER bold word means a68g.  Returns 1
   for ga68, 0 for a68g, -1 if undecided.  A name that is a pipe or a terminal
   is undecided, never waited on. */
#define E_ALGOL68_SNIFF_WHAT "source file"  /* the noun of a refusal; the dialect stays undecided */
static int e_algol68_sniff(const char *filename)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN(E_ALGOL68_SNIFF_WHAT);
 WpeReadOutcome o;
 FILE *fp = wpe_read_stream_open(filename, &ask, &o);
 char line[512];
 int n = 0, verdict = -1;

 if (!fp)
  return -1;
 while (verdict < 0 && n++ < 200 && fgets(line, sizeof(line), fp))
 {
  if (strchr(line, '{')) { verdict = 1; break; }   /* brace comment -> ga68 */
  if (strchr(line, '#')) { verdict = 0; break; }   /* hash comment  -> a68g */
  if (e_a68_word_in_line(line, "begin") || e_a68_word_in_line(line, "end") ||
      e_a68_word_in_line(line, "mode")  || e_a68_word_in_line(line, "proc"))
   { verdict = 1; break; }
  if (e_a68_word_in_line(line, "BEGIN") || e_a68_word_in_line(line, "END") ||
      e_a68_word_in_line(line, "MODE")  || e_a68_word_in_line(line, "PROC") ||
      e_a68_word_in_line(line, "CO")    || e_a68_word_in_line(line, "COMMENT"))
   { verdict = 0; break; }
 }
 fclose(fp);
 return verdict;
}

/* e_algol68_use_ga68 - Decide which Algol 68 toolchain to drive for FILE: the
   one matching its detected dialect, constrained to what is installed.  Shared
   by compile (e_check_c_file) and debug (e_start_debug) so a file is built and
   debugged by the same correct compiler. */
int e_algol68_use_ga68(const char *filename)
{
 int have_ga68 = e_cmd_in_path("ga68");
 int have_a68g = e_cmd_in_path("a68g");
 int d;

 if (have_ga68 && !have_a68g) return 1;
 if (have_a68g && !have_ga68) return 0;
 if (!have_ga68 && !have_a68g) return 0;   /* neither: default a68g */
 d = e_algol68_sniff(filename);            /* both present: pick by dialect */
 return (d == 1) ? 1 : 0;                  /* undecided -> classic a68g */
}

/* e_algol68_use_ga68_in - dialect decision for a file named NAME in directory
   DIR.  Assembles the full path the content sniff must open, so callers that
   only hold the split window form -- the debugger (e_d_file / datnam) -- get
   the same answer as the compiler.  Returns 1 for ga68, 0 for a68g. */
int e_algol68_use_ga68_in(const char *dir, const char *name)
{
 char *full = e_mkfilename((char *)dir, (char *)name);
 int use = e_algol68_use_ga68(full ? full : name);
 if (full)
  FREE(full);
 return use;
}

/* The built-in languages in the order e_ini_prog makes them, and what
   Ctrl-F9 starts for each: C, C++, Fortran, Pascal, Java, Python, LaTeX,
   Perl, COBOL, Algol 68 (e_algol68_apply chooses per toolchain), Go, Rust,
   Scala. */
static const int e_ini_run_kinds[] = {
 E_RUN_PROGRAM, E_RUN_PROGRAM, E_RUN_PROGRAM, E_RUN_PROGRAM, E_RUN_VM,
 E_RUN_INTERPRETER, E_RUN_NONE, E_RUN_INTERPRETER, E_RUN_PROGRAM,
 E_RUN_PROGRAM, E_RUN_PROGRAM, E_RUN_PROGRAM, E_RUN_VM
};

/**
 * e_run_kind_of - What Ctrl-F9 starts for a language.
 * @p: the language's entry.
 *
 * Run reads the kind here and nowhere else, so a language that is not built
 * in says what it runs in its own xwperc, and the compiler style
 * (CompilerSwitch) keeps to the build steps and the message format it was
 * made for.
 * Return: E_RUN_*.
 */
int e_run_kind_of(const struct e_s_prog *p)
{
 return(p->run_kind);
}

/** The words an xwperc writes after "Run :", indexed by E_RUN_* - 1. */
static const char *const e_run_kind_names[] = { "interpreter", "program", "vm", "none" };

/**
 * e_run_kind_name - The word an xwperc writes for a kind.
 * @kind: E_RUN_*.
 * Return: "interpreter", "program", "vm" or "none"; "" for UNSET.
 */
const char *e_run_kind_name(int kind)
{
 if (kind < E_RUN_INTERPRETER || kind > E_RUN_NONE)
  return("");
 return(e_run_kind_names[kind - E_RUN_INTERPRETER]);
}

/**
 * e_run_kind_parse - The kind an xwperc's "Run" value means.
 * @name: the value, in any case.
 * Return: E_RUN_*, or E_RUN_KIND_UNSET for a word that names none (the
 * entry then keeps the kind it has).
 */
int e_run_kind_parse(const char *name)
{
 int kind;

 for (kind = E_RUN_INTERPRETER; kind <= E_RUN_NONE; kind++)
  if (WpeStrccmp(e_run_kind_names[kind - E_RUN_INTERPRETER], name) == 0)
   return(kind);
 return(E_RUN_KIND_UNSET);
}

/**
 * e_run_kind_default - The kind of an entry whose xwperc gives no Run.
 * @p: the entry.
 *
 * A compiler of the "other" style used to be run as an interpreter, so an
 * entry a user made before the key existed (a Lua with CompilerSwitch 1)
 * keeps running as one; any other entry runs the program it builds.
 * Return: E_RUN_INTERPRETER or E_RUN_PROGRAM.
 */
int e_run_kind_default(const struct e_s_prog *p)
{
 if (p->comp_sw & 1)
  return(E_RUN_INTERPRETER);
 return(E_RUN_PROGRAM);
}

/**
 * e_project_unsaved_count - Has the open project's list unsaved changes?
 * Return: 1 when it has, else 0.  Only reads.
 */
static int e_project_unsaved_count(void)
{
 if (WpeEditor == NULL)
  return(0);
 return(e_find_dirty_project_window(WpeEditor) > 0);
}

/**
 * e_project_unsaved_say - The quit box's line about the project list.
 * @out/@n: the storage; @count: unused, there is one project.
 */
static void e_project_unsaved_say(char *out, size_t n, int count)
{
 (void)count;
 (void)wpe_fmt_shown(out, n, "The project list has unsaved changes.");
}

/**
 * e_project_unsaved_settle - Write the project list, or leave the file as it is.
 * @save: 1 to write the list, 0 to leave the project file untouched.
 * Return: 0, or 1 when the file refuses (its own box said why) and the quit
 * must not go on.
 */
static int e_project_unsaved_settle(int save)
{
 int i;

 if (!save || WpeEditor == NULL)
  return(0);
 i = e_find_dirty_project_window(WpeEditor);
 if (i <= 0)
  return(0);
 return(e_prj_save_before_close(WpeEditor->f[i]) != 0);
}

/**
 * e_endwork_register_project - Name the work the project holds: an unwritten list.
 *
 * Called once, where the project's own state is set up.  What the user gets:
 * a quit says the project list has changes and "Save all and quit" writes
 * it; "Quit without saving" leaves the project file as it was.
 */
static void e_endwork_register_project(void)
{
 static const WpeEndworkKind project = {
  .id = "project",
  .fate = WPE_ENDWORK_SAVED,
  .count = e_project_unsaved_count,
  .say = e_project_unsaved_say,
  .settle = e_project_unsaved_settle
 };
 static int registered;

 if (registered)
  return;
 registered = 1;
 (void)wpe_endwork_register(&project);
}

int e_ini_prog(ECNT *cn)
{
 int i;

 e_prog.num = 13;
 if (e_prog.arguments) FREE(e_prog.arguments);
 e_prog.arguments = WpeStrdup("");
 if (e_prog.project) FREE(e_prog.project);
 e_prog.project = WpeStrdup("");
 if (e_prog.exedir) FREE(e_prog.exedir);
 e_prog.exedir = WpeStrdup(".");
 if (e_prog.sys_include) FREE(e_prog.sys_include);
 e_prog.sys_include =
   WpeStrdup("/usr/include:/usr/local/include:/usr/include/X11");
 if (e_prog.comp == NULL)
  e_prog.comp = MALLOC(e_prog.num * sizeof(struct e_s_prog *));
 else
  e_prog.comp = REALLOC(e_prog.comp, e_prog.num * sizeof(struct e_s_prog *));
 for (i = 0; i < e_prog.num; i++)
  e_prog.comp[i] = calloc(1, sizeof(struct e_s_prog));
 e_prog.comp[0]->compiler = WpeStrdup(e_default_c_compiler());
 e_prog.comp[0]->language = WpeStrdup("C");
 e_prog.comp[0]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[0]->filepostfix[0] = WpeStrdup(".c");
 e_prog.comp[0]->key = 'C';
 e_prog.comp[0]->x = 0;
 e_prog.comp[0]->intstr = WpeStrdup(cc_intstr);
 e_prog.comp[1]->compiler = WpeStrdup(e_default_cxx_compiler());
 e_prog.comp[1]->language = WpeStrdup("C++");
 e_prog.comp[1]->filepostfix = (char **)WpeExpArrayCreate(4, sizeof(char *), 1);
 e_prog.comp[1]->filepostfix[0] = WpeStrdup(".C");
 e_prog.comp[1]->filepostfix[1] = WpeStrdup(".cc");
 e_prog.comp[1]->filepostfix[2] = WpeStrdup(".cpp");
 e_prog.comp[1]->filepostfix[3] = WpeStrdup(".cxx");
 e_prog.comp[1]->key = '+';
 e_prog.comp[1]->x = 1;
 e_prog.comp[1]->intstr = WpeStrdup(cc_intstr);
 e_prog.comp[2]->compiler = WpeStrdup("gfortran");
 e_prog.comp[2]->language = WpeStrdup("Fortran");
 e_prog.comp[2]->filepostfix = (char **)WpeExpArrayCreate(5, sizeof(char *), 1);
 e_prog.comp[2]->filepostfix[0] = WpeStrdup(".f");
 e_prog.comp[2]->filepostfix[1] = WpeStrdup(".f90");
 e_prog.comp[2]->filepostfix[2] = WpeStrdup(".f95");
 e_prog.comp[2]->filepostfix[3] = WpeStrdup(".f03");
 e_prog.comp[2]->filepostfix[4] = WpeStrdup(".f08");
 e_prog.comp[2]->key = 'F';
 e_prog.comp[2]->x = 0;
 e_prog.comp[2]->intstr = WpeStrdup(cc_intstr);
 e_prog.comp[3]->compiler = WpeStrdup("fpc");
 e_prog.comp[3]->language = WpeStrdup("Pascal");
 e_prog.comp[3]->filepostfix = (char **)WpeExpArrayCreate(3, sizeof(char *), 1);
 e_prog.comp[3]->filepostfix[0] = WpeStrdup(".p");
 e_prog.comp[3]->filepostfix[1] = WpeStrdup(".pas");
 e_prog.comp[3]->filepostfix[2] = WpeStrdup(".pp");
 e_prog.comp[3]->key = 'P';
 e_prog.comp[3]->x = 0;
 e_prog.comp[3]->intstr = WpeStrdup("${?*:Warning:}${FILE}(${LINE},${COLUMN})*");
 e_prog.comp[4]->compiler = WpeStrdup("javac");
 e_prog.comp[4]->language = WpeStrdup("Java");
 e_prog.comp[4]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[4]->filepostfix[0] = WpeStrdup(".java");
 e_prog.comp[4]->key = 'J';
 e_prog.comp[4]->x = 0;
 e_prog.comp[4]->intstr = WpeStrdup("${?*:warning:}${FILE}:${LINE}:*");
 e_prog.comp[5]->compiler = WpeStrdup(e_default_python());
 e_prog.comp[5]->language = WpeStrdup("Python");
 e_prog.comp[5]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[5]->filepostfix[0] = WpeStrdup(".py");
 e_prog.comp[5]->key = 'Y';
 e_prog.comp[5]->x = 0;
 e_prog.comp[5]->intstr = WpeStrdup("*${FILE}, line ${LINE}");
 e_prog.comp[6]->compiler = WpeStrdup("pdflatex");
 e_prog.comp[6]->language = WpeStrdup("LaTeX");
 e_prog.comp[6]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[6]->filepostfix[0] = WpeStrdup(".tex");
 e_prog.comp[6]->key = 'L';
 e_prog.comp[6]->x = 0;
 e_prog.comp[6]->intstr = WpeStrdup("${FILE}:${LINE}:");
 e_prog.comp[7]->compiler = WpeStrdup("perl");
 e_prog.comp[7]->language = WpeStrdup("Perl");
 e_prog.comp[7]->filepostfix = (char **)WpeExpArrayCreate(2, sizeof(char *), 1);
 e_prog.comp[7]->filepostfix[0] = WpeStrdup(".pl");
 e_prog.comp[7]->filepostfix[1] = WpeStrdup(".pm");
 e_prog.comp[7]->key = 'E';
 e_prog.comp[7]->x = 0;
 e_prog.comp[7]->intstr = WpeStrdup("*at ${FILE} line ${LINE}");
 e_prog.comp[8]->compiler = WpeStrdup("cobc");
 e_prog.comp[8]->language = WpeStrdup("COBOL");
 e_prog.comp[8]->filepostfix = (char **)WpeExpArrayCreate(2, sizeof(char *), 1);
 e_prog.comp[8]->filepostfix[0] = WpeStrdup(".cob");
 e_prog.comp[8]->filepostfix[1] = WpeStrdup(".cbl");
 e_prog.comp[8]->key = 'O';
 e_prog.comp[8]->x = 0;
 e_prog.comp[8]->intstr = WpeStrdup("${FILE}:${LINE}:*");
 /* Algol 68 entry: only the extension and menu key are fixed here.  Its
    compiler / comp_str / intstr / comp_sw / start_symbol are toolchain-specific
    (a68g vs ga68) and owned entirely by e_algol68_apply -- the single source of
    truth -- applied below for the default and per file in e_check_c_file. */
 e_prog.comp[9]->language = WpeStrdup("Algol68");
 e_prog.comp[9]->filepostfix = (char **)WpeExpArrayCreate(2, sizeof(char *), 1);
 e_prog.comp[9]->filepostfix[0] = WpeStrdup(".a68");
 e_prog.comp[9]->filepostfix[1] = WpeStrdup(".alg");
 e_prog.comp[9]->key = 'A';
 e_prog.comp[9]->x = 0;
 /* Go: compiled and debugged through the Debug Adapter Protocol (dlv dap), not
    a gdb pipe.  The compiler entry exists so e_check_c_file recognises ".go"
    (e_breakpoint, e_d_quit) and F9 can `go build`; the debugger path is routed
    to the DAP bridge in we_debug.c by file extension. */
 e_prog.comp[10]->compiler = WpeStrdup("go");
 e_prog.comp[10]->language = WpeStrdup("Go");
 e_prog.comp[10]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[10]->filepostfix[0] = WpeStrdup(".go");
 e_prog.comp[10]->key = 'G';
 e_prog.comp[10]->x = 0;
 e_prog.comp[10]->intstr = WpeStrdup("${FILE}:${LINE}:*");
 /* Rust: compiled with rustc to a native binary and debugged through the DAP
    bridge (gdb --interpreter=dap), like Go via dlv.  The compiler entry exists
    so e_check_c_file recognises ".rs" (e_breakpoint, e_d_quit) and supplies the
    compiler/flags the DAP bridge builds with; the debugger path is routed to the
    bridge by extension.  rustc diagnostics put the location on a "--> file:line:col"
    line. */
 e_prog.comp[11]->compiler = WpeStrdup("rustc");
 e_prog.comp[11]->language = WpeStrdup("Rust");
 e_prog.comp[11]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[11]->filepostfix[0] = WpeStrdup(".rs");
 e_prog.comp[11]->key = 'R';
 e_prog.comp[11]->x = 0;
 e_prog.comp[11]->intstr = WpeStrdup("*--> ${FILE}:${LINE}:${COLUMN}*");
 /* Scala: scalac writes the class files itself, like javac, so there is no
    link step.  Scala 2 prints "t.scala:3: error: type mismatch;"; Scala 3
    heads its message "-- [E007] Type Mismatch Error: t.scala:3:17", whose
    file name the row lookup finds after the heading's last blank. */
 e_prog.comp[12]->compiler = WpeStrdup("scalac");
 e_prog.comp[12]->language = WpeStrdup("Scala");
 e_prog.comp[12]->filepostfix = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 e_prog.comp[12]->filepostfix[0] = WpeStrdup(".scala");
 e_prog.comp[12]->key = 'S';
 e_prog.comp[12]->x = 0;
 e_prog.comp[12]->intstr = WpeStrdup("${?*:warning:}${FILE}:${LINE}:*");
 for (i = 0; i < e_prog.num; i++)
 {
  if (i == 5) e_prog.comp[i]->comp_str = WpeStrdup("-m py_compile");
  else if (i == 6) e_prog.comp[i]->comp_str = WpeStrdup("-interaction=nonstopmode -file-line-error");
  else if (i == 7) e_prog.comp[i]->comp_str = WpeStrdup("-c");
  else if (i == 10) e_prog.comp[i]->comp_str = WpeStrdup("build");
  else if (i == 12) e_prog.comp[i]->comp_str = WpeStrdup("-deprecation");
  else e_prog.comp[i]->comp_str = WpeStrdup("-g");   /* comp[9] (Algol 68) overwritten by e_algol68_apply */
  e_prog.comp[i]->libraries = WpeStrdup("");
  e_prog.comp[i]->exe_name = WpeStrdup("");
  e_prog.comp[i]->comp_sw = (i < 3 || i == 8) ? 0 : 1;  /* GNU for gcc/g++/gfortran/cobc, other for rest */
  e_prog.comp[i]->run_kind = e_ini_run_kinds[i];
 }
 /* Default the Algol 68 entry to whichever compiler is installed (ga68 when it
    is the only one).  Each .a68 file's actual compiler is then chosen by its
    detected dialect at compile/debug time (e_check_c_file and e_start_debug via
    e_algol68_use_ga68), so both dialects build with no manual switch. */
 if (e_cmd_in_path("ga68") && !e_cmd_in_path("a68g"))
  e_prog_switch_apply(e_prog.comp[9], E_FILE_SWITCH_GA68);
 else
  e_prog_switch_apply(e_prog.comp[9], E_FILE_SWITCH_A68G);
 e_copy_prog(&e_s_prog, e_prog.comp[0]);
 e_endwork_register_project();
 return(0);
}

int e_copy_prog(struct e_s_prog *out, struct e_s_prog *in)
{
 int i;

 if (out->language) FREE(out->language);
 out->language = WpeStrdup(in->language);
 if (out->filepostfix)
 {
  for (i = WpeExpArrayGetSize(out->filepostfix); i; i--)
   WpeFree(out->filepostfix[i - 1]);
  WpeExpArrayDestroy(out->filepostfix);
 }
 out->filepostfix = (char **)WpeExpArrayCreate(WpeExpArrayGetSize(in->filepostfix), sizeof(char *), 1);
 for (i = WpeExpArrayGetSize(out->filepostfix); i; i--)
  out->filepostfix[i - 1] = WpeStrdup(in->filepostfix[i - 1]);
 if (out->compiler) FREE(out->compiler);
 out->compiler = WpeStrdup(in->compiler);
 if (out->comp_str) FREE(out->comp_str);
 out->comp_str = WpeStrdup(in->comp_str);
 if (out->libraries) FREE(out->libraries);
 out->libraries = WpeStrdup(in->libraries);
 if (out->exe_name) FREE(out->exe_name);
 out->exe_name = WpeStrdup(in->exe_name);
 if (out->intstr) FREE(out->intstr);
 out->intstr = WpeStrdup(in->intstr);
 if (out->start_symbol) FREE(out->start_symbol);
 out->start_symbol = in->start_symbol ? WpeStrdup(in->start_symbol) : NULL;
 out->key = in->key;
 out->comp_sw = in->comp_sw;
 out->run_kind = in->run_kind;
 out->file_switch = in->file_switch;
 return(0);
}

int e_prj_ob_btt(FENSTER *f, int sw)
{
 FLWND *fw;
 FENSTER *list;

 /* The three project lists are asked by name: e_project_list_slot is the
    inverse of this, so a new list kind cannot index outside the table. */
 e_data_first(WPE_LISTKIND_PROJECT_FIRST + sw, f->ed, f->ed->dirct);
 list = f->ed->f[f->ed->mxedt];
 if (sw == 0)
 {
  FREE(list->datnam);
  list->datnam = e_prj_window_title();
  e_ed_rahmen(list, 1);
 }
 if (sw > 0)
 {
  while (wpe_binding_action(e_data_eingabe(f->ed),
                            wpe_binding_style(f->ed->edopt),
                            WPE_CTX_LIST) != WPE_ACT_CLOSE_LIST)
   ;
  fw = e_window_list(list);
  fw->df = NULL;
  e_window_close(list);
 }
 return(0);
}

int e_prj_ob_file(FENSTER *f)
{
 return(e_prj_ob_btt(f, 0));
}

int e_prj_ob_varb(FENSTER *f)
{
 return(e_prj_ob_btt(f, 1));
}

int e_prj_ob_inst(FENSTER *f)
{
 return(e_prj_ob_btt(f, 2));
}

int e_prj_ob_svas(FENSTER *f)
{
 return(e_project_name(f) ? 0 : AltS);
}

static char *e_prj_line_text(char *cmp, char *flags, char *ldflags);
static void e_prj_note_typed(int his);
static int e_prj_fields_are_his(W_OPTSTR *o);

/**
 * e_prj_options_take - Keep what Project-Options was left with.
 * @o: the dialog, after OK.  Each field holds its value whole (e_add_wrstr), so
 * Save writes the .prj as the user left it.
 */
static void e_prj_options_take(W_OPTSTR *o)
{
 int his = e_prj_fields_are_his(o);

 if (e_s_prog.compiler) FREE(e_s_prog.compiler);
 e_s_prog.compiler = WpeStrdup(o->wstr[0]->txt);
 if (e_s_prog.comp_str) FREE(e_s_prog.comp_str);
 e_s_prog.comp_str = WpeStrdup(o->wstr[1]->txt);
 if (e_s_prog.libraries) FREE(e_s_prog.libraries);
 e_s_prog.libraries = WpeStrdup(o->wstr[2]->txt);
 e_prj_note_typed(his);
 if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
 e_s_prog.exe_name = WpeStrdup(o->wstr[3]->txt);
 e_prj_library_set(o->wstr[4]->txt);
 if (e_s_prog.start_symbol) FREE(e_s_prog.start_symbol);
 e_s_prog.start_symbol = WpeStrdup(o->wstr[5]->txt);
 if (e_s_prog.intstr) FREE(e_s_prog.intstr);
 e_s_prog.intstr = WpeValueToString(o->wstr[6]->txt);
 e_s_prog.comp_sw = o->pstr[0]->num;
}

int e_project_options(FENSTER *f)
{
 int ret;
 W_OPTSTR *o = e_init_opt_kst(f);
 char *messagestring;

 if (!o)
  return(-1);
 if (!(e_make_prj_opt(f)))
 {
  freeostr(o);
  return(-1);
 }
 o->xa = 8;  o->ya = 1;  o->xe = 68;  o->ye = 23;
 o->bgsw = 0;
 o->name = "Project-Options";
 o->crsw = AltS;
 e_add_txtstr(4, 14, "Compiler-Style:", o);
 e_add_wrstr(4, 2, 22, 2, 36, E_SETTING_FIELD_ROOM, 0, AltC, "Compiler:", e_s_prog.compiler, NULL, o);
 e_add_wrstr(4, 4, 22, 4, 36, E_SETTING_FIELD_ROOM, 3, AltP, "ComPiler-Options:", e_s_prog.comp_str, NULL, o);
 e_add_wrstr(4, 6, 22, 6, 36, E_SETTING_FIELD_ROOM, 0, AltL, "Loader-Options:", e_s_prog.libraries, NULL, o);
 e_add_wrstr(4, 8, 22, 8, 36, WPE_PATH_FIELD_MAX, 0, AltE, "Executable:", e_s_prog.exe_name, NULL, o);
 e_add_wrstr(4, 10, 22, 10, 36, WPE_PATH_FIELD_MAX, 2, AltB, "LiBrary:", e_prj_library(), NULL, o);
 { const char *sym = e_s_prog.start_symbol ? e_s_prog.start_symbol : "main";
   e_add_wrstr(4, 12, 22, 12, 36, E_SETTING_FIELD_ROOM, 0, AltY, "Start sYmbol:", (char *)sym, NULL, o);
 }
 messagestring = WpeStringToValue(e_s_prog.intstr);
 e_add_wrstr(22, 14, 22, 15, 36, E_SETTING_FIELD_ROOM, 0, AltM, "Message-String:", messagestring, NULL, o);
 WpeFree(messagestring);
 e_add_pswstr(0, 5, 15, 0, AltG, 0, "GNU       ", o);
 e_add_pswstr(0, 5, 16, 1, AltT, e_s_prog.comp_sw, "OTher     ", o);
 e_add_bttstr(9, 19, 0, AltS, "Save", NULL, o);
 e_add_bttstr(44, 19, -1, WPE_ESC, "Cancel", NULL, o);
 e_add_bttstr(26, 19, 5, AltA, "Save As", e_prj_ob_svas, o);
 e_add_bttstr(12, 17, 0, AltV, "Variables ...", e_prj_ob_varb, o);
 e_add_bttstr(35, 17, 0, AltI, "Install ...", e_prj_ob_inst, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC)
 {
  e_prj_options_take(o);
  /* A refusal was said by the writer; the settings stay in memory. */
  e_prj_persist(f);
 }
 freeostr(o);
 if (f->ed->mxedt > 0)
  e_ed_rahmen(f, 1);
 return(0);
}

/* The longest value of a folder that counts as read when its line is changed in
   the Compiler dialog, and in Project-Options: of a longer one the user saw
   only a part. */
#define E_PROG_SEEN_MAX     128
#define E_PROG_PRJ_SEEN_MAX 256
/* The fields a compile line is made of: compiler, options, libraries,
   program; a project's line has the first three. */
#define E_PROG_LINE_FIELDS 4
#define E_PRJ_LINE_FIELDS  3

/* One command field of a dialog: as it opened, as the user left it, the
   user's own value for it (or NULL) and the longest that counts as read. */
typedef struct {
 const char *before;
 const char *after;
 const char *own;
 size_t read_max;
} e_prog_field;

/**
 * e_prog_fields_are_his - Did the user write this command line himself?
 * @fld/@n: the line's fields.
 *
 * Only then does OK count it as his own.  A field he left alone counts only
 * when it already held his own value; a value that is not his own and so long
 * that he saw only a part of it never counts, changed or not, so the end of a
 * folder's command is never approved unread; and at least one field must have
 * changed.
 * Return: 1 when the line is his.
 */
static int e_prog_fields_are_his(const e_prog_field *fld, int n)
{
 int i, changed = 0;

 for (i = 0; i < n; i++)
 {
  const char *before = fld[i].before ? fld[i].before : "";
  int was_his = fld[i].own && strcmp(before, fld[i].own) == 0;

  if (!was_his && strlen(before) > fld[i].read_max)
   return(0);
  if (strcmp(before, fld[i].after) != 0)
   changed = 1;
  else if (!was_his)
   return(0);
 }
 return(changed);
}

/**
 * e_prog_fields_of - The compile-line fields of the Compiler dialog.
 * @fld: receives four fields; @o: the dialog, after OK; @own: the user's
 * own entry for the language, or NULL.
 */
static void e_prog_fields_of(e_prog_field fld[4], W_OPTSTR *o, const struct e_s_prog *own)
{
 fld[0].before = e_s_prog.compiler;  fld[0].after = o->wstr[1]->txt;
 fld[1].before = e_s_prog.comp_str;  fld[1].after = o->wstr[2]->txt;
 fld[2].before = e_s_prog.libraries; fld[2].after = o->wstr[3]->txt;
 fld[3].before = e_s_prog.exe_name;  fld[3].after = o->wstr[4]->txt;
 fld[0].own = own ? own->compiler : NULL;
 fld[1].own = own ? own->comp_str : NULL;
 fld[2].own = own ? own->libraries : NULL;
 fld[3].own = own ? own->exe_name : NULL;
 fld[0].read_max = fld[1].read_max = fld[2].read_max = E_PROG_SEEN_MAX;
 fld[3].read_max = WPE_PATH_FIELD_MAX;   /* the program is a path */
}

/**
 * e_prog_note_typed_compile - A compile line the user set in Options is his own.
 * @his: e_prog_fields_are_his for the dialog's fields.
 *
 * When he wrote it, the line in e_s_prog now is what he typed: building
 * does not ask about it in this folder, now or after the next start.
 */
static void e_prog_note_typed_compile(int his)
{
 if (!his || !e_s_prog.language)
  return;
 e_opt_value_typed(e_s_prog.language, "Compiler", e_s_prog.compiler);
 e_opt_value_typed(e_s_prog.language, "CompilerOptions", e_s_prog.comp_str);
 e_opt_value_typed(e_s_prog.language, "Libraries", e_s_prog.libraries);
 e_opt_value_typed(e_s_prog.language, "Executable", e_s_prog.exe_name);
}

/**
 * e_prog_postfix_list - A language's file extensions as one line, for its field.
 * Return: all of them, space separated (free it), or NULL out of memory.
 */
static char *e_prog_postfix_list(void)
{
 int i, j = WpeExpArrayGetSize(e_s_prog.filepostfix);
 WpeFmtText text;

 wpe_fmt_begin_heap(&text);
 for (i = 0; i < j; i++)
  wpe_fmt_add(&text, "%s%s", i ? " " : "", e_s_prog.filepostfix[i]);
 return(wpe_fmt_end_heap(&text, NULL));
}

/**
 * e_prog_postfix_word - One file extension of the File-Postfix field, on the
 * heap.
 * @list: where the word starts in the field's text; @len: its bytes.
 *
 * The field is a line of words; each becomes a language's extension.
 * Return: the word, or NULL when there is no memory.
 */
static char *e_prog_postfix_word(const char *list, size_t len)
{
 char *word = (char *)WpeMalloc(len + 1);

 if (!word)
  return(NULL);
 memcpy(word, list, len);
 word[len] = '\0';
 return(word);
}

/**
 * e_prog_postfix_take - Make the File-Postfix field's words the language's extensions.
 * @list: the field's text; the extensions the language had are given up.
 */
static void e_prog_postfix_take(const char *list)
{
 int i, j = WpeExpArrayGetSize(e_s_prog.filepostfix);
 char *word;

 for (i = 0; i < j; i++)
  WpeFree(e_s_prog.filepostfix[i]);
 WpeExpArrayDestroy(e_s_prog.filepostfix);
 e_s_prog.filepostfix = (char **)WpeExpArrayCreate(0, sizeof(char *), 1);
 for (i = 0; list[i]; i++)
 {
  if (isspace((unsigned char)list[i]))
   continue;
  for (j = i; list[j] && !isspace((unsigned char)list[j]); j++)
   ;
  word = e_prog_postfix_word(list + i, j - i);
  WpeExpArrayAdd((void **)&e_s_prog.filepostfix, &word);
  i = j - 1;
 }
}

int e_run_c_options(FENSTER *f)
{
 int ret, his, has_base;
 W_OPTSTR *o;
 char *filepostfix = e_prog_postfix_list();
 char *messagestring;
 e_prog_field fld[E_PROG_LINE_FIELDS];
 struct e_s_prog base;

 if (!filepostfix)
  return(-1);                    /* a box without them would save a language with no files */
 o = e_init_opt_kst(f);
 if (!o)
 {
  FREE(filepostfix);
  return(-1);
 }
 o->xa = 8;  o->ya = 2;  o->xe = 68;  o->ye = 22;
 o->bgsw = 0;
 o->name = "Compiler-Options";
 o->crsw = AltO;
 /* The radios' caption has its own row, right above them and beside the
    Message-String caption: on the Start sYmbol row that field painted
    over it. */
 e_add_txtstr(4, 15, "Compiler-Style:", o);
 e_add_wrstr(4, 2, 22, 2, 36, 128, 1, AltA, "LAnguage:", e_s_prog.language, NULL, o);
 e_add_wrstr(4, 4, 22, 4, 36, E_SETTING_FIELD_ROOM, 0, AltC, "Compiler:", e_s_prog.compiler, NULL, o);
 e_add_wrstr(4, 6, 22, 6, 36, E_SETTING_FIELD_ROOM, 3, AltP, "ComPiler-Options:", e_s_prog.comp_str, NULL, o);
 e_add_wrstr(4, 8, 22, 8, 36, E_SETTING_FIELD_ROOM, 0, AltL, "Loader-Options:", e_s_prog.libraries, NULL, o);
 e_add_wrstr(4, 10, 22, 10, 36, WPE_PATH_FIELD_MAX, 0, AltE, "Executable:", e_s_prog.exe_name, NULL, o);
 e_add_wrstr(4, 12, 22, 12, 36, E_SETTING_FIELD_ROOM, 0, AltF, "File-Postfix:", filepostfix, NULL, o);
 FREE(filepostfix);
 { const char *sym = e_s_prog.start_symbol ? e_s_prog.start_symbol : "main";
   e_add_wrstr(4, 14, 22, 14, 36, E_SETTING_FIELD_ROOM, 7, AltY, "Start sYmbol:", (char *)sym, NULL, o);
 }
 messagestring = WpeStringToValue(e_s_prog.intstr);
 e_add_wrstr(22, 15, 22, 16, 36, E_SETTING_FIELD_ROOM, 0, AltM, "Message-String:", messagestring, NULL, o);
 WpeFree(messagestring);
 e_add_pswstr(0, 5, 16, 0, AltG, 0, "GNU      ", o);
 e_add_pswstr(0, 5, 17, 1, AltT, e_s_prog.comp_sw, "OTher    ", o);
 e_add_bttstr(16, 19, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(37, 19, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC)
 {
  memset(&base, 0, sizeof base);
  has_base = e_s_prog.language &&
             e_opt_own_language_for(e_s_prog.language, &e_s_prog, &base) == 0;
  e_prog_fields_of(fld, o, has_base ? &base : NULL);
  his = e_prog_fields_are_his(fld, E_PROG_LINE_FIELDS);
  e_prog_entry_free(&base);
  if (e_s_prog.language) FREE(e_s_prog.language);
  e_s_prog.language = WpeStrdup(o->wstr[0]->txt);
  if (e_s_prog.compiler) FREE(e_s_prog.compiler);
  e_s_prog.compiler = WpeStrdup(o->wstr[1]->txt);
  if (e_s_prog.comp_str) FREE(e_s_prog.comp_str);
  e_s_prog.comp_str = WpeStrdup(o->wstr[2]->txt);
  if (e_s_prog.libraries) FREE(e_s_prog.libraries);
  e_s_prog.libraries = WpeStrdup(o->wstr[3]->txt);
  if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
  e_s_prog.exe_name = WpeStrdup(o->wstr[4]->txt);
  e_prog_postfix_take(o->wstr[5]->txt);
  if (e_s_prog.start_symbol) FREE(e_s_prog.start_symbol);
  e_s_prog.start_symbol = WpeStrdup(o->wstr[6]->txt);
  if (e_s_prog.intstr) FREE(e_s_prog.intstr);
  e_s_prog.intstr = WpeValueToString(o->wstr[7]->txt);
  e_s_prog.comp_sw = o->pstr[0]->num;
  e_prog_note_typed_compile(his);
 }
 freeostr(o);
 return(0);
}

int e_run_options(FENSTER *f)
{
 int i, n, xa = 48, ya = 2, num = 2 + e_prog.num;
 OPTK *opt = MALLOC(num * sizeof(OPTK));
 char tmp[80];

 tmp[0] = '\0';
 opt[0].t = "Add Compiler   ";     opt[0].x = 0;  opt[0].o = 'A';
 opt[1].t = "Remove Compiler";     opt[1].x = 0;  opt[1].o = 'R';

 for (i = 0; i < e_prog.num; i++)
 {
  opt[i+2].t = e_prog.comp[i]->language;  opt[i+2].x = e_prog.comp[i]->x;
  opt[i+2].o = e_prog.comp[i]->key;
 }
 n = e_opt_sec_box(xa, ya, num, opt, f, 1);

 if (n == 0)
 {
  if (!e_run_c_options(f))
  {
   e_prog.num++;
   e_prog.comp = REALLOC(e_prog.comp, e_prog.num * sizeof(struct e_s_prog *));
   e_prog.comp[e_prog.num - 1] = calloc(1, sizeof(struct e_s_prog));
   e_prog.comp[e_prog.num - 1]->language = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->language[0] = 0;
   e_prog.comp[e_prog.num - 1]->compiler = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->compiler[0] = 0;
   e_prog.comp[e_prog.num - 1]->comp_str = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->comp_str[0] = 0;
   e_prog.comp[e_prog.num - 1]->libraries = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->libraries[0] = 0;
   e_prog.comp[e_prog.num - 1]->exe_name = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->exe_name[0] = 0;
   e_prog.comp[e_prog.num - 1]->intstr = (char *)WpeMalloc(1);
   e_prog.comp[e_prog.num - 1]->intstr[0] = 0;
   e_prog.comp[e_prog.num - 1]->filepostfix =
     (char **)WpeExpArrayCreate(0, sizeof(char *), 1);
   e_copy_prog(e_prog.comp[e_prog.num-1], &e_s_prog);
   /* A new language is what its own style says, not what the language the
      dialog was opened from runs. */
   e_prog.comp[e_prog.num-1]->run_kind = e_run_kind_default(e_prog.comp[e_prog.num-1]);
   /* ... and carries no toolchain pick of the language it was copied from. */
   e_prog.comp[e_prog.num-1]->file_switch = E_FILE_SWITCH_NONE;
   for (n = 0; e_prog.comp[e_prog.num-1]->language[n]; n++)
   {
    for (i = 0; i <= e_prog.num &&
      toupper(e_prog.comp[e_prog.num-1]->language[n]) != opt[i].o; i++)
     ;
    if (i > e_prog.num)
     break;
   }
   e_prog.comp[e_prog.num-1]->key =
    toupper(e_prog.comp[e_prog.num-1]->language[n]);
   e_prog.comp[e_prog.num-1]->x = n;
  }
 }
 else if (n == 1)
 {
  if(e_add_arguments(tmp, sizeof tmp, "Remove Compiler", f, 0, AltR, NULL))
  {
   for (i = 0; i < e_prog.num && strcmp(e_prog.comp[i]->language, tmp); i++)
    ;
   if (i >= e_prog.num)
   {
    e_error(e_p_msg[ERR_NO_COMPILER], 0, f->fb);
    FREE(opt);
    return(0);
   }
   FREE(e_prog.comp[i]);
   for(; i < e_prog.num-1; i++) e_prog.comp[i] = e_prog.comp[i+1];
    e_prog.num--;
  }
 }
 else if (n > 1)
 {
  e_copy_prog(&e_s_prog, e_prog.comp[n-2]);
  e_run_c_options(f);
  e_copy_prog(e_prog.comp[n-2], &e_s_prog);
 }
 FREE(opt);
 return(n < 0 ? WPE_ESC : 0);
}

int e_project_name(FENSTER *f)
{
 char str[WPE_PATH_SIZE];  /* the dialog's field writes back this much */

 if (!e_prog.project)
 {
  e_prog.project = MALLOC(1);
  e_prog.project[0] = '\0';
 }
 /* A project the system could not open is not offered for editing: a cut
    name would be written back in its place. */
 if (wpe_path_copy(str, sizeof str, e_prog.project) != 0)
 {
  e_input_limit_say(WPE_PATH_FIELD_MAX);
  return(WPE_ESC);
 }
 if (e_add_arguments(str, sizeof str, "Project", f, 0, AltP, NULL))
 {
  /* Only a value he changed is his: OK on a folder's value cut to the
     field's room approves nothing. */
  if (strcmp(str, e_prog.project) != 0)
  {
   e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "Project", str);
   e_prj_named_here();
  }
  e_prog.project = REALLOC(e_prog.project, strlen(str) + 1);
  strcpy(e_prog.project, str);
  return(0);
 }
 return(WPE_ESC);
}

/**
 * e_find_project_window - Locate the user's open project window.
 *
 * Used whenever an action targets "the project" rather than a single file:
 * switching back to the project's file list, adding or deleting a member,
 * saving the .prj, or building the whole project. The project window is the
 * panel that lists the project's source files -- the one titled
 * "Project: <name>.prj".
 *
 * @cn: editor context.
 *
 * Return: index into @cn->f[] of the project window, or 0 when the user has no
 *         project window open.
 */
int e_find_project_window(ECNT *cn)
{
 int i;

 for (i = cn->mxedt;
   i > 0 && (cn->f[i]->dtmd != DTMD_DATA ||
             e_window_list_kind(cn->f[i]) != WPE_LISTKIND_PROJECT_FILES); i--)
  ;
 return(i);
}

/**
 * e_find_dirty_project_window - Locate the project window with unsaved edits.
 *
 * Used when xwpe is about to re-read or rewrite the .prj from disk. If the user
 * has changed the project since it was last saved (added or removed files), the
 * in-memory file list must be preserved across the re-parse instead of being
 * overwritten by the older on-disk copy. A "dirty" project window is one the
 * user has edited but not yet saved.
 *
 * @cn: editor context.
 *
 * Return: index into @cn->f[] of the unsaved project window, or 0 when no open
 *         project has pending changes.
 */
int e_find_dirty_project_window(ECNT *cn)
{
 int i;

 for (i = cn->mxedt; i > 0 && (cn->f[i]->dtmd != DTMD_DATA
   || e_window_list_kind(cn->f[i]) != WPE_LISTKIND_PROJECT_FILES
   || !cn->f[i]->save); i--)
  ;
 return(i);
}

/**
 * e_prj_say_not_opened - Tell the user why the project file could not be opened.
 * @f: the window the box belongs to; @path: the project's path (may be empty);
 * @why: the read owner's outcome, or an errno made into one with
 * wpe_read_outcome_errno.
 *
 * Says "not found" only when the name does not exist; any other refusal (a
 * folder closed to reading, a pipe or a device under the name, a file over
 * the bound, a path too long for the system) says its own reason, so the user
 * does not look for a typo that is not there.  The path is named whatever its
 * length (a folder's Project key can make it far longer than a line buffer)
 * and the box wraps it, so the reason after a long path is not cut off.
 *
 * Says nothing for WPE_READ_OTHER_FILE: only e_prj_read_open gives that
 * reason, and it has asked the user about the file (or said the sentence)
 * before it returned, so a second box would repeat the question's answer.
 */
void e_prj_say_not_opened(FENSTER *f, const char *path, const WpeReadOutcome *why)
{
 if (why->why == WPE_READ_OTHER_FILE)
  return;
 if (path[0] == '\0' && wpe_read_outcome_missing(why))
 {
  e_message(0, "Project file not found", f);
  return;
 }
 e_say_read_refused(f, "project file", path, why);
}

/**
 * e_project_open_error - Is the open project still a file the editor may read?
 * @why: receives the refusal.
 * Return: 0 when a project path is set and its name leads to a regular file
 * within the project bound; -1 otherwise, @why saying "not found" when no
 * path is set.
 *
 * Judged by a look at the name, so a pipe or a device under the project's
 * name is told from its kind and nothing waits.  The name is e_prj_path, so
 * browsing elsewhere does not make a menu say "No project open" for a
 * project that is there.  It gates by kind only: no byte is read through it
 * and no question is asked, the readers ask.
 */
static int e_project_open_error(WpeReadOutcome *why)
{
 WpeReadAsk ask = WPE_READ_ASK_PROJECT("project file");
 char *path;
 int ret;

 if (e_prog.project[0] == '\0')
 {
  wpe_read_outcome_errno(why, ENOENT);
  return(-1);
 }
 path = e_prj_path();
 if (path == NULL)
 {
  wpe_read_outcome_errno(why, ENOMEM);
  return(-1);
 }
 ret = wpe_read_name_ok(path, &ask, why);
 FREE(path);
 return(ret);
}

/* Close Project was chosen and no project has been opened since: the
   project's name stays known (the Project option remembers it), but it is not
   open, so a build, a run or a list of its files leaves it alone. */
static int e_project_closed_by_user;

/**
 * e_project_is_open - Tell whether the user currently has a project loaded.
 *
 * Used to gate project-only actions (Window->Project, Add/Delete member,
 * building against the project's compiler settings). When it returns false the
 * editor is acting on plain files, so callers report "No project open" rather
 * than inventing an empty project.
 *
 * Return: non-zero when a project is loaded -- its .prj path is set and the
 *         file still exists on disk -- and 0 otherwise.
 */
int e_project_is_open(void)
{
 WpeReadOutcome why;

 if (e_project_closed_by_user)
  return(0);
 return(e_project_open_error(&why) == 0);
}

/* Open the project named in e_prog.project: validate, parse the .prj, and
   show the file list.  The previous project's window is already gone: the
   callers (e_select_project, e_create_project) release it first, while
   e_prog.project still names that project.  A read the owner refuses, here or
   in the parse, says why once and leaves no project open. */
int e_open_project_file(ECNT *cn)
{
 FENSTER *f = cn->f[cn->mxedt];
 WpeReadOutcome why;
 int refused;

 /* The user just named this file and it was judged: whatever an earlier
    open of a project of this name held (a checkout since) is not asked about. */
 e_prj_hold_forget();
 refused = e_project_open_error(&why) != 0;
 if (refused)
  e_prj_say_not_opened(f, e_prog.project, &why);
 else
 {
  e__project = 1;
  e_project_closed_by_user = 0;
  (void)e_make_prj_opt_read(f, &why, NULL);
  refused = why.why != WPE_READ_DONE;
  if (refused)
   e__project = 0;
 }
 if (refused)
 {
  e_prj_hold_forget();
  e_prog.project[0] = '\0';
  return(WPE_ESC);
 }
 e_rel_brkwtch(f);
 e_prj_ob_file(f);
 return(0);
}

/* Write a minimal .prj so a freshly named project can be opened.
   e_make_prj_opt() fills in the compiler defaults (gcc, -g).  Its program is
   named after the project by the owner, as a source's is: "my.app.prj"
   builds "my.app".  A name too long for the room would leave EXENAME empty,
   never cut. */
/**
 * e_write_default_prj - Write the skeleton of a new project, and say why when it cannot.
 * @f: the window the box belongs to; @path: the new project's file.
 * Return: 0 when the file holds the skeleton, -1 when not (the user was told
 * the system's reason and that no project was created).
 *
 * New Project in a folder that refuses the file ends here with a box that
 * names the file and the reason, never with an empty project that opens as
 * if nothing had happened.
 */
static int e_write_default_prj(FENSTER *f, const char *path)
{
 WpeWriteOutcome o;
 char exe[WPE_NAME_SIZE];
 char text[WPE_PATH_SIZE + WPE_NAME_SIZE + 256];

 wpe_progname_project_default(exe, sizeof exe, path);
 if (WPE_FMT_WHOLE(text,
                   "#\n# xwpe - project-file: %s\n"
                   "# created by xwpe version %s\n#\n\n"
                   "CMP=\tgcc\n"
                   "CMPFLAGS=\t-g\n"
                   "LDFLAGS=\t\n"
                   "EXENAME=\t%s\n"
                   "CMPSWTCH=\tgnu\n\n"
                   "FILES=\t\n", path, VERSION, exe) != WPE_FMT_OK)
 {
  memset(&o, 0, sizeof o);
  o.status = WPE_WRITE_FAILED;
  o.err = ENAMETOOLONG;
  snprintf(o.path, sizeof o.path, "%s", path);
 }
 else if (wpe_write_text(path, text, &o) == 0)
  return(0);
 wpe_write_say(f, &o, WPE_WRITE_THEN_NO_PROJECT);
 return(-1);
}

/**
 * e_prj_close_window - Close the project window, writing its list first.
 * @cn: the editor.
 * Return: 0 when the window is gone or there was none, WPE_ESC when the
 * close was refused (the list could not be written; the writer's box said
 * why, and the window, the project and the Project option are unchanged).
 *
 * The one way the project's window is closed for Close Project and for
 * opening another project, so both stop at a refusal the same way.
 */
static int e_prj_close_window(ECNT *cn)
{
 int i = e_find_project_window(cn);
 FENSTER *project;

 if (i == 0)
  return(0);
 project = cn->f[i];
 if (e_window_close(project) == WPE_CLOSE_KEPT)
  return(WPE_ESC);
 return(0);
}

/**
 * e_prj_release_old - Close the open project's window before another project opens.
 * @cn: the editor; @path: the project the user is opening.
 * Return: 0 when no project window is left, -1 when the old one stays (its
 * list could not be written; the writer's box said why).
 *
 * Runs while e_prog.project still names the old project, so its list is
 * written into its own file and never into the new one.  When the old
 * window stays, nothing else changes: the project, the Project option and
 * the windows are the old project's, and the box says the new one was not
 * opened.
 */
static int e_prj_release_old(ECNT *cn, const char *path)
{
 FENSTER *f;
 char *text;
 size_t size;

 if (e_prj_close_window(cn) == 0)
  return(0);
 f = cn->f[cn->mxedt];
 size = strlen(path) + 64;
 text = MALLOC(size);
 if (!text)
 {
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return(-1);
 }
 snprintf(text, size, "%s was not opened.", path);
 e_message(0, text, f);
 FREE(text);
 return(-1);
}

/* --- the project hold ----------------------------------------------------
   The open project is a second holder of what a window already has with the
   write owner: the file it read.  Every read of the project's bytes asks the
   read owner for that object, and the one writer of the project's list hands
   it to the write owner as the file the project owns.  A name that leads to
   another file is asked about, never read or written in silence. */

/** The file the editor read as the open project. */
typedef struct {
 WpeFileIdentity file;   /* the object; known 0: nothing is held */
 char           *path;   /* the path it was read by (e_prj_path), malloc'd */
 char           *place;  /* that path resolved when the hold was taken: the
                            place of the project's conversation */
 WpeFileIdentity before; /* known 1: the file the editor itself read or wrote
                            before the user said Yes to reading another one
                            under the name; the write that follows is judged
                            against it, so a Yes to the read is never a Yes to
                            the write */
} PrjHold;

static PrjHold e_prj_hold;

/**
 * e_prj_hold_forget - The editor holds no file as the open project.
 *
 * Used when the user names another project, closes it, or a project is
 * refused, so nothing of the old project is compared with the new one.
 */
static void e_prj_hold_forget(void)
{
 wpe_write_identity_forget(&e_prj_hold.file);
 wpe_write_identity_forget(&e_prj_hold.before);
 if (e_prj_hold.path != NULL)
  FREE(e_prj_hold.path);
 if (e_prj_hold.place != NULL)
  FREE(e_prj_hold.place);
 e_prj_hold.path = NULL;
 e_prj_hold.place = NULL;
}

/**
 * e_prj_hold_expect - The file to ask the owners for when the project is read or written.
 * @path: the project's path now (e_prj_path).
 * Return: the held file, or NULL when nothing is held or the hold was taken
 * by another path (the user named another project: it is forgotten here).
 *
 * The path is compared here and not where the project's name is assigned,
 * so no assignment of e_prog.project can leave a stale hold behind.
 */
static const WpeFileIdentity *e_prj_hold_expect(const char *path)
{
 if (!wpe_seen_known(&e_prj_hold.file))
  return(NULL);
 if (e_prj_hold.path == NULL || strcmp(e_prj_hold.path, path) != 0)
 {
  e_prj_hold_forget();
  return(NULL);
 }
 return(&e_prj_hold.file);
}

/**
 * e_prj_hold_expect_write - The file the project's write is judged against.
 * @path: the project's path now (e_prj_path).
 * Return: the file the editor itself read or wrote last, or NULL when
 * nothing is held.
 *
 * What the user gets: after a Yes to reading another project's file under
 * the name, the list is still not written over it unasked; the write
 * question is its own, with No as the default.
 */
static const WpeFileIdentity *e_prj_hold_expect_write(const char *path)
{
 const WpeFileIdentity *held = e_prj_hold_expect(path);

 if (held != NULL && wpe_seen_known(&e_prj_hold.before))
  return(&e_prj_hold.before);
 return(held);
}

/**
 * e_prj_hold_take - The editor now holds this file as the open project.
 * @seen: the file the editor read or wrote (the owner's report, never a look
 * at the name); @path: the path it was reached by.
 *
 * The first read takes the hold, a read of the same file refreshes it, the
 * project's own write replaces it with what the write owner reports, and a
 * Yes to the question replaces it with the file the user was asked about.
 * The place is the path resolved now, so the conversation follows the file
 * the editor holds.
 */
static void e_prj_hold_take(const WpeSeen *seen, const char *path)
{
 char real[WPE_PATH_SIZE];
 char *kept_path, *kept_place;

 if (!seen->known)
 {
  e_prj_hold_forget();
  return;
 }
 kept_path = WpeStrdup(path);
 kept_place = WpeStrdup(wpe_read_real_name(path, real) != NULL ? real : path);
 e_prj_hold_forget();
 if (kept_path == NULL || kept_place == NULL)
 {
  if (kept_path != NULL) FREE(kept_path);
  if (kept_place != NULL) FREE(kept_place);
  return;
 }
 wpe_write_identity_set(&e_prj_hold.file, seen);
 e_prj_hold.path = kept_path;
 e_prj_hold.place = kept_place;
}

/**
 * e_prj_hold_place - The place the open project's conversation is kept for.
 * Return: the project file resolved when the editor read it, or NULL when
 * the editor holds no file as the open project.
 *
 * What the user gets: a checkout that turns the project's name into a link
 * to another project does not give this project the other one's
 * conversation; the place follows the file the editor holds.
 */
const char *e_prj_hold_place(void)
{
 char *path;
 const WpeFileIdentity *held;

 if (WpeEditor == NULL || (path = e_prj_path()) == NULL)
  return(NULL);
 held = e_prj_hold_expect(path);
 FREE(path);
 if (held == NULL)
  return(NULL);
 return(e_prj_hold.place);
}

/**
 * e_prj_answer_of - The answer a message box gave.
 * @key: what e_message or e_message_default_no returned.
 */
static PrjAnswer e_prj_answer_of(int key)
{
 if (key == 'Y')
  return(E_PRJ_ANSWER_YES);
 if (key == 'N')
  return(E_PRJ_ANSWER_NO);
 return(E_PRJ_ANSWER_CANCEL);
}

/** What the box says about the close, after the question. */
#define E_PRJ_CLOSE_READ_TAIL \
 "No closes the project window without writing: its list is lost and the file is left as it is. " \
 "Cancel keeps the window."
#define E_PRJ_CLOSE_WRITE_TAIL \
 "No closes the project window and leaves the file as it is: the list in the window is lost. " \
 "Cancel keeps the window."

/**
 * e_prj_ask_read_other - Ask whether to read the file that took the project's name.
 * @f: the window the box is shown over; @path: the project's path; @why: the
 * read owner's refusal (WPE_READ_OTHER_FILE and whether it is only unsure);
 * @closing: the project's window is being closed.
 * Return: the user's answer; Enter says Yes (reading changes nothing on
 * disk, and a build still asks before it runs the new project's commands).
 *
 * What the user sees: the read owner's own sentence ("another file took the
 * name", or "it changed or was replaced" when the file is only not proven the
 * one read) and one question.  A checkout, vim and sed -i save by renaming,
 * so a flat refusal would make the editor unusable after each of them.
 */
static PrjAnswer e_prj_ask_read_other(FENSTER *f, const char *path, const WpeReadOutcome *why,
                                      int closing)
{
 char *said = wpe_read_say_dup("project file", path, why);
 const char *question;
 char *text;
 int key;

 if (said == NULL)
  return(E_PRJ_ANSWER_CANCEL);
 if (why->unsure)
  question = "Read it as the project?";
 else
  question = "Read the file that is there now as the project?";
 if (closing)
  text = wpe_fmt_dup("%s %s %s", said, question, E_PRJ_CLOSE_READ_TAIL);
 else
  text = wpe_fmt_dup("%s %s", said, question);
 FREE(said);
 if (text == NULL)
  return(E_PRJ_ANSWER_CANCEL);
 key = e_message(1, text, f);
 FREE(text);
 return(e_prj_answer_of(key));
}

/**
 * e_prj_ask_write_other - Ask whether to write the project list into the file that took its name.
 * @f: the window the box is shown over; @path: the project's path; @unsure:
 * the file is only not proven the one read; @closing: the project's window
 * is being closed.
 * Return: the user's answer; Enter says No, because Yes writes this
 * project's list into a file that may be another project's.
 */
static PrjAnswer e_prj_ask_write_other(FENSTER *f, const char *path, int unsure, int closing)
{
 const char *slash = strrchr(path, DIRC);
 const char *name = (slash != NULL) ? slash + 1 : path;
 char *text;
 int key;

 if (unsure && closing)
  text = wpe_fmt_dup("%s was changed or replaced since the project was opened. "
                     "Write the project list anyway? %s", name, E_PRJ_CLOSE_WRITE_TAIL);
 else if (unsure)
  text = wpe_fmt_dup("%s was changed or replaced since the project was opened. "
                     "Write the project list anyway?", name);
 else if (closing)
  text = wpe_fmt_dup("%s was replaced on disk since the project was opened. "
                     "Write the project list over it? %s", name, E_PRJ_CLOSE_WRITE_TAIL);
 else
  text = wpe_fmt_dup("%s was replaced on disk since the project was opened. "
                     "Write the project list over it?", name);
 if (text == NULL)
  return(E_PRJ_ANSWER_CANCEL);
 key = e_message_default_no(text, f);
 FREE(text);
 return(e_prj_answer_of(key));
}

/**
 * e_prj_read_held - Open the project's file for reading, as the file the editor holds.
 * @path: the project's path; @why: receives the outcome.
 * Return: the stream, or NULL (WPE_READ_OTHER_FILE when the name leads to
 * another file than the one held).
 */
static FILE *e_prj_read_held(const char *path, WpeReadOutcome *why)
{
 const WpeFileIdentity *held = e_prj_hold_expect(path);
 WpeReadAsk ask = WPE_READ_ASK_PROJECT("project file");

 if (held != NULL)
  ask = WPE_READ_ASK_PROJECT_SEEN("project file", held);
 return(wpe_read_stream_open(path, &ask, why));
}

/**
 * e_prj_read_asked - Read the file the user said Yes about, and no other.
 * @f: the window a refusal is said in; @path: the project's path; @asked: the
 * file the user was asked about; @why: receives the outcome.
 * Return: the stream, which became the held file, or NULL.
 *
 * A third file that took the name while the box was up is refused with its
 * sentence and not asked about again: a Yes about one file is never an
 * answer about another.
 */
static FILE *e_prj_read_asked(FENSTER *f, const char *path, const WpeSeen *asked,
                              WpeReadOutcome *why)
{
 WpeReadAsk ask = WPE_READ_ASK_PROJECT_SEEN("project file", asked);
 WpeFileIdentity before;
 const WpeFileIdentity *held = e_prj_hold_expect(path);
 FILE *fp;

 wpe_write_identity_forget(&before);
 if (held != NULL)
  wpe_write_identity_set(&before, held);
 e_prj_hold_forget();
 fp = wpe_read_stream_open(path, &ask, why);
 if (fp != NULL)
 {
  e_prj_hold_take(&why->seen, path);
  if (wpe_seen_known(&before))
   wpe_write_identity_set(&e_prj_hold.before, &before);
 }
 else if (why->why == WPE_READ_OTHER_FILE)
  e_say_read_refused(f, "project file", path, why);
 return(fp);
}

/**
 * e_prj_read_open - Open the open project's file for reading: the file the
 * editor read as the project, or the file the user said Yes about, and no other.
 * @f: a window of the desktop; @why: receives the outcome; @ask: how a
 * question is shaped and where its answer goes, or NULL.
 * Return: the stream (closed with fclose), or NULL: @why says who refused,
 * WPE_READ_OTHER_FILE when the user was asked and left the file alone or a
 * third file took the name, which this function has already said.
 *
 * The one opener of the project's bytes.  The file is named by the open
 * path (a relative project is the file in its window's folder, never the
 * editor's working folder).  The first read takes the hold, a read of the
 * same file refreshes it, and a name that now leads to another file is asked
 * about once: the sentence of the read owner and a question, Yes reading the
 * file that is there now (and holding it from then on), No leaving things as
 * they are.  The next operation asks again, because the name may be put
 * right meanwhile.
 */
static FILE *e_prj_read_open(FENSTER *f, WpeReadOutcome *why, PrjAsk *ask)
{
 char *path = e_prj_path();
 WpeSeen asked;
 PrjAnswer answer;
 FILE *fp;

 if (path == NULL)
 {
  wpe_read_outcome_errno(why, ENOMEM);
  return(NULL);
 }
 fp = e_prj_read_held(path, why);
 if (fp != NULL)
  e_prj_hold_take(&why->seen, path);
 else if (why->why == WPE_READ_OTHER_FILE)
 {
  asked = why->seen;       /* the second read clears the outcome it is read into */
  answer = e_prj_ask_read_other(f, path, why, ask != NULL && ask->closing);
  if (ask != NULL)
   ask->answer = answer;
  if (answer == E_PRJ_ANSWER_YES)
   fp = e_prj_read_asked(f, path, &asked, why);
 }
 FREE(path);
 return(fp);
}

/**
 * e_prj_same_file - Are these two paths one project file?
 * @a, @b: paths.
 * Return: 1 when both resolve (realpath) to the same name, or both can be
 * examined (stat) and are the same device and inode; 0 otherwise, a path
 * that cannot be resolved or examined counting as another file.
 *
 * Opening the project that is already open must bring its window forward,
 * not release it: realpath covers a relative name against an absolute one,
 * a link, and a file replaced on disk (a new inode under the same name);
 * device and inode cover a hard link.
 */
static int e_prj_same_file(const char *a, const char *b)
{
 char ra[WPE_PATH_SIZE], rb[WPE_PATH_SIZE];
 struct stat sa, sb;

 if (wpe_read_real_name(a, ra) != NULL && wpe_read_real_name(b, rb) != NULL && strcmp(ra, rb) == 0)
  return(1);
 if (wpe_read_path_silent(a) || wpe_read_path_silent(b))
  return(strcmp(a, b) == 0);                 /* nobody can tell more than the names do */
 if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
  return(0);
 return(sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino);
}

/**
 * e_prj_show_open - Bring the open project's window to the front when @path is it.
 * @cn: the editor; @path: the project asked for.
 * Return: 1 when @path is the open project and its window was brought
 * forward (nothing is released or reread, a dirty list stays dirty), else 0.
 */
static int e_prj_show_open(ECNT *cn, const char *path)
{
 int i = e_find_project_window(cn);
 char *open;
 int same;

 if (i == 0 || e_prog.project[0] == '\0')
  return(0);
 open = e_prj_path();
 if (open == NULL)
  return(0);
 same = e_prj_same_file(path, open);
 FREE(open);
 if (!same)
  return(0);
 e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 return(1);
}

/**
 * e_prj_make_absolute - The project's path against the current folder.
 * @f: the window a refusal is said in; @path: the name as given; @out, @n:
 * the room for the whole path.
 * Return: 0, or -1 when it could not be made (the user was told why).
 *
 * A project named by a bare file name (the command line, the File Manager)
 * is that file in the folder the user is in.  Kept relative, it would later
 * lead to another folder's file once the File Manager moves, and Open
 * Project could take another folder's project for the open one.  A path that
 * does not fit the editor's room is refused with the path owner's sentence.
 */
static int e_prj_make_absolute(FENSTER *f, const char *path, char *out, size_t n)
{
 char cwd[WPE_PATH_SIZE], msg[WPE_PATH_MSG_MAX];

 if (path[0] == DIRC)
 {
  if (wpe_path_copy(out, n, path) == 0)
   return(0);
 }
 else if (getcwd(cwd, sizeof cwd) == NULL)
 {
  e_say_path_refused(f, "project file", path, errno);
  return(-1);
 }
 else if (wpe_path_join(out, n, cwd, path) == 0)
  return(0);
 wpe_path_say_too_long(msg, sizeof msg, "project");
 e_message(0, msg, f);
 return(-1);
}

/**
 * e_select_project - Open an EXISTING project file.
 *
 * Used by the "Open Project" picker, by a .prj named on the command line and
 * by the File Manager's open of a .prj.  Strictly opens what the user named:
 * a file that does not exist reports "Project file not found: <path>" and
 * nothing opens or changes, because a mistyped name must not become a project
 * nobody asked for; only e_create_project makes a project.  The project is
 * kept under its absolute path.
 * The old project's window is released first, while the old project is still
 * current; a refusal keeps it.  Asking for the open project brings its
 * window forward.
 *
 * @cn:   editor context.
 * @path: the .prj path.
 * Return: 0 when the project is open, WPE_ESC when not.
 */
int e_select_project(ECNT *cn, char *path)
{
 FENSTER *f = cn->f[cn->mxedt];
 char whole[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_PROJECT("project file");
 WpeReadOutcome why;

 if (wpe_read_name_ok(path, &ask, &why) != 0)
 {
  /* Nothing changes: the open project, its window and the Project option
     stay as they were, whether the name is missing, a pipe or a device, or
     a file over the project bound. */
  e_prj_say_not_opened(f, path, &why);
  return(WPE_ESC);
 }
 if (e_prj_make_absolute(f, path, whole, sizeof whole) != 0)
  return(WPE_ESC);
 if (e_prj_show_open(cn, whole))
  return(0);
 if (e_prj_release_old(cn, whole) != 0)
  return(WPE_ESC);
 e_prj_forget_told();
 e_prog.project = REALLOC(e_prog.project, strlen(whole) + 1);
 strcpy(e_prog.project, whole);
 return(e_open_project_file(cn));
}

/**
 * e_open_picked_project - Open the project the user picked in Open Project.
 * @cn: the editor; @path: the .prj.
 * Return: as e_select_project.
 *
 * The name the user chose is remembered as his own Project option, only when
 * it opened; a name given on the command line or opened from the File
 * Manager is not recorded, so it writes nothing to the start-command store.
 */
int e_open_picked_project(ECNT *cn, char *path)
{
 int ret = e_select_project(cn, path);

 if (ret == 0)
  e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "Project", e_prog.project);
 return(ret);
}

/**
 * e_open_named_file - Open a file the user named: a .prj as a project, any
 * other as a text window.
 * @cn: the editor; @name: the file.
 * Return: 0 when opened, non-zero when not.
 *
 * For the command line and the File Manager's open.  A .prj that does not
 * exist is refused, not made up; every other way of reaching a .prj opens it
 * as the text it is.
 */
int e_open_named_file(ECNT *cn, char *name)
{
 size_t n = strlen(name);

 if (WpeIsProg() && n > 4 && strcmp(name + n - 4, ".prj") == 0)
  return(e_select_project(cn, name) == 0 ? 0 : -1);
 return(e_edit(cn, name));
}

/**
 * e_create_project - Create a NEW project at the name the user typed and open it.
 *
 * Used by the "New Project" picker. Writes a fresh skeleton .prj (compiler
 * defaults + EXENAME from the name) when the file does not yet exist, then opens
 * it. If the user types the name of an existing project it is opened as-is, so
 * "New Project" never destroys an existing one.
 *
 * @cn:   editor context.
 * @path: project path to create/open.
 */
int e_create_project(ECNT *cn, char *path)
{
 FENSTER *f = cn->f[cn->mxedt];

 if (access(path, F_OK) != 0 && e_write_default_prj(f, path) != 0)
  return(WPE_ESC);
 return(e_open_picked_project(cn, path));
}

/**
 * e_project - Menu "Open Project": pick an existing .prj to open.
 *
 * Opens the project picker in open mode (see e_select_project).
 */
int e_project(FENSTER *f)
{
 e_prj_select_pending = 1;
 WpeCreateFileManager(0, f->ed, "");
 return(0);
}

/**
 * e_new_project - Menu "New Project": type a name to create a new project.
 *
 * Opens the project picker in new mode; the typed name is created as a fresh
 * project (see e_create_project) and opened.
 */
int e_new_project(FENSTER *f)
{
 e_prj_new_pending = 1;
 WpeCreateFileManager(0, f->ed, "");
 return(0);
}

/**
 * e_prj_say_not_open - Tell the user why a project action cannot go on.
 * @f: a window of the desktop.
 *
 * What the user gets: with no project at all, "No project open"; with a
 * project whose file went away or cannot be read (a checkout or a delete
 * while it was open), the reason and the file's name, so he is never told
 * that no project is open when he has one.
 */
static void e_prj_say_not_open(FENSTER *f)
{
 WpeReadOutcome why;

 if (e_prog.project[0] != '\0' && e_project_open_error(&why) != 0)
  e_prj_say_not_opened(f, e_prog.project, &why);
 else
  e_error("No project open", 0, f->fb);
}

int e_show_project(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;

 /* Window->Project only makes sense with a project open; without one,
    do not synthesise an empty project window. */
 if (!e_project_is_open() && e_find_project_window(cn) <= 0)
 {
  e_prj_say_not_open(f);
  return(0);
 }
 i = e_find_project_window(cn);
 if (i > 0)
  e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 else
 {
  /* A project the user would not read, or that could not be read, was said
     or asked once: no window opens on settings the editor made up. */
  if (!e_make_prj_opt(f))
   return(0);
  e_prj_ob_file(f);
 }
 return(0);
}

int e_cl_project(FENSTER *f)
{
 ECNT *cn = f->ed;

 /* The project stays open while its window refuses to close; the writer's
    box said why. */
 if (e_prj_close_window(cn) == WPE_ESC)
  return(WPE_ESC);
 e_prj_hold_forget();
 e__project = 0;
 e_project_closed_by_user = 1;
 e_pr_uul(cn->fb);
 return(0);
}

int e_p_add_item(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;

 /* A project whose window is open is open even when its file went away: the
    list is in the window and the next save makes the file again. */
 if (!e_project_is_open() && e_find_project_window(cn) <= 0)
 {
  e_prj_say_not_open(f);
  return(0);
 }
 i = e_find_project_window(cn);
 if (i > 0)
  e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 else
 {
  FLWND *fw;

  if (!e_make_prj_opt(f))
   return(0);
  e_prj_ob_file(f);
  fw = e_window_list(cn->f[cn->mxedt]);
  fw->nf = wpe_listsel_sentinel_row(fw->df);
 }
 cn->f[cn->mxedt]->save = 1;
 WpeCreateFileManager(5, cn, NULL);
 WpeHandleFileManager(cn);
 return(0);
}

int e_p_del_item(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;

 i = e_find_project_window(cn);
 if (i > 0)
  e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
 else
  return(e_error(e_p_msg[ERR_NOPROJECT], 0, f->fb));
 f = cn->f[cn->mxedt];
 f->save = 1;
 e_p_del_df(e_window_list(f), e_window_list_kind(f));
 /* Persist immediately, symmetrically with Add (#137: keep disk in sync).
    A refusal was said by the writer; the window stays marked unsaved. */
 e_prj_persist(f);
 return 0;
}

/**
 * e_make_library - Insert an object into the project's library, as a step
 * of the build.
 * @library: the archive; @ofile: the object; @f: a window of the desktop.
 * @done: what runs when ar has ended, exactly once (0 for a success);
 * @data: handed to @done.
 * Return: 0 when ar started, -1 when it could not.
 */
int e_make_library(char *library, char *ofile, FENSTER *f,
                   e_build_cont done, void *data)
{
 char *ar_arg[5] = {  NULL, NULL, NULL, NULL, NULL  };
 int file;
 PIC *pic = NULL;

 ar_arg[0] = "ar";
 if (access(library, 0))
  ar_arg[1] = "-cr";
 else
  ar_arg[1] = "-r";
 ar_arg[2] = library;
 ar_arg[3] = ofile;
 /* The child prints its command line itself (e_exec_planned). */
 e_sys_ini();
 file = e_exec_planned(f, ar_arg);
 e_sys_end();
 if (!file)
 {
  e_build_continue(done, f, -1, data);
  return(-1);
 }
 e_p_exec(f, pic, done, data);
 return(0);
}

/* The shell command e_shell_run is waiting for, and how it ended.  One at a
   time: the wait takes no key, so no second command can be asked for. */
static struct {
 WpeChild child;
 int ended;
 int status;
} e_shell;

#define E_SHELL_WHAT    "the command"
/* What e_shell_run returns when the command could not be run. */
#define E_SHELL_FAILED  (-1)

/**
 * e_shell_on_end - The owner of the editor's children reports that the
 * command e_shell_run waits for has ended.
 * @status: its wait status; @how: WPE_CHILD_ENDED, or
 * WPE_CHILD_ENDED_UNKNOWN when the status is lost.
 */
static void e_shell_on_end(WpeChild *c, int status, int how, void *data)
{
 (void)c;
 (void)data;
 e_shell.status = status;
 if (how != WPE_CHILD_ENDED)
  e_shell.status = E_SHELL_FAILED;
 e_shell.ended = 1;
}

/** e_shell_has_ended - The wait's condition: the command is over. */
static int e_shell_has_ended(void)
{
 return(e_shell.ended);
}

/**
 * e_shell_io - How a command the user watches runs: in the editor's own
 * terminal or window group, with the signals a shell run from a terminal
 * has.
 * @io: filled in.
 */
static void e_shell_io(WpeStartIo *io)
{
 memset(io, 0, sizeof *io);
 io->io = WPE_CHILD_IO_INHERIT;
 io->group = WPE_CHILD_EDITORS_GROUP;
 io->side_pty_slave = WPE_CHILD_NO_FD;
 io->tty_fd = WPE_CHILD_NO_FD;
 io->what = E_SHELL_WHAT;
}

/**
 * e_shell_start - Start a command the user watches, through its plan.
 * @plan: the plan, judged and answered; @argv: the one step to run (an
 * install line), or NULL for the plan's own words behind its carrier.
 * Return: 0, or -1 when it could not be started.
 */
static int e_shell_start(WpeStartPlan *plan, char *const argv[])
{
 WpeStartIo io;

 e_shell_io(&io);
 e_shell.ended = 0;
 e_shell.status = 0;
 if (argv)
  return(wpe_startplan_start(plan, argv, &io, &e_shell.child, e_shell_on_end, NULL));
 return(wpe_startplan_start_carried(plan, &io, &e_shell.child, e_shell_on_end, NULL));
}

/**
 * e_shell_serve_display - Answer what the editor's own window was asked
 * meanwhile (a repaint after another window covered it, a new size).
 *
 * A graphical editor whose window took no event until its command ended
 * would show a blank or half-drawn window to anyone who moved another one
 * over it.  The console has no such event.
 */
static void e_shell_serve_display(void)
{
 (*e_u_serve_display)();
}

/**
 * e_shell_keyboard_fd - The descriptor the loop must not wake for while the
 * command runs.
 *
 * On the console the command has the keyboard: the keys the user types are
 * its, and a loop that woke for them with no one in the editor to read them
 * would spin.  A graphical editor's keys arrive on its window's connection,
 * which the editor goes on serving.
 * Return: the console's keyboard, or -1.
 */
static int e_shell_keyboard_fd(void)
{
 if (WpeIsXwin())
  return(-1);
 return(e_t_keyboard_fd());
}

/**
 * e_shell_wait - Wait on the loop until the command has ended.
 *
 * Everything else the editor does on the loop goes on meanwhile, and the
 * window's events are answered.
 */
static void e_shell_wait(void)
{
 wpe_fd_wait_serving(e_shell_has_ended, E_SHELL_WHAT, e_shell_keyboard_fd(),
                     e_shell_serve_display, WPE_WAIT_FOREVER);
}

/**
 * e_shell_run - Run a command the user watches and wait for it, like
 * system(), but on the editor's loop, from its start plan, and with the
 * command's signals at their defaults.
 * @plan: the command's plan, judged and answered; @argv: the one step to
 * run, or NULL for the plan's own words.
 *
 * system() hands the command the editor's ignored SIGINT and SIGPIPE, which
 * a shell can never undo: a script or program run from the editor then could
 * not be stopped with Ctrl-C and would keep writing into a closed pipe.  The
 * wait is the loop's, not a call that blocks the editor: the build's output,
 * the servers and the window's repaints are served meanwhile.  Ctrl-C and
 * Ctrl-backslash typed for the command are the command's, not the editor's.
 * No text is ever handed to a shell here: a file name goes to the command as
 * a word of its plan.
 * Return: the wait status, or -1 when the command could not be started.
 */
int e_shell_run(struct WpeStartPlan *plan, char *const argv[])
{
 struct sigaction ign, old_int, old_quit;
 int started;

 memset(&ign, 0, sizeof ign);
 ign.sa_handler = SIG_IGN;
 sigemptyset(&ign.sa_mask);
 sigaction(SIGINT, &ign, &old_int);
 sigaction(SIGQUIT, &ign, &old_quit);
 started = e_shell_start(plan, argv);
 if (started == 0)
  e_shell_wait();
 sigaction(SIGINT, &old_int, NULL);
 sigaction(SIGQUIT, &old_quit, NULL);
 if (started != 0)
  return(E_SHELL_FAILED);
 if (!e_shell.ended)
 {
  wpe_child_release(&e_shell.child);
  return(E_SHELL_FAILED);
 }
 return(e_shell.status);
}

/**
 * e_system - Run a command the user watches on the console, the editor's
 * screen stepped aside, and wait for Return when it ends.
 * @plan: the command's start plan, judged and answered; @cn: the desktop.
 * Return: the command's wait status, or -1 when it could not be started.
 */
int e_system(struct WpeStartPlan *plan, ECNT *cn)
{
#if MOUSE
 int g[4];
#endif
 int ret;
 PIC *outp;

#if  MOUSE
 g[0] = 2;
 fk_mouse(g);
#endif
 outp = wpe_box_command_view(cn->fb->ws);
 fk_locate(0,0);
 fk_cursor(1);
 (*e_u_s_sys_ini)();
 ret = e_shell_run(plan, NULL);
 if (!WpeIsXwin())
 {
  printf("%s",e_msg[ERR_HITCR]);
  fflush(stdout);
  e_t_wait_for_enter_on_raw_terminal();
 }
 (*e_u_s_sys_end)();
 e_close_view(outp, 1);
 fk_cursor(0);
#if  MOUSE
 g[0] = 1;
 fk_mouse(g);
#endif
 return(ret);
}


/**
 * e_messages_bottom_margin - Rows left empty under the last line of a pane.
 * @visible_rows: the rows the window shows text on.
 *
 * A window that follows its output keeps the newest line a little above the
 * bottom edge, so the user sees where the text ends.  Whoever must know how
 * many rows the newest lines can really use (a question that has to be on the
 * screen whole) asks here, so the answer is the one the scroll applies.
 * Return: the empty rows, 0 for a window too short to spare any.
 */
int e_messages_bottom_margin(int visible_rows)
{
 return visible_rows > 4 ? 2 : 0;
}

/**
 * e_messages_scroll_to_bottom - Scroll Messages so the cursor and the waiting
 * lines below the output are in view.
 * @f: the Messages window.
 *
 * What the user sees while a build runs: the output's last rows and, under
 * them, the waiting lines.  A cursor at the end of the output counts the
 * rows of the foot with it, so the lines that say what waits are never
 * scrolled out of sight by the output above them.
 */
void e_messages_scroll_to_bottom(FENSTER *f)
{
 SCHIRM *s = e_window_screen(f);
 BUFFER *b = e_window_text(f);
 int visible_h = f->e.y - f->a.y - 1;
 int margin = e_messages_bottom_margin(visible_h);
 int foot = wpe_wait_foot_rows(b);
 int row = b->b.y;

 if (foot > 0 && row >= b->mxlines - 1 - foot)
  row = b->mxlines - 1;
 if (row >= s->c.y + visible_h - margin)
  s->c.y = row - visible_h + margin + 1;
 if (s->c.y < 0) s->c.y = 0;
}

/**
 * e_messages_rows_follow - Everybody who keeps the number of a row of
 * Messages learns where that row went.
 * @m: where the rows went.
 *
 * What the user gets: Enter, a double click and Alt-T go to the place the row
 * names, and a question keeps its rows and keys, at any width.  A new holder
 * of such a number is added here and nowhere else.
 */
static void e_messages_rows_follow(const WpeRowMap *m)
{
 int i;

 for (i = 0; i < err_num; i++)
 {
  err_li[i].y = e_buffer_row_followed(m, err_li[i].y);
  err_li[i].row = e_buffer_row_followed(m, err_li[i].row);
 }
 g_build_first_row = e_buffer_row_followed(m, g_build_first_row);
 g_build_words_first = e_buffer_row_followed(m, g_build_words_first);
 g_build.is = e_buffer_row_followed(m, g_build.is + 1) - 1;    /* the last row above the step's own */
 wpe_progrow_rows_follow(m);
 wpe_asktext_rows_follow(m);
#ifdef WPE_AI
 wpe_ai_rows_follow(m);
#endif
}

/**
 * e_messages_view_follow - Show after a wrap what the user was reading.
 * @f: the Messages window; @m: where the rows went; @at_end: the cursor was
 * at the end of the output.
 *
 * At the end he still sees the last rows; scrolled up, the line on top stays
 * on top.  In both no empty room is left under the last row.
 */
static void e_messages_view_follow(FENSTER *f, const WpeRowMap *m, int at_end)
{
 SCHIRM *s = e_window_screen(f);
 int shown = f->e.y - f->a.y - 1, lowest;

 s->c.y = e_buffer_row_followed(m, s->c.y);
 lowest = e_window_text(f)->mxlines - shown + e_messages_bottom_margin(shown);
 if (lowest < 0)
  lowest = 0;
 if (s->c.y > lowest)
  s->c.y = lowest;
 if (at_end)
  e_messages_scroll_to_bottom(f);
}

/* The text of Messages and the cells its lines were last wrapped for. */
static struct
{
 const BUFFER *b;
 int cols;
} g_messages_laid;

/**
 * e_messages_before_paint - Window @f is about to be drawn or written to:
 * when it is Messages and has another width than before, the editor's lines
 * in it are wrapped again.
 *
 * What the user gets: as in a terminal, a line is read whole at the width the
 * window has now, after the assistant's pane was docked or closed, a zoom, or
 * another size of the terminal.  At the same width nothing is done.  Without
 * memory the rows stay as they were until the next picture.
 */
void e_messages_before_paint(FENSTER *f)
{
 BUFFER *b;
 WpeRowMap map;
 int cols = NUM_COLS_ON_SCREEN - 1, before, at_end, r;

 if (e_window_pane(f) != WPE_PANE_MESSAGES)
  return;
 b = e_window_text(f);
 if (b == g_messages_laid.b && cols == g_messages_laid.cols)
  return;
 before = b->mxlines;
 at_end = b->b.y >= e_view_output_last(b);
 r = e_buffer_view_rewrap(b, cols, &map);
 if (r == E_BUFFER_NOMEM)
  return;
 g_messages_laid.b = b;
 g_messages_laid.cols = cols;
 if (r != 1)
  return;
 e_messages_rows_follow(&map);
 e_messages_view_follow(f, &map, at_end);
 free(map.to);
 wpe_ui_trace("messages wrapped at %d: %d rows, %d before", cols, b->mxlines, before);
}

static int e_p_message_now(char *str, FENSTER *f, int sw);

/**
 * e_d_p_message - Add a line to Messages, raising it if it is not open.
 * @str: the line; @f: a window of the desktop; @sw: 1 to bring Messages
 * forward, 0 to write in the background, E_MESSAGES_BEHIND to write in the
 * background and, when Messages has to be opened for the line, to open it
 * behind the window the user types in.
 *
 * The screen's owner decides (wpe_pmsg_say): said from the user's own key,
 * from a menu's chosen action or from a program's run it is drawn at once;
 * said while a box is drawn on the screen, from any caller, it waits, in
 * order, and is in Messages when the box closes.
 * Return: 0.
 */
int e_d_p_message(char *str, FENSTER *f, int sw)
{
 if (str[0] == '\0' || str[0] == '\n')
  return(0);
 wpe_pmsg_say(str, f, sw, e_p_message_now);
 return(0);
}

/**
 * e_d_p_message_behind - Add a line to Messages now, and stay where the user is.
 * @str: the line; @f: the window the user is in.
 *
 * What the user gets: a line they could not read in time (a box closed by
 * their next key) is in Messages, and Messages does not take the window or the
 * keys they are using: if writing it opened Messages on top, @f goes back on
 * top.  A user who is in Messages stays there: his source would take the
 * letters that follow the one that closed the box.  It is written at once, not kept for a later box, so it is there when
 * the key that closed the box is read.
 */
void e_d_p_message_behind(const char *str, FENSTER *f)
{
 ECNT *cn = f->ed;
 int in_messages = e_window_pane(f) == WPE_PANE_MESSAGES;

 e_p_message_now((char *)str, f, 0);
 if (!in_messages)
  e_build_return_to_source(cn);  /* a no-op repaint when Messages is not on top */
}

static int e_p_message_now(char *str, FENSTER *f, int sw)
{
 ECNT *cn = f->ed;
 BUFFER *b;
 SCHIRM *s;
 int i;

 if (str[0] == '\0' || str[0] == '\n')
  return(0);
 for (i = cn->mxedt; i > 0 && e_window_pane(cn->f[i]) != WPE_PANE_MESSAGES; i--)
  ;
 if (i == 0)
 {
  if (sw == E_MESSAGES_BEHIND)
   f = e_window_pane_open_behind(cn, WPE_PANE_MESSAGES);
  else
   f = e_window_pane_open(cn, WPE_PANE_MESSAGES);
  if (f == NULL)
   return(-1);
 }
 else
 {
  f = cn->f[i];
  e_position_messages_window(f, cn);
 }
 e_messages_before_paint(f);

/* b - buffer */
 b = e_window_text(f);

/* s - content of window */
 s = e_window_screen(f);

 /* Max. Columns may be more than the window shows: the end of such a row,
    the reason after a long path, would stand out of sight. */
 e_view_append_wrapped(b, str, NUM_COLS_ON_SCREEN - 1);

 e_view_cursor_to_output_end(b);
 e_messages_scroll_to_bottom(f);

 if (sw && sw != E_MESSAGES_BEHIND)
  e_rep_win_tree(cn);
 else
 {
  /* Show just this window: async writers (LSP fd-loop callbacks, the
     debugger's notices) call us with sw=0 from outside the input loop, so
     without a paint here the line is invisible until the next keystroke.
     Messages under a zoomed window stays under it. */
  e_window_show_written(f);
 }
 return(0);
}

/* What the screen's owner calls a line written to an engine window while a
   box kept it from being drawn. */
#define E_VIEW_LINE_WHAT "a line written to a report window"

/**
 * e_view_line_find - Is @data still one of the desk's windows?
 * @data: the window a kept paint was asked for.
 * Return: the window, or NULL when it closed meanwhile.
 */
static FENSTER *e_view_line_find(void *data)
{
 if (!WpeEditor)
  return NULL;
 if (!e_window_is_open(WpeEditor, (FENSTER *)data))
  return NULL;
 return (FENSTER *)data;
}

/**
 * e_view_line_replay_window - Draw the window a new line was written to.
 * @data: the window.
 *
 * Run by the screen's owner when nothing is in the way: at once, or after the
 * box that was open when the line came has closed.
 */
static void e_view_line_replay_window(void *data)
{
 FENSTER *wf = e_view_line_find(data);

 if (!wf)
  return;
 e_window_show_written(wf);
}

/**
 * e_view_line_replay_desk - Draw the whole desk after a line was written to
 * one of its windows.
 * @data: the window.
 */
static void e_view_line_replay_desk(void *data)
{
 FENSTER *wf = e_view_line_find(data);

 if (!wf)
  return;
 e_rep_win_tree(wf->ed);
}

/**
 * e_view_append_line - Write one line at the end of a window the editor
 * writes itself, and show it.
 * @wf: the window; @str: the line, an empty one is ignored; @sw: 1 to
 * repaint the whole desk and surface the window, 0 to repaint only it.
 * Return: 0.
 *
 * What the user gets: the language server's Doctor report and the assistant's
 * lines come into their own window as they are written, scrolled to the end,
 * without a key of the user's; the window that is asked is the one written, so
 * a file of the user's that carries the same name is never written to.  The
 * text is always written; while a box owns the screen it is drawn when the
 * box closes, so a line that arrives never lands over a question.
 */
int e_view_append_line(FENSTER *wf, char *str, int sw)
{
 BUFFER *b;

 if (str[0] == '\0')
  return(0);
 b = e_window_text(wf);
 e_view_append_wrapped(b, str, E_EOL_MAX_COLUMNS);
 e_view_cursor_to_output_end(b);
 e_messages_scroll_to_bottom(wf);
 if (sw)
  wpe_paint_request(e_view_line_replay_desk, wf, E_VIEW_LINE_WHAT);
 else
  wpe_paint_request(e_view_line_replay_window, wf, E_VIEW_LINE_WHAT);
 return(0);
}

/**
 * e_d_p_named - Append a line to a report window named by its label,
 * opening it the first time.
 * @winname: the label; @str: the line; @f: any window of the desk; @sw: as
 * e_view_append_line.
 * Return: 0, or -1 when the window could not be opened.
 *
 * What the user gets: a dedicated "Metals Doctor" window, so the server's
 * Doctor report does not pollute Messages.  A report is found by being one,
 * never by its label alone, so a file of the user's of the same name is a
 * file and stays untouched.  Unlike Messages it is a plain window without a
 * dock.
 */
int e_d_p_named(char *winname, char *str, FENSTER *f, int sw)
{
 FENSTER *wf;

 if (str[0] == '\0')
  return(0);
 wf = e_window_view_open(f->ed, WPE_PANE_REPORT, winname, NULL);
 if (wf == NULL)
  return(-1);
 return(e_view_append_line(wf, str, sw));
}

#if MOUSE
/* The last press on a Messages row: which window, which row, and when. */
static struct {
 FENSTER *f;
 int row;
 EClickWhen when;
} g_msg_press;

/**
 * e_msg_row_at_mouse - The Messages row under the pointer.
 * @f: the Messages window.
 * Return: the row, clamped to the rows the buffer has.
 */
static int e_msg_row_at_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 int row = e_mouse.y - f->a.y + e_window_screen(f)->c.y - 1;

 if (row >= e_window_text(f)->mxlines)
  row = e_window_text(f)->mxlines - 1;
 if (row < 0)
  row = 0;
 return(row);
}

/**
 * e_msg_press - Note a press on a Messages row; is it the second of a
 * double click?
 * @f: the Messages window; @row: the row pressed.
 *
 * Called for the press that brings Messages to the front as well, so a
 * double click from the source window jumps like one inside Messages.
 * Return: 1 for the second press of a double click on the same row.
 */
static int e_msg_press(FENSTER *f, int row)
{
 extern struct mouse e_mouse;
 int second = (g_msg_press.f == f && g_msg_press.row == row &&
               e_click_same_run(&g_msg_press.when, &e_mouse.when));

 g_msg_press.f = f;
 g_msg_press.row = row;
 g_msg_press.when = e_mouse.when;
 if (second)
  g_msg_press.f = NULL;     /* a third press starts a new click */
 return(second);
}

/**
 * e_d_note_messages_focus_click - The press that brings Messages to the
 * front counts as the first click of a double click on its row.
 * @f: the window that was clicked.
 */
void e_d_note_messages_focus_click(FENSTER *f)
{
 if (!f || e_window_pane(f) != WPE_PANE_MESSAGES)
  return;
 e_msg_press(f, e_msg_row_at_mouse(f));
}

/**
 * e_msg_car_mouse - A click in Messages: one click puts its cursor on the
 * row, a double click jumps to the place the row names, like Enter.
 * @f: the Messages window, on top.
 * Return: WPE_CR for a double click, else 0.
 */
static int e_msg_car_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 BUFFER *b = e_window_text(f);
 int row = e_msg_row_at_mouse(f);

 e_buffer_cursor_set_col(b, row, e_mouse.x - f->a.x + e_window_screen(f)->c.x - 1);
 if (e_msg_press(f, row))
  return(WPE_CR);
 return(0);
}

int e_d_car_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 BUFFER *b = e_window_text(f->ed->f[f->ed->mxedt]);
 SCHIRM *s = e_window_screen(f->ed->f[f->ed->mxedt]);

 if (e_window_pane(f) == WPE_PANE_MESSAGES)
  return(e_msg_car_mouse(f));
 if (e_mouse.y-f->a.y+s->c.y-1 == b->b.y)
  return(WPE_CR);
 else
 {
  e_buffer_cursor_set_col(b, e_mouse.y-f->a.y+s->c.y-1,
                          e_mouse.x-f->a.x+s->c.x-1);
 }
 return(0);
}
#endif

/**
 * e_msg_window_closing - Forget the Messages row click when its window ends.
 * @f: the window that is ending.
 *
 * What the user gets: a click in a newly opened Messages window is never
 * paired with a click in the window that used to occupy the same address.
 */
void e_msg_window_closing(FENSTER *f)
{
#if MOUSE
 if (g_msg_press.f == f)
  g_msg_press.f = NULL;
#else
 (void)f;
#endif
}

/**
 * e_messages_return - Esc in Messages: back to the window the user came
 * from, its cursor where it was left.
 * @f: the window on top.
 *
 * Borland's Messages window let go the same way; before this Esc did
 * nothing there and the user had to find the source window with F6.
 * Return: 1 when Esc was taken, 0 when @f is not Messages or no other
 * window is open.
 */
int e_messages_return(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;

 if (e_window_pane(f) != WPE_PANE_MESSAGES || f != cn->f[cn->mxedt])
  return(0);
 for (i = cn->mxedt - 1; i > 0; i--)
  if (DTMD_ISTEXT(cn->f[i]->dtmd) &&
      e_window_pane(cn->f[i]) != WPE_PANE_MESSAGES)
   break;
 if (i <= 0)
  return(0);
 e_switch_window(cn->edt[i], f);
 return(1);
}

/* What the plan and the question of Execute Make call it. */
#define E_MAKE_WHAT_ASKED "make arguments"
#define E_MAKE_SAY_FOLDER "-w"

/**
 * e_make_keeps_folders - Must make be asked for the folders it works in?
 *
 * The jump to an error reads them, so that of two files of one name the one
 * the compiler meant is opened.
 */
static int e_make_keeps_folders(void)
{
 return(WPE_PLATFORM_MAKE_KEEPS_FOLDERS ||
        wpe_test_fault_count(WPE_TEST_FAULT_MAKE_KEEPS_FOLDERS) != 0);
}

/**
 * e_make_plan_make - The plan of Execute Make.
 * @f: the active window; @args: the Arguments make gets; @own: 1 when they
 * are the user's own.
 *
 * The question for the folders stands before the Arguments, so a
 * --no-print-directory among them still has the last word.
 *
 * make runs in the active file's folder (the project's, when one is open)
 * and runs the folder's Makefile, which the box says.  The user's own
 * Arguments are options of his; a folder's are its text, shown and asked
 * about once.
 * Return: the plan, or NULL out of memory.
 */
static WpeStartPlan *e_make_plan_make(FENSTER *f, const char *args, int own)
{
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_MAKE, E_MAKE_PROGRAM);
 int from = WPE_FROM_USER;
 char *dir;

 if (!plan)
  return(NULL);
 if (e_opt_start_folder())
  wpe_startplan_set_file(plan, E_STARTCMD_XWPERC, e_opt_start_folder());
 dir = e_build_dir(f);
 wpe_startplan_set_cwd(plan, dir ? dir : E_RUN_HERE);
 if (dir)
  FREE(dir);
 wpe_startplan_word(plan, E_MAKE_PROGRAM, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL);
 if (e_make_keeps_folders())
  wpe_startplan_word(plan, E_MAKE_SAY_FOLDER, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 if (!own)
  from = e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, E_ARGS_KEY, args);
 if (from == WPE_FROM_FOLDER)
  e_args_plan_words(plan, args, WPE_WORD_TEXT);
 else
  wpe_startplan_words(plan, args, WPE_WORD_OPTION, WPE_FROM_USER, E_ARGS_SOURCE);
 plan->honest = 1;
 return(plan);
}

/**
 * e_make_shown - make and its Arguments, as the box shows them.
 * @args: the Arguments.
 * Return: the malloc'd text.
 */
static char *e_make_shown(const char *args)
{
 char *text = e_prog_text_add(NULL, E_MAKE_PROGRAM);

 if (e_make_keeps_folders())
  text = e_prog_text_add(text, E_MAKE_SAY_FOLDER);
 text = e_prog_text_add(text, args);
 if (!text)
  text = WpeStrdup(E_MAKE_PROGRAM);
 return(text);
}

/**
 * e_make_plan_approve - Judge Execute Make's plan, and ask when a
 * start-folder xwperc set the Arguments make gets.
 * @f: the active window.
 *
 * The plan becomes the build's plan, so make starts through it like every
 * step of a build.  "Use mine" runs make with the user's own Arguments.
 * Return: 0 to run make, -1 when nothing runs.
 */
static int e_make_plan_approve(FENSTER *f)
{
 const char *own_args = e_opt_own_value(E_ARGS_KEY);
 char *shown, *own_shown = NULL;
 E_STARTPLAN_SHOW show;
 int verdict;

 e_build_plan_drop();
 if (!(e_build_plan = e_make_plan_make(f, e_prog.arguments, 0)))
  return(-1);
 if (e_opt_start_folder())
 {
  wpe_startplan_set_own(e_build_plan, e_make_plan_make(f, own_args, 1));
  own_shown = e_make_shown(own_args);
 }
 shown = e_make_shown(e_prog.arguments);
 show.who = E_STARTCMD_XWPERC_WHO;
 show.what = E_MAKE_WHAT_ASKED;
 show.shown = shown ? shown : "";
 show.own = own_shown;
 verdict = e_startplan_approve(f, e_build_plan, &show);
 if (shown) FREE(shown);
 if (own_shown) FREE(own_shown);
 if (verdict == WPE_STARTCMD_CANCEL || !wpe_startplan_running(e_build_plan))
  return(-1);
 return(0);
}

/**
 * e_make_start - Start make through the build's plan, with the words of
 * the plan that runs (the user's own after "Use mine").
 * @f: Messages.
 * Return: 1 when it runs, 0 when it did not start.
 */
static int e_make_start(FENSTER *f)
{
 char **argv = wpe_startplan_argv(e_build_plan);
 int file;

 if (!argv)
  return(0);
 file = e_exec_planned(f, argv);
 free(argv);
 return(file);
}

int e_exec_make(FENSTER *f)
{
 ECNT *cn = f->ed;
 char saved_cwd[WPE_PATH_SIZE];
 int i, file, cwd_changed;

 if (e_build_window_silent(f) || e_build_chain_begin(f, NULL, NULL))
  return(-1);
 if (e_make_plan_approve(f))
 {
  e_build_chain_end(f, WPE_ESC, NULL);
  return(WPE_ESC);
 }
 WpeMouseChangeShape(WpeWorkingShape);
 efildes[0] = efildes[1] = -1;
 wfildes[0] = wfildes[1] = -1;
 /* Capture the active file's directory BEFORE e_new_message makes Messages the
    top window -- after that cn->f[cn->mxedt]->dirct is the Messages dir.  make
    itself runs in the plan's folder, the same one; the editor's own folder
    follows it so Messages finds the files make names. */
 cwd_changed = e_build_pushd(f, saved_cwd, sizeof(saved_cwd));
 for (i = cn->mxedt; i > 0; i--)
  if (cn->f[i] && (e_window_title_is(cn->f[i], "Makefile") ||
                   e_window_title_is(cn->f[i], "makefile")))
  {
   e_switch_window(cn->edt[i], cn->f[cn->mxedt]);
   if (!e_build_saved(cn->f[cn->mxedt]))
   {
    if (cwd_changed)
     e_build_popd(saved_cwd);
    WpeMouseRestoreShape();
    e_build_chain_end(f, WPE_ESC, NULL);
    return(WPE_ESC);
   }
   break;
  }
 if (e_new_message(f))
 {
  if (cwd_changed)
   e_build_popd(saved_cwd);
  WpeMouseRestoreShape();
  e_build_chain_end(f, WPE_ESC, NULL);
  return(WPE_ESC);
 }
 f = cn->f[cn->mxedt];
 e_sys_ini();
 e_p_set_compiled_source(NULL);
 if (e_s_prog.compiler)
  FREE(e_s_prog.compiler);
 e_s_prog.compiler = WpeStrdup(E_MAKE_PROGRAM);
 if ((file = e_make_start(f)) == 0)
 {
  e_sys_end();
  if (cwd_changed)
   e_build_popd(saved_cwd);
  WpeMouseRestoreShape();
  e_build_chain_end(f, WPE_ESC, NULL);
  return(WPE_ESC);
 }
 e_sys_end();
 e_p_exec(f, NULL, e_build_chain_end, NULL);
 if (cwd_changed)
  e_build_popd(saved_cwd);
 WpeMouseRestoreShape();
 return(0);
}

/* What a shell script's Run is called in its key and its question. */
#define E_RUN_SH_SUFFIX     ".sh"
#define E_RUN_SH_NAME       "sh"
#define E_RUN_SH_WHAT_ASKED "script's arguments"

/**
 * e_run_sh_plan_make - The plan of Run on a shell script.
 * @f: the script's window; @args: the Arguments; @own: 1 when they are the
 * user's own.
 *
 * The script runs in its own folder as "./name.sh", the "$1" of a shell
 * line, so a script named "a';touch x;'.sh" is only ever that file; the
 * user's own Arguments follow as his shell text, a folder's as words, shown
 * and asked about once.
 * Return: the plan, or NULL when the name does not fit or out of memory.
 */
static WpeStartPlan *e_run_sh_plan_make(FENSTER *f, const char *args, int own)
{
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_SCRIPT, E_RUN_SH_NAME);
 e_run_values v;
 char path[WPE_PATH_SIZE];
 int from = WPE_FROM_USER, args_as_text;
 char *line;

 if (!plan)
  return(NULL);
 if (e_opt_start_folder())
  wpe_startplan_set_file(plan, E_STARTCMD_XWPERC, e_opt_start_folder());
 wpe_startplan_set_cwd(plan, f->dirct && f->dirct[0] ? f->dirct : E_RUN_HERE);
 if (!own)
  from = e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, E_ARGS_KEY, args);
 args_as_text = args && args[0] && from == WPE_FROM_USER;
 memset(&v, 0, sizeof v);
 v.args = args;
 line = e_run_line(&v, args_as_text);
 wpe_startplan_shell(plan, line ? line : "", WPE_FROM_USER, NULL);
 if (line)
  FREE(line);
 if (wpe_startplan_operand(path, sizeof path, E_RUN_HERE, f->datnam))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 wpe_startplan_word(plan, path, WPE_WORD_OPERAND, WPE_FROM_USER, E_RUN_SRC_WINDOW);
 wpe_startplan_path(plan, path, WPE_PATH_INPUT, WPE_FROM_USER, E_RUN_SRC_WINDOW, NULL);
 if (!args_as_text && args && args[0])
  e_args_plan_words(plan, args, WPE_WORD_TEXT);
 plan->honest = 1;
 return(plan);
}

/**
 * e_run_sh_plan_approve - Judge the plan of Run on a shell script, and ask
 * when a start-folder xwperc set its Arguments.
 * @f: the script's window.
 * Return: the answered plan (the caller frees it), or NULL when nothing runs.
 */
static WpeStartPlan *e_run_sh_plan_approve(FENSTER *f)
{
 const char *own_args = e_opt_own_value(E_ARGS_KEY);
 char *shown, *own_shown = NULL;
 E_STARTPLAN_SHOW show;
 WpeStartPlan *plan;
 int verdict;

 if (!(plan = e_run_sh_plan_make(f, e_prog.arguments, 0)))
  return(NULL);
 shown = e_prog_text_add(e_prog_text_add(NULL, f->datnam), e_prog.arguments);
 if (e_opt_start_folder())
 {
  wpe_startplan_set_own(plan, e_run_sh_plan_make(f, own_args, 1));
  own_shown = e_prog_text_add(e_prog_text_add(NULL, f->datnam), own_args);
 }
 show.who = E_STARTCMD_XWPERC_WHO;
 show.what = E_RUN_SH_WHAT_ASKED;
 show.shown = shown ? shown : "";
 show.own = own_shown;
 verdict = e_startplan_approve(f, plan, &show);
 if (shown) FREE(shown);
 if (own_shown) FREE(own_shown);
 if (verdict == WPE_STARTCMD_CANCEL || !wpe_startplan_running(plan))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 return(plan);
}

/**
 * e_run_sh_make_runnable - Make the script executable on disk.
 * @f: the script's window.
 *
 * The window's executable bit reaches the disk only on save, so a freshly
 * opened unmodified script would not run as "./name.sh".  The bit is added
 * by the mode owner to the file it opens, with the special bits the script
 * had, as the save keeps them; a file that took the script's name after the
 * window read it (an editor that saves by renaming, say) is not touched, so
 * Run never makes someone else's file executable.  A script the user cannot chmod fails to run with
 * its own message.
 */
static void e_run_sh_make_runnable(FENSTER *f)
{
 char *full = e_mkfilename(f->dirct, f->datnam);
 WpeModeKept kept;

 if (!full)
  return;
 (void)wpe_write_add_perm(full, &f->file_id, S_IXUSR, &kept);
 FREE(full);
}

/**
 * e_run_sh - Ctrl-F9 on a shell script: run it, in its own folder, where
 * the user watches it.
 * @f: the window.
 * Return: 1 when the window is no script (Run goes on to build), else 0.
 */
int e_run_sh(FENSTER *f)
{
 WpeStartPlan *plan;

 if (!e_window_title_ends_with(f, E_RUN_SH_SUFFIX))
  return(1);
 if (e_build_window_silent(f))
  return(0);

 WpeMouseChangeShape(WpeWorkingShape);
 f->filemode |= 0100;
 if (f->save && !e_build_saved(f))
 {
  WpeMouseRestoreShape();
  return(0);
 }
 e_run_sh_make_runnable(f);
 if ((plan = e_run_sh_plan_approve(f)) != NULL)
 {
#ifndef NO_XWINDOWS
  if (WpeIsXwin())
   (*e_u_system)(plan);
  else
#endif
   e_system(plan, f->ed);
  wpe_startplan_free(plan);
 }
 WpeMouseRestoreShape();
 return(0);
}

/*  new project   */

/* A project file's variable: its name, its value as the build uses it, and
   its value as the file writes it (the box shows both). */
struct proj_var {  char *var, *string, *raw;  }  **p_v = NULL;
int p_v_n = 0;

/**
 * e_prj_var_value - The value a $(NAME) in a project file stands for.
 * @var: the name; @before: how many of the project's variables are read
 * so far (only those can be named).
 *
 * The project's own variables come first.  From the editor's environment a
 * project file may take only where the user is (HOME, USER, LOGNAME, PWD,
 * TMPDIR), never a key or a token he holds, which would otherwise reach
 * the compiler's command line, the question's box and the object file.
 * Return: the value, or NULL when the name is not one a project may use.
 */
static char *e_prj_var_value(const char *var, int before)
{
 int k;

 for (k = 0; k < before; k++)
  if (!strcmp(p_v[k]->var, var))
   return(p_v[k]->string);
 if (!wpe_startplan_env_name_allowed(var))
  return(NULL);
 return(getenv(var));
}

/**
 * e_prj_var_refused - Is $(NAME) one a project file may not expand at all?
 * @var: the name; @before: as e_prj_var_value.
 * Return: 1 for a name that is neither the project's own variable nor one
 * the environment may give it: it stays as written, so the box shows it.
 */
static int e_prj_var_refused(const char *var, int before)
{
 int k;

 for (k = 0; k < before; k++)
  if (!strcmp(p_v[k]->var, var))
   return(0);
 return(getenv(var) != NULL && !wpe_startplan_env_name_allowed(var));
}


char *e_interpr_var(char *string)
{
 int i, j;

 for (i = 0; string[i]; i++)
 {
  if (string[i] == '\\') 
   for (j = i; (string[j] = string[j+1]) != '\0'; j++)
    ;
  else if (string[i] == '\'' || string[i] == '\"')
  {
   for(j = i; (string[j] = string[j+1]) != '\0'; j++)
    ;
   i--;
  }
 }
 return(string);
}

char *e_expand_var(char *string, FENSTER *f)
{
 int i, j = 0, k, len, kl = 0;
 char *var = NULL, *v_string, *tmp;

 for (i = 0; string[i]; i++)
 {
  if (string[i] == '\'' && (!i || string[i-1] != '\\'))
  {
   kl = kl ? 0 : 1;
   for (j = i; (string[j] = string[j+1]) != '\0'; j++);
   i--;
   continue;
  }
  if (string[i] == '\\' && (string[i+1] == 'n' || string[i+1] == 'r'))
  {
   string[i] = string[i+1] == 'n' ? '\n' : '\r';
   for (j = i+1; (string[j] = string[j+1]) != '\0'; j++);
   continue;
  }
  if (string[i] == '$' && !kl && (!i || string[i-1] != '\\'))
  {
   if (string[i+1] == '(')
   {
    for (j = i+2; string[j] && string[j] != ')'; j++);
    if (!string[j]) continue;
   }
   else if (string[i+1] == '{')
   {
    for (j = i+2; string[j] && string[j] != '}'; j++);
    if (!string[j]) continue;
   }
   if (string[i+1] == '(' || string[i+1] == '{')
   {
    if (!(var = MALLOC((j-i-1) * sizeof(char))))
    {
     e_error(e_msg[ERR_LOWMEM], 0, f->fb);
     return(string);
    }
    for (k = i+2; k < j; k++) var[k-i-2] = string[k];
    var[k-i-2] = '\0';
   }
   else
   {
    if (!(var = MALLOC(2 * sizeof(char))))
    {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(string);  }
    var[0] = string[i+1];  var[1] = '\0';
   }
   if (e_prj_var_refused(var, p_v_n - 1))
   {
    FREE(var);
    continue;                        /* left as written: the box shows the name */
   }
   v_string = e_prj_var_value(var, p_v_n - 1);
   if (string[i+1] == '(' || string[i+1] == '{') len = (j-i+1);
   else len = 2;
   if (!v_string)
   {
    for(k = i; (string[k] = string[k+len]) != '\0'; k++);
    if (!(string = REALLOC(tmp = string, (strlen(string) + 1) * sizeof(char))))
    {  FREE(var);  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(tmp);  }
   }
   else
   {
    len = strlen(v_string) - len;
    if (len >= 0)
    {
     if (!(string = REALLOC(tmp = string, (k = strlen(string) + len + 1) * sizeof(char))))
     {  FREE(var);  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(tmp);  }
     for (k--; k > j + len; k--) string[k] = string[k-len];
     for (k = i; v_string[k-i]; k++) string[k] = v_string[k-i];
    }
    else
    {
     for (k = i; (string[k] = string[k-len]) != '\0'; k++);
     for (k = i; v_string[k-i]; k++) string[k] = v_string[k-i];
     if (!(string = REALLOC(tmp = string, (strlen(string) + 1) * sizeof(char))))
     {  FREE(var);  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(tmp);  }
    }
   }
   FREE(var);
  }
 }
 return(string);
}

/**
 * e_prj_skip_comment_rest - Skip what is left of a comment line of a
 * project file.
 * @fp: the file; @str: the part of the line already read, in a buffer of
 * 256 bytes.
 *
 * A project file whose last line is a comment with no line end is read to
 * its end: the skip stops at the end of the file and does not wait for a
 * line end that never comes.
 */
static void e_prj_skip_comment_rest(FILE *fp, char *str)
{
 while (str[0] && str[strlen(str) - 1] != '\n')
 {
  if (e_prj_fgets(str, 256, fp) == NULL)
   return;
 }
}

/* How many lines with a NUL byte the project reads left out since the last
   report: the line is cut by length, so a NUL ends nothing early and
   overflows nothing, and the user is told once the project is read. */
static int e_prj_nul_lines;

/* The project the user was told of a NUL line in: said once per project, not
   at each read of it (Add reads the project again), until another is opened. */
static char e_prj_nul_told[WPE_PATH_SIZE];

/**
 * e_prj_fgets - Read one line of a project file, or the first @size - 1 bytes of it.
 * @buf: the room; @size: its size; @fp: the file.
 * Return: @buf, or NULL at the end of the file.
 *
 * The one reader of every loop that reads a project file.  What the user
 * gets: a file saved with CR LF line ends keeps its settings, because the CR
 * is taken off at the end of the LINE (whether the pair falls inside one read
 * or across two), never inside a value; and a line that holds a NUL byte is
 * left out whole and counted (e_prj_nul_lines), because a NUL would end the
 * text early in every function that reads it as a string.
 */
static char *e_prj_fgets(char *buf, int size, FILE *fp)
{
 int n, c, nul;

 for (;;)
 {
  n = 0;
  nul = 0;
  while (n < size - 1 && (c = getc(fp)) != EOF)
  {
   if (c == '\0') nul = 1;
   buf[n++] = (char)c;
   if (c == '\n') break;
  }
  if (n == 0) return(NULL);
  buf[n] = '\0';
  if (nul)
  {
   e_prj_nul_lines++;
   if (buf[n - 1] != '\n')
    while ((c = getc(fp)) != EOF && c != '\n')
     ;
   continue;
  }
  if (buf[n - 1] == '\r' && n < size)
  {
   c = getc(fp);
   if (c == '\n') buf[n - 1] = '\n';
   else if (c != EOF) ungetc(c, fp);
  }
  else if (n >= 2 && buf[n - 1] == '\n' && buf[n - 2] == '\r')
  {
   buf[n - 2] = '\n';
   buf[n - 1] = '\0';
  }
  return(buf);
 }
}

/**
 * e_prj_value_wants_more - Does a project value go on in the next read?
 * @value: the value read so far, its newline (if any) still on.
 *
 * A value goes on when its line ended in a backslash before the newline,
 * or when the read stopped before the newline because the line was longer
 * than one read.  A value with no newline at the end of the file, or an
 * empty one, is whole: the next read finds nothing and the value is kept as
 * it stands.
 * Return: 1 when the next read belongs to this value, 0 when it is whole.
 */
static int e_prj_value_wants_more(const char *value)
{
 size_t n = strlen(value);

 if (n == 0)
  return 0;
 if (value[n - 1] != '\n')
  return 1;
 return n >= 2 && value[n - 2] == '\\';
}

/**
 * e_prj_value_drop_continuation - Take the backslash and newline off a value
 * that goes on in the next line, so the lines join with nothing between them.
 * @value: a value e_prj_value_wants_more said goes on.
 */
static void e_prj_value_drop_continuation(char *value)
{
 size_t n = strlen(value);

 if (n >= 2 && value[n - 1] == '\n' && value[n - 2] == '\\')
  value[n - 2] = '\0';
}

/**
 * e_prj_value_drop_newline - Take the line's newline off a whole value.
 * @value: the value as read.
 *
 * Only a newline goes: the last line of a project saved without one keeps
 * its last character (FILES=alpha.c lists alpha.c, not alpha.).
 */
static void e_prj_value_drop_newline(char *value)
{
 size_t n = strlen(value);

 if (n > 0 && value[n - 1] == '\n')
  value[n - 1] = '\0';
}

/**
 * e_prj_line_skip - Read past the rest of a line that goes on.
 * @str: its first read, in a buffer of 256 bytes, which the later reads fill; @fp: the project file.
 *
 * A backslash that ends one read and a newline that is the whole next one are
 * one line end, wherever the read was cut.
 * Return: @str, or NULL when the file ended first.
 */
static char *e_prj_line_skip(char *str, FILE *fp)
{
 int slash = 0;

 while (e_prj_value_wants_more(str) || (slash && str[0] == '\n'))
 {
  slash = str[strlen(str) - 1] == '\\';
  if (e_prj_fgets(str, 256, fp) == NULL)
   return(NULL);
 }
 return(str);
}

/**
 * e_prj_line_whole - Read the rest of a line that goes on, however long it is.
 * @line: its beginning, allocated; @fp: the project file; @join: 1 to take the
 * backslash and newline between two lines off, 0 to keep them (a shell reads them).
 *
 * What the user gets: an install line longer than one read keeps every one of
 * its characters.
 * Return: the line, allocated, or NULL when memory ran out (@line is freed).
 */
static char *e_prj_line_whole(char *line, FILE *fp, int join)
{
 char text[256], *more;
 size_t have, add;

 while (e_prj_value_wants_more(line) && e_prj_fgets(text, sizeof text, fp))
 {
  if (join)
   e_prj_value_drop_continuation(line);
  have = strlen(line);
  add = strlen(text);
  more = REALLOC(line, have + add + 1);
  if (more == NULL)
  {
   FREE(line);
   return(NULL);
  }
  line = more;
  memcpy(line + have, text, add + 1);
 }
 return(line);
}

/**
 * e_prj_parse_vars - Read the variables of a project stream into p_v.
 * @f: a window of the desktop; @fp: the project's bytes, open and at their
 * start (the caller closes it).
 * Return: 0 when read, or E_PRJ_READ_LOWMEM when memory ran out (the box was
 * already shown).
 *
 * The one parse of the project's variables.  It reads the stream it is given
 * and opens nothing, so the caller that read the project once asks the user
 * about the file once and parses that object, not a second open of the name.
 */
static int e_prj_parse_vars(FENSTER *f, FILE *fp)
{
 struct proj_var **tmp;
 char str[256], *sp1, *sp2, *stmp;
 int i;

 if (p_v)
 {
  for (i = 0; i < p_v_n; i++)
  {
   if (p_v[i])
   {
    if (p_v[i]->var) FREE(p_v[i]->var);
    if (p_v[i]->string) FREE(p_v[i]->string);
    if (p_v[i]->raw) FREE(p_v[i]->raw);
    FREE(p_v[i]);
   }
  }
  FREE(p_v);
 }
 p_v_n = 0;
 if (!(p_v = MALLOC(sizeof(struct proj_var *))))
 {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);  }
 e_prj_nul_lines = 0;
 while (e_prj_fgets(str, 256, fp))
 {
  for (i = 0; isspace(str[i]); i++);
  if (!str[i]) continue;
  else if (str[i] == '#')
  {
   e_prj_skip_comment_rest(fp, str);
   continue;
  }
  sp1 = str + i;
  sp2 = strchr(sp1, '=');
  if (sp2 == NULL) continue;
  for (stmp = sp1; !((isspace(*stmp)) || (*stmp == '=')) && *stmp; stmp++)
   ;
  *stmp = 0;
  for (sp2++; isspace(*sp2) && *sp2 != '\n'; sp2++);
  p_v_n++;
  if (!(p_v = REALLOC(tmp = p_v, sizeof(struct proj_var *) * p_v_n)))
  {  p_v = tmp;  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);  }
  if (!(p_v[p_v_n-1] = MALLOC(sizeof(struct proj_var))))
  {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);  }
  p_v[p_v_n-1]->raw = NULL;
  if (!(p_v[p_v_n-1]->var = MALLOC((strlen(sp1)+1) * sizeof(char))))
  {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);  }
  strcpy(p_v[p_v_n-1]->var, sp1);
  if (!(p_v[p_v_n-1]->string = MALLOC((strlen(sp2)+1) * sizeof(char))))
  {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);  }
  strcpy(p_v[p_v_n-1]->string, sp2);
  while (e_prj_value_wants_more(p_v[p_v_n-1]->string))
  {
   e_prj_value_drop_continuation(p_v[p_v_n-1]->string);
   if (!e_prj_fgets(str, 256, fp)) break;
   if (!(p_v[p_v_n-1]->string = REALLOC(stmp = p_v[p_v_n-1]->string,
		(strlen(p_v[p_v_n-1]->string)+strlen(str)+1) * sizeof(char))))
   {
    p_v[p_v_n-1]->string = stmp;
    e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(E_PRJ_READ_LOWMEM);
   }
   strcat(p_v[p_v_n-1]->string, str);
  }
  e_prj_value_drop_newline(p_v[p_v_n-1]->string);
  for (i = 0; p_v[p_v_n-1]->string[i]; i++)
   if (p_v[p_v_n-1]->string[i] == '\t') p_v[p_v_n-1]->string[i] = ' ';
  p_v[p_v_n-1]->raw = WpeStrdup(p_v[p_v_n-1]->string);
  p_v[p_v_n-1]->string = e_expand_var(p_v[p_v_n-1]->string, f);
 }
 if (e_prj_nul_lines > 0)
 {
  if (strcmp(e_prj_nul_told, e_prog.project) != 0)
  {
   e_message(0, "The project file holds a line with a NUL byte. The line was left out.", f);
   wpe_fmt_shown(e_prj_nul_told, WPE_FMT_ARRAY_SIZE(e_prj_nul_told), "%s", e_prog.project);
  }
  e_prj_nul_lines = 0;
 }
 return(0);
}

/**
 * e_read_var - Read the open project's variables into p_v.
 * @f: a window of the desktop; @why: receives the refusal, or NULL.
 * Return: 0 when read; E_PRJ_READ_NOT_OPENED when the project was not read (a
 * pipe or a device under the name, a file over the project bound, the
 * system's refusal, or another file than the one the editor read, which the
 * user was asked about and left alone: @why says which); or
 * E_PRJ_READ_LOWMEM when memory ran out (the box was already shown).
 *
 * A caller that tells the user the file was not opened hands @why to
 * e_prj_say_not_opened, so the box carries the real reason, and says nothing
 * for a file the user was asked about.
 */
int e_read_var(FENSTER *f, WpeReadOutcome *why)
{
 FILE *fp;
 int ret;
 WpeReadOutcome refused;

 if ((fp = e_prj_read_open(f, &refused, NULL)) == NULL)
 {
  if (why) *why = refused;
  return(E_PRJ_READ_NOT_OPENED);
 }
 ret = e_prj_parse_vars(f, fp);
 fclose(fp);
 return(ret);
}

static int e_install_run(FENSTER *f, int ask_only);

/**
 * e_install_ask_first - Show the project's install lines before the build.
 * @f: the source window.
 * Return: 0 to build, -1 when the user said no.
 */
static int e_install_ask_first(FENSTER *f)
{
 if (e_install_run(f, 1) == WPE_ESC)
  return(-1);
 return(0);
}

/**
 * e_install_after_make - The build of Install has ended: run the project's
 * install commands if it succeeded.
 * @f: the top window; @result: the build's result; @data: unused.
 */
static void e_install_after_make(FENSTER *f, int result, void *data)
{
 (void)data;
 if (result)
  return;
 e_install_run(f, 0);
}

/**
 * e_install - Alt-L: build in the background, then install the project.
 */
int e_install(FENSTER *f)
{
 return(e_p_make_then(f, e_install_ask_first, e_install_after_make, NULL));
}

/* The "install:" lines of a project, each expanded, in order. */
typedef struct {
 char **line;
 int n;
} e_install_list;

/* What the question calls a project's install lines, and their key. */
#define E_INSTALL_WHAT "install commands"
#define E_INSTALL_WHO  "The project file"


/**
 * e_install_add - Append an install line, taking it.
 * Return: 0, or -1 out of memory (the line is then freed).
 */
static int e_install_add(e_install_list *l, char *text)
{
 char **grown = REALLOC(l->line, (l->n + 1) * sizeof(char *));

 if (!grown)
 {
  FREE(text);
  return(-1);
 }
 l->line = grown;
 l->line[l->n++] = text;
 return(0);
}

/** e_install_free - Free the install lines. */
static void e_install_free(e_install_list *l)
{
 int i;

 for (i = 0; i < l->n; i++)
  FREE(l->line[i]);
 if (l->line)
  FREE(l->line);
 l->line = NULL;
 l->n = 0;
}

/**
 * e_install_text - Every install line as one text, a newline between them.
 * Return: the malloc'd text.
 */
static char *e_install_text(const e_install_list *l)
{
 size_t size = 1;
 char *text;
 int i;

 for (i = 0; i < l->n; i++)
  size += strlen(l->line[i]) + 1;
 if (!(text = MALLOC(size)))
  return(NULL);
 text[0] = '\0';
 for (i = 0; i < l->n; i++)
 {
  if (i)
   strcat(text, "\n");
  strcat(text, l->line[i]);
 }
 return(text);
}

/* Where the plan says an install line came from. */
#define E_INSTALL_SOURCE "install:"

/**
 * e_install_plan_make - The plan of a project's install lines.
 * @l: the lines, expanded as they will run.
 *
 * One plan for every line, so Alt-L asks once.  Each line is the project
 * file's own shell text, run by "/bin/sh -c" in the editor's folder, as
 * the original did; the box shows them whole, and that nothing the lines
 * then do is vetted.
 * Return: the plan, or NULL out of memory.
 */
static WpeStartPlan *e_install_plan_make(const e_install_list *l)
{
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_INSTALL, e_prj_file_name());
 char folder[WPE_PATH_SIZE];
 int i;

 if (!plan)
  return(NULL);
 e_prj_folder(folder, sizeof folder);
 wpe_startplan_set_file(plan, e_prj_file_name(), folder);
 wpe_startplan_set_cwd(plan, E_RUN_HERE);
 wpe_startplan_word(plan, WPE_STARTPLAN_SHELL, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, WPE_STARTPLAN_SHELL_OPT, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 for (i = 0; i < l->n; i++)
  wpe_startplan_word(plan, l->line[i], WPE_WORD_TEXT, WPE_FROM_FOLDER, E_INSTALL_SOURCE);
 plan->honest = 1;
 return(plan);
}

/**
 * e_install_approve - Ask before a project file's install lines run.
 * @f: a window; @l: the lines, expanded as they will run.
 *
 * They go to the shell, so a project file from a clone could run anything
 * at Alt-L.  They are shown first, once per folder and text, as a folder's
 * compiler is; there is no command of the user's own to run instead, so
 * "Use mine" is not offered.
 * Return: the answered plan (the caller frees it), or NULL to run nothing.
 */
static WpeStartPlan *e_install_approve(FENSTER *f, const e_install_list *l)
{
 char *text = e_install_text(l);
 E_STARTPLAN_SHOW show;
 WpeStartPlan *plan;
 int verdict;

 if (!text)
  return(NULL);
 if (!(plan = e_install_plan_make(l)))
 {
  FREE(text);
  return(NULL);
 }
 show.who = E_INSTALL_WHO;
 show.what = E_INSTALL_WHAT;
 show.shown = text;
 show.own = NULL;
 verdict = e_startplan_approve(f, plan, &show);
 FREE(text);
 if (verdict != WPE_STARTCMD_RUN || !wpe_startplan_running(plan))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 return(plan);
}

/**
 * e_install_lines_run - Run the install lines, once the user agreed.
 * @f: a window; @l: the lines; @ask_only: 1 to ask and run nothing yet.
 * Return: 0, or WPE_ESC when nothing may run.
 */
static int e_install_lines_run(FENSTER *f, const e_install_list *l, int ask_only)
{
 char *argv[] = { WPE_STARTPLAN_SHELL, WPE_STARTPLAN_SHELL_OPT, NULL, NULL };
 WpeStartPlan *plan;
 int i;

 if (l->n == 0)
  return(0);
 if (!(plan = e_install_approve(f, l)))
  return(WPE_ESC);
 for (i = 0; i < l->n && !ask_only; i++)
 {
  e_d_p_message(l->line[i], f, 1);
  argv[2] = l->line[i];
  e_shell_run(plan, argv);
 }
 wpe_startplan_free(plan);
 return(0);
}

/**
 * e_install_run - Run the "install:" commands of the open project.
 * @f: a window of the desktop; @ask_only: 1 to read them and ask, before the
 * build, and run nothing yet.
 */
static int e_install_run(FENSTER *f, int ask_only)
{
 char *tp, *sp, *string, text[256];
 FILE *fp;
 int i, j, ret;
 e_install_list lines = {NULL, 0};
 WpeReadOutcome why;

 if (!e__project) return(0);
 if ((fp = e_prj_read_open(f, &why, NULL)) == NULL)
 {
  e_prj_say_not_opened(f, e_prog.project, &why);
  return(WPE_ESC);
 }
 while ((tp = e_prj_fgets(text, 256, fp)))
 {
  if (text[0] == '\t') continue;
  for (i = 0; isspace(text[i]); i++)
   ;
  if (!strncmp(text+i, "install:", 8))
  {
   tp = e_prj_line_skip(text, fp);
   break;
  }
 }
 if (!tp)
 {
  fclose(fp);
  return(1);
 }
 while (tp && (tp = e_prj_fgets(text, 256, fp)))
 {
  for (i = 0; isspace(text[i]); i++)
   ;
  sp = text+i;
  if (sp[0] == '#')
  {
   tp = e_prj_line_skip(text, fp);
   continue;
  }
  if (text[0] != '\t')
   break;
  /* A blank install line is no command: a project saved by 1.5.30a ends
     its install section with one, and Install must not ask to run it. */
  if (sp[0] == '\0')
   continue;
  if (!(string = MALLOC(strlen(sp) + 1)))
  {
   fclose(fp);
   e_install_free(&lines);
   e_error(e_msg[ERR_LOWMEM], 0, f->fb);
   return(-1);
  }
  strcpy(string, sp);
  if (!(string = e_prj_line_whole(string, fp, 0)))
  {
   fclose(fp);
   e_install_free(&lines);
   e_error(e_msg[ERR_LOWMEM], 0, f->fb);
   return(-1);
  }
  if (p_v_n)
   p_v_n++;
  string = e_expand_var(string, f);
  if (p_v_n) p_v_n--;
  if (e_install_add(&lines, string))
  {
   fclose(fp);
   e_install_free(&lines);
   e_error(e_msg[ERR_LOWMEM], 0, f->fb);
   return(-1);
  }
 }
 fclose(fp);
 ret = e_install_lines_run(f, &lines, ask_only);
 e_install_free(&lines);
 return(ret);
}

/* What a word of the project file holds only behind a "\"; "$" is judged apart. */
#define E_PRJ_WORD_ESCAPED " \\'\""

/**
 * e_prj_word_text - A word as the project file holds it, for e_p_get_args to
 * give back as it is.
 * @word: a file name or an option.
 *
 * What the user gets: a file called "my file.c" stays one file, its blank
 * written "\ " as make does.  A $(NAME) stays a variable.
 * Return: a new text, or NULL when memory ran out.
 */
static char *e_prj_word_text(const char *word)
{
 char *text = MALLOC(2 * strlen(word) + 1), *out = text;

 if (!text)
  return(NULL);
 for (; *word; word++)
 {
  if (strchr(E_PRJ_WORD_ESCAPED, *word) ||
      (*word == '$' && word[1] != '(' && word[1] != '{'))
   *out++ = '\\';
  *out++ = *word;
 }
 *out = '\0';
 return(text);
}

/** e_prj_word_end - Where the word at @i of @string ends: "\ " is in the word. */
static int e_prj_word_end(const char *string, int i)
{
 while (string[i] && !isspace((unsigned char)string[i]))
  i += string[i] == '\\' && string[i + 1] ? 2 : 1;
 return(i);
}

/**
 * e_p_get_args - The words of a project variable.
 * @string: its value; a blank in a word is written "\ ".
 * Return: the words, freed by the caller, or NULL when memory ran out.
 */
struct dirfile *e_p_get_args(char *string)
{
 struct dirfile *df = MALLOC(sizeof(struct dirfile));
 char **tmp;
 int i, j, k;

 if (!df)
  return(NULL);
 if (!(df->name = MALLOC(sizeof(char *))))
 {
  FREE(df);
  return(NULL);
 }
 df->anz = 0;
 for (i = 0; string[i]; )
 {
  for (; isspace(string[i]); i++)
   ;
  j = e_prj_word_end(string, i);
  if (j == i)
   break;
  df->anz++;
  if (!(df->name = REALLOC(tmp = df->name, df->anz * sizeof(char *))))
  {
   df->anz--;
   df->name = tmp;
   return(df);
  }
  if (!(df->name[df->anz-1] = MALLOC((j-i+1)*sizeof(char))))
  {
   df->anz--;
   return(df);
  }
  for (k = i; k < j; k++)
   *(df->name[df->anz-1] + k - i) = string[k];
  *(df->name[df->anz-1] + k - i) = '\0';
  e_interpr_var(df->name[df->anz-1]);
  i = j;
 }
 return(df);
}

/**
 * e_prj_name_end - Where the one name in a value ends.
 *
 * A comment behind it is no part of it, nor is an option: "libx.a -lm" always
 * made libx.a.  "\ -" is in the name.
 */
static size_t e_prj_name_end(const char *value)
{
 size_t i, end = 0;

 if (value[0] == '#' && (!value[1] || isspace((unsigned char)value[1])))
  return(0);
 for (i = 0; value[i]; i++)
 {
  if (isspace((unsigned char)value[i]))
   continue;
  if (end && i > end && (value[i] == '#' || value[i] == '-'))
   break;
  if (value[i] == '\\' && value[i + 1])
   i++;
  end = i + 1;
 }
 return(end);
}

/**
 * e_prj_get_name - The one file a project variable names: the whole value.
 * @string: the value of EXENAME or LIBNAME.
 *
 * What the user gets: a project "my app.prj" builds "my app", with or without
 * a "\" before the blank.
 * Return: as e_p_get_args, with one word or none.
 */
static struct dirfile *e_prj_get_name(const char *string)
{
 char *whole, *text = NULL;
 struct dirfile *df = NULL;

 if (!(whole = WpeStrdup(string)))
  return(NULL);
 whole[e_prj_name_end(whole)] = '\0';
 e_interpr_var(whole);
 if ((text = e_prj_word_text(whole)) != NULL)
 {
  df = e_p_get_args(text);
  FREE(text);
 }
 FREE(whole);
 return(df);
}

struct dirfile *e_p_get_var(char *string)
{
 int i;

 for (i = 0; i < p_v_n; i++)
 {
  if (strcmp(p_v[i]->var, string))
   continue;
  if (!strcmp(string, "EXENAME") || !strcmp(string, "LIBNAME"))
   return(e_prj_get_name(p_v[i]->string));
  return(e_p_get_args(p_v[i]->string));
 }
 return(NULL);
}

/* The project build runs one compile (or ar, or ranlib) at a time in the
   background, so its loop over the project's files is kept here between
   steps, as phases of a small state machine. */
enum e_prj_phase {
 PRJ_FILE,          /* look at file k: current, or compile it            */
 PRJ_COMPILED,      /* file k compiled: into the library at once?         */
 PRJ_INSERTED,      /* take file k off the compile command                */
 PRJ_LINK_ARG,      /* file k's object onto the link line, or the library */
 PRJ_NEXT,          /* on to file k + 1                                   */
 PRJ_RANLIB,        /* every file built: index the library                */
 PRJ_FINISH,        /* hand the link command to F9's link step            */
 PRJ_DONE
};
/* A phase's answer: go on with the next phase, or wait for a step. */
#define E_PRJ_GO_ON 0
#define E_PRJ_WAIT  1

static struct {
 ECNT *cn;
 char **arg;               /* the compile command                       */
 int argc;
 struct dirfile *df;       /* the project's FILES                        */
 int k;                    /* the file being built                       */
 int libsw, exlib, sccs;
 char ofile[WPE_PATH_SIZE];
 char program[WPE_PATH_SIZE]; /* the project's program, placed (e_prj_program) */
 struct stat obuf;
 int lib_remove;           /* a library this editor did not build is in the way */
 int lib_stepped;          /* a step of this build has written the library      */
 int lib_others;           /* somebody else wrote it while this build ran       */
 unsigned long long headers; /* what file k's headers were when it was looked at */
 enum e_prj_phase phase;
 e_build_cont done;
 void *data;
} g_prj;

/**
 * e_prj_program - The program the open project links, as a command names it.
 *
 * Worked out once per build by e_prj_setup from the project's EXENAME and
 * Exedir, so the link, the up-to-date test, the "nothing to build" line, Run
 * and the debugger all name the file the build writes.  The Executable field
 * of Project-Options keeps the word the project file holds: a build never
 * writes its placed path into the user's EXENAME.
 * Return: the path; before the first build of a session, the one that word
 * and Exedir give.
 */
static int e_prj_program_path(char *out, size_t sz, struct dirfile *df, const char *exedir);

const char *e_prj_program(void)
{
 static char fallback[WPE_PATH_SIZE];
 struct dirfile *df;

 if (g_prj.program[0])
  return(g_prj.program);
 df = e_s_prog.exe_name ? e_prj_get_name(e_s_prog.exe_name) : NULL;
 (void)e_prj_program_path(fallback, sizeof fallback, df, e_prog.exedir);
 if (df) freedf(df);
 return(fallback);
}

static void e_prj_run(void);
static void e_prj_library_begin(const struct dirfile *files);

/* The project variables that name what a project build runs. */
#define E_PRJ_VAR_CMP      "CMP"
#define E_PRJ_VAR_CMPFLAGS "CMPFLAGS"
#define E_PRJ_VAR_LDFLAGS  "LDFLAGS"
#define E_PRJ_TOO_MANY_FMT \
 "FILES names %d files, the most a build takes is %d: nothing was built"
/* The language whose compile line "Use mine" runs for a project. */
#define E_PRJ_OWN_LANGUAGE "C"
#define E_PRJ_WHO          "The project file"
#define E_PRJ_WHAT         "compiler"

/* The user's own C compile line, while he answered "Use mine" for the
   project being built; NULL while the project's own line runs.  It points
   at e_prj_own_entry, the copy the build owns until the next project plan. */
static struct e_s_prog *e_prj_own;
static struct e_s_prog e_prj_own_entry;

/**
 * e_prj_text_add_words - Append a project variable's words to a command.
 * @text: the command so far (malloc'd, may be NULL); @df: the words, freed.
 * Return: the longer command.
 */
static char *e_prj_text_add_words(char *text, struct dirfile *df)
{
 int k;

 if (!df)
  return(text);
 for (k = 0; k < df->anz; k++)
  text = e_prog_text_add(text, df->name[k]);
 freedf(df);
 return(text);
}

/**
 * e_prj_line_text - A project's compile and link line from its three parts.
 * @cmp/@flags/@ldflags: the program, its options and the link's options.
 *
 * Each part is taken word by word, the project's variables filled in, as
 * the build itself reads them; the program's output name is left out, as
 * every project names one.
 * Return: the malloc'd text.
 */
static char *e_prj_line_text(char *cmp, char *flags, char *ldflags)
{
 char *text = NULL;

 if (cmp) text = e_prj_text_add_words(text, e_p_get_args(cmp));
 if (flags) text = e_prj_text_add_words(text, e_p_get_args(flags));
 if (ldflags) text = e_prj_text_add_words(text, e_p_get_args(ldflags));
 if (!text)
  text = WpeStrdup("");
 return(text);
}

/**
 * e_prj_var - A variable of the project as the build uses it.
 * @name: the variable.
 *
 * After "Use mine" the project's program, options and link options are the
 * user's own C line; every other variable is the project's.
 * Return: its words (freed by the caller), or NULL when it is not set.
 */
static struct dirfile *e_prj_var(char *name)
{
 if (e_prj_own && strcmp(name, E_PRJ_VAR_CMP) == 0)
  return(e_p_get_args(e_prj_own->compiler));
 if (e_prj_own && strcmp(name, E_PRJ_VAR_CMPFLAGS) == 0)
  return(e_p_get_args(e_prj_own->comp_str));
 if (e_prj_own && strcmp(name, E_PRJ_VAR_LDFLAGS) == 0)
  return(e_p_get_args(e_prj_own->libraries));
 return(e_p_get_var(name));
}

/**
 * e_prj_folder - The folder that holds the open project file.
 * @out/@sz: receive it.
 *
 * The build's and the debugger's start plans keep the user's answer for
 * this folder.
 */
void e_prj_folder(char *out, size_t sz)
{
 char *slash, *path = e_prj_path();

 snprintf(out, sz, "%s", path ? path : e_prog.project);
 if (path)
  FREE(path);
 slash = strrchr(out, DIRC);
 if (slash == out) slash[1] = '\0';
 else if (slash) *slash = '\0';
 else snprintf(out, sz, ".");
}

/**
 * e_prj_file_name - The open project file's name, without its folder, as
 * the box's title names it.
 */
const char *e_prj_file_name(void)
{
 const char *slash = strrchr(e_prog.project, DIRC);

 if (slash)
  return(slash + 1);
 return(e_prog.project);
}

/* The literal words a project build adds: the compile's and the link's,
   ar's (a new archive, an existing one) and ranlib. */
#define E_PRJ_AR        "ar"
#define E_PRJ_AR_NEW    "-cr"
#define E_PRJ_AR_ADD    "-r"
#define E_PRJ_RANLIB    "ranlib"
#define E_PRJ_SRC_FMT   "%s: %s"
/* The scope under which a project's line the user typed counts as his. */
#define E_PRJ_SCOPE_FMT "Project/%s"

/**
 * e_prj_typed_scope - The scope a project's typed values are noted under.
 * @out/@sz: receive "Project/<file name>".
 */
static void e_prj_typed_scope(char *out, size_t sz)
{
 snprintf(out, sz, E_PRJ_SCOPE_FMT, e_prj_file_name());
}

/**
 * e_prj_part_from - Whose a part of the project's compile line is.
 * @name: "CMP", "CMPFLAGS" or "LDFLAGS"; @value: the part as the build
 * uses it; @own_value: the matching part of the user's own C line.
 *
 * A project file is the folder's, whether or not a start-folder xwperc
 * exists.  A part that is empty, equal to the user's own, or one he typed
 * in Project-Options this session is his; any other is the folder's.
 * Return: WPE_FROM_USER or WPE_FROM_FOLDER.
 */
static int e_prj_part_from(const char *name, const char *value, const char *own_value)
{
 char scope[WPE_STARTCMD_KEY_MAX], folder[WPE_PATH_SIZE];

 if (!value || !*value)
  return(WPE_FROM_USER);
 if (own_value && strcmp(value, own_value) == 0)
  return(WPE_FROM_USER);
 e_prj_typed_scope(scope, sizeof scope);
 e_prj_folder(folder, sizeof folder);
 if (e_opt_field_is_his(scope, name, value, folder))
  return(WPE_FROM_USER);
 return(WPE_FROM_FOLDER);
}

/**
 * e_prj_plan_part - Add one part of a project's compile line to its plan.
 * @plan: the plan; @name: the part's variable; @value: the part, as the
 * build uses it; @own_value: the user's own; @first_is_program: 1 for CMP,
 * whose first word is the program; @mine: 1 for the user's own plan.
 */
static void e_prj_plan_part(WpeStartPlan *plan, const char *name, const char *value,
                            const char *own_value, int first_is_program, int mine)
{
 char source[E_BUILD_SRC_MAX];
 struct dirfile *df;
 int k, from = WPE_FROM_USER, role;

 if (!value || !(df = e_p_get_args((char *)value)))
  return;
 if (!mine)
  from = e_prj_part_from(name, value, own_value);
 snprintf(source, sizeof source, E_PRJ_SRC_FMT, e_prj_file_name(), name);
 for (k = 0; k < df->anz; k++)
 {
  if (k == 0 && first_is_program)
   role = WPE_WORD_PROGRAM;
  else if (from == WPE_FROM_FOLDER)
   role = WPE_WORD_TEXT;
  else
   role = WPE_WORD_OPTION;
  wpe_startplan_word(plan, df->name[k], role, from, source);
 }
 freedf(df);
 if (from == WPE_FROM_FOLDER && !mine)
  wpe_startplan_value(plan, e_prj_file_name(), name, e_find_var_raw((char *)name), value);
}

/**
 * e_prj_plan_line - The project's compile line in its plan: the project's
 * own, or the user's own C line for "Use mine".
 * @plan: the plan; @own: the user's own C entry, or NULL; @mine: 1 for
 * his own plan.
 */
static void e_prj_plan_line(WpeStartPlan *plan, const struct e_s_prog *own, int mine)
{
 const char *own_cmp = own ? own->compiler : NULL;
 const char *own_flags = own ? own->comp_str : NULL;
 const char *own_ld = own ? own->libraries : NULL;

 if (mine)
 {
  e_prj_plan_part(plan, E_PRJ_VAR_CMP, own_cmp, own_cmp, 1, 1);
  e_prj_plan_part(plan, E_PRJ_VAR_CMPFLAGS, own_flags, own_flags, 0, 1);
  e_prj_plan_part(plan, E_PRJ_VAR_LDFLAGS, own_ld, own_ld, 0, 1);
 }
 else
 {
  e_prj_plan_part(plan, E_PRJ_VAR_CMP, e_find_var(E_PRJ_VAR_CMP), own_cmp, 1, 0);
  e_prj_plan_part(plan, E_PRJ_VAR_CMPFLAGS, e_find_var(E_PRJ_VAR_CMPFLAGS), own_flags, 0, 0);
  e_prj_plan_part(plan, E_PRJ_VAR_LDFLAGS, e_find_var(E_PRJ_VAR_LDFLAGS), own_ld, 0, 0);
 }
 wpe_startplan_word(plan, E_BUILD_OPT_COMPILE, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_BUILD_OPT_OUTPUT, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_PRJ_AR, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_PRJ_AR_NEW, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_PRJ_AR_ADD, WPE_WORD_OPTION, WPE_FROM_EDITOR, NULL);
 wpe_startplan_word(plan, E_PRJ_RANLIB, WPE_WORD_PROGRAM, WPE_FROM_EDITOR, NULL);
}

static int e_prj_program_path(char *out, size_t sz, struct dirfile *df, const char *exedir);
static void e_prj_ids_read(const struct dirfile *files);
static int e_prj_object_of(const struct dirfile *files, const char *file,
  const char *exedir, char *out, size_t sz);

/**
 * e_prj_plan_program - The program the project writes, in its plan.
 * @plan: the plan; @exedir: the output folder; @from_dir: whose it is.
 * Return: 0, or -1 when the path does not fit.
 */
static int e_prj_plan_program(WpeStartPlan *plan, const char *exedir, int from_dir)
{
 char ofile[WPE_PATH_SIZE], source[E_BUILD_SRC_MAX];
 struct dirfile *df = e_p_get_var("EXENAME");
 int from = from_dir, rc;

 if (df && df->anz > 0)
 {
  from = WPE_FROM_FOLDER;
  wpe_startplan_value(plan, e_prj_file_name(), "EXENAME", e_find_var_raw("EXENAME"),
                      e_find_var("EXENAME"));
 }
 rc = e_prj_program_path(ofile, sizeof ofile, df, exedir);
 if (df) freedf(df);
 if (rc)
  return(-1);
 snprintf(source, sizeof source, E_PRJ_SRC_FMT, e_prj_file_name(), "EXENAME");
 wpe_startplan_path(plan, ofile, WPE_PATH_WRITE, from, source, NULL);
 wpe_startplan_mark_output(plan, WPE_OUTPUT_PRODUCT);
 return(0);
}

/**
 * e_prj_plan_files - The project's files, and the objects made of them.
 * @plan: the plan; @exedir: the output folder.
 *
 * Each file is handed to the compiler as a path; each object is written,
 * and removed when it is stale.  Inside the project's folder they are its
 * own business and the box only counts them.
 * Return: 0, or -1 when a path does not fit.
 */
static int e_prj_plan_files(WpeStartPlan *plan, const char *exedir)
{
 char named[WPE_PATH_SIZE], object[WPE_PATH_SIZE], source[E_BUILD_SRC_MAX];
 struct dirfile *df = e_p_get_var("FILES");
 int k;

 if (!df)
  return(0);
 snprintf(source, sizeof source, E_PRJ_SRC_FMT, e_prj_file_name(), "FILES");
 e_prj_ids_read(df);
 for (k = 0; k < df->anz; k++)
 {
  if (wpe_startplan_operand(named, sizeof named, NULL, df->name[k]) ||
      e_prj_object_of(df, df->name[k], exedir, object, sizeof object))
  {
   freedf(df);
   return(-1);
  }
  wpe_startplan_path(plan, named, WPE_PATH_INPUT, WPE_FROM_FOLDER, source, NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_SOURCE);
  wpe_startplan_path(plan, object, WPE_PATH_WRITE, WPE_FROM_FOLDER, source, NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_OBJECT);
  wpe_startplan_path(plan, object, WPE_PATH_REMOVE, WPE_FROM_FOLDER, source, NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_OBJECT);
 }
 freedf(df);
 return(0);
}

/**
 * e_prj_plan_library - The project's library, in its plan.
 * @plan: the plan.
 */
static void e_prj_plan_library(WpeStartPlan *plan)
{
 char lib[WPE_PATH_SIZE], source[E_BUILD_SRC_MAX];
 struct dirfile *df = e_p_get_var("LIBNAME");

 if (df && df->anz > 0 && wpe_startplan_operand(lib, sizeof lib, NULL, df->name[0]) == 0)
 {
  snprintf(source, sizeof source, E_PRJ_SRC_FMT, e_prj_file_name(), "LIBNAME");
  wpe_startplan_path(plan, lib, WPE_PATH_WRITE, WPE_FROM_FOLDER, source, NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_PRODUCT);
  /* A library the editor did not build is removed before ar makes it anew. */
  wpe_startplan_path(plan, lib, WPE_PATH_REMOVE, WPE_FROM_FOLDER, source, NULL);
  wpe_startplan_mark_output(plan, WPE_OUTPUT_PRODUCT);
  wpe_startplan_value(plan, e_prj_file_name(), "LIBNAME", e_find_var_raw("LIBNAME"),
                      e_find_var("LIBNAME"));
 }
 if (df) freedf(df);
}

/**
 * e_prj_plan_project_file - The project file itself, when a start-folder
 * xwperc named it.
 * @plan: the plan.
 *
 * A folder's Project key can name a project file anywhere; one outside
 * the start folder is a file the build reads from outside, and asks.
 */
static void e_prj_plan_project_file(WpeStartPlan *plan)
{
 int from = e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, "Project", e_prog.project);

 if (from != WPE_FROM_FOLDER)
  return;
 wpe_startplan_path(plan, e_prog.project, WPE_PATH_INPUT, from, "./xwperc: Project",
                    e_opt_start_folder());
 wpe_startplan_value(plan, E_STARTCMD_XWPERC, "Project", e_prog.project, NULL);
}

/**
 * e_prj_plan_make - The plan of a project's build: every compile, the
 * library, ranlib and the link, judged once.
 * @own: the user's own C entry, or NULL; @mine: 1 for the plan "Use mine"
 * starts (his own line and output folder, the project's files);
 * @exedir: the output folder.
 * Return: the plan, or NULL when a path does not fit or out of memory.
 */
static WpeStartPlan *e_prj_plan_make(const struct e_s_prog *own, int mine, const char *exedir)
{
 char folder[WPE_PATH_SIZE];
 WpeStartPlan *plan = wpe_startplan_new(WPE_START_PROJECT, e_prj_file_name());
 int from_dir = WPE_FROM_USER;
 char *dir;

 if (!plan)
  return(NULL);
 e_prj_folder(folder, sizeof folder);
 wpe_startplan_set_file(plan, e_prj_file_name(), folder);
 if ((dir = e_prj_dir()) != NULL)
 {
  wpe_startplan_set_cwd(plan, dir);
  FREE(dir);
 }
 plan->list_inside = 1;
 if (!mine)
  from_dir = e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, "Exedir", exedir);
 e_prj_plan_line(plan, own, mine);
 if (from_dir == WPE_FROM_FOLDER)
  wpe_startplan_value(plan, E_STARTCMD_XWPERC, "Exedir", exedir, NULL);
 if (e_prj_plan_program(plan, exedir, from_dir) || e_prj_plan_files(plan, exedir))
 {
  wpe_startplan_free(plan);
  return(NULL);
 }
 e_prj_plan_library(plan);
 if (!mine)
  e_prj_plan_project_file(plan);
 return(plan);
}

/**
 * e_prj_too_many_files - Does FILES name more files than a build takes?
 * Said with the number, so the user knows what to do about it.
 */
static int e_prj_too_many_files(FENSTER *f)
{
 struct dirfile *df = e_p_get_var("FILES");
 char line[WPE_PATH_MSG_MAX];
 int count = df ? df->anz : 0;

 if (df) freedf(df);
 if (count <= WPE_STARTPLAN_PROJECT_FILES_MAX)
  return(0);
 WPE_FMT_SHOWN(line, E_PRJ_TOO_MANY_FMT, count, WPE_STARTPLAN_PROJECT_FILES_MAX);
 e_error(line, 0, f->fb);
 return(1);
}

/**
 * e_prj_approve - Judge the plan of a project's build, and ask when the
 * project file or a start-folder xwperc decided something the user has
 * not seen.
 * @f: the window the build was asked from; the project's variables are read.
 *
 * A project file comes with the folder it sits in, a clone included.  Its
 * compile line, where it puts the program and its objects, and the project
 * file a start-folder xwperc names are one plan, judged once for the whole
 * build: a line equal to the user's own C line, inside the project's
 * folder, runs as it is; anything else is shown first, once per folder and
 * plan.  "Use mine" builds with his own C line and output folder.
 * Return: 0 to build, -1 when the user cancelled or nothing may run.
 */
static int e_prj_approve(FENSTER *f)
{
 struct e_s_prog base;
 struct e_s_prog *own;
 char *text, *own_text = NULL;
 E_STARTPLAN_SHOW show;
 int verdict;

 e_prj_own = NULL;
 e_prog_entry_free(&e_prj_own_entry);
 if (e_prj_too_many_files(f))
  return(-1);
 own = e_opt_own_language_for(E_PRJ_OWN_LANGUAGE, NULL, &base) == 0 ? &base : NULL;
 e_build_plan_drop();
 if (!e_prog.project || !e_prog.project[0])
 {
  e_prog_entry_free(&base);
  return(-1);
 }
 if (!(e_build_plan = e_prj_plan_make(own, 0, e_prog.exedir)))
 {
  e_prog_entry_free(&base);
  e_build_path_too_long(f, "program");
  return(-1);
 }
 if (own)
 {
  wpe_startplan_set_own(e_build_plan, e_prj_plan_make(own, 1, e_opt_own_value("Exedir")));
  own_text = e_prj_line_text(own->compiler, own->comp_str, own->libraries);
 }
 text = e_prj_line_text(e_find_var(E_PRJ_VAR_CMP), e_find_var(E_PRJ_VAR_CMPFLAGS),
                        e_find_var(E_PRJ_VAR_LDFLAGS));
 show.who = E_PRJ_WHO;
 show.what = E_PRJ_WHAT;
 show.shown = text;
 show.own = own_text;
 verdict = e_startplan_approve(f, e_build_plan, &show);
 if (verdict == WPE_STARTCMD_USE_OWN && own)
 {
  e_prj_own_entry = base;              /* the build keeps this copy: it owns it now */
  memset(&base, 0, sizeof base);
  e_prj_own = &e_prj_own_entry;
  e_build_take_own_exedir();
 }
 e_prog_entry_free(&base);
 FREE(text);
 if (own_text) FREE(own_text);
 if (verdict == WPE_STARTCMD_CANCEL)
  return(-1);
 if (verdict == WPE_STARTCMD_USE_OWN && !own)
  return(-1);
 return(0);
}

/**
 * e_prj_fields_are_his - Did the user write the project's line in Project-Options?
 * @o: the dialog, after OK; e_s_prog still holds the line it opened with.
 * Return: as e_prog_fields_are_his, against his own C line.
 */
static int e_prj_fields_are_his(W_OPTSTR *o)
{
 struct e_s_prog base;
 e_prog_field fld[E_PRJ_LINE_FIELDS];
 int his;

 fld[0].before = e_s_prog.compiler;  fld[0].after = o->wstr[0]->txt;
 fld[1].before = e_s_prog.comp_str;  fld[1].after = o->wstr[1]->txt;
 fld[2].before = e_s_prog.libraries; fld[2].after = o->wstr[2]->txt;
 fld[0].read_max = E_PROG_SEEN_MAX;
 fld[1].read_max = fld[2].read_max = E_PROG_PRJ_SEEN_MAX;
 fld[0].own = fld[1].own = fld[2].own = NULL;
 if (e_opt_own_language_for(E_PRJ_OWN_LANGUAGE, NULL, &base) == 0)
 {
  fld[0].own = base.compiler;
  fld[1].own = base.comp_str;
  fld[2].own = base.libraries;
 }
 his = e_prog_fields_are_his(fld, E_PRJ_LINE_FIELDS);
 e_prog_entry_free(&base);
 return(his);
}

/**
 * e_prj_note_typed - The project line the user set in Project-Options is his own.
 * @his: e_prj_fields_are_his for the dialog.
 */
static void e_prj_note_typed(int his)
{
 char scope[WPE_STARTCMD_KEY_MAX], folder[WPE_PATH_SIZE];

 if (!his || !e_prog.project || !e_prog.project[0])
  return;
 e_prj_typed_scope(scope, sizeof scope);
 e_prj_folder(folder, sizeof folder);
 e_opt_value_typed_in(scope, E_PRJ_VAR_CMP, e_s_prog.compiler, folder);
 e_opt_value_typed_in(scope, E_PRJ_VAR_CMPFLAGS, e_s_prog.comp_str, folder);
 e_opt_value_typed_in(scope, E_PRJ_VAR_LDFLAGS, e_s_prog.libraries, folder);
}

/**
 * e_prj_files_as_paths - Make every FILES word one that names a file.
 * @df: the project's FILES, changed in place, each through
 * wpe_startplan_operand, as the build's plan names them.
 * Return: 0, or -1 out of memory.
 */
static int e_prj_files_as_paths(struct dirfile *df)
{
 size_t len;
 char *named;
 int k;

 for (k = 0; k < df->anz; k++)
 {
  len = E_OPERAND_PREFIX_ROOM + strlen(df->name[k]) + 1;
  if (!(named = MALLOC(len)))
   return(-1);
  if (wpe_startplan_operand(named, len, NULL, df->name[k]))
  {
   FREE(named);
   return(-1);
  }
  FREE(df->name[k]);
  df->name[k] = named;
 }
 return(0);
}

/**
 * e_prj_program_path - The program a project build writes.
 * @out/@sz: receive it, in the program folder; @df: EXENAME's words, or NULL;
 * @exedir: the output folder.
 * Return: 0, or -1 when the path does not fit (the build then stops and
 * says so, instead of writing past the buffer).
 */
static int e_prj_program_path(char *out, size_t sz, struct dirfile *df, const char *exedir)
{
 const char *word = NULL;

 if (df && df->anz > 0)
  word = df->name[0];
 return(wpe_progname_project_program(out, sz, word, exedir));
}

/**
 * e_prj_keep_setting - Keep a variable of the project file just read as the
 * project's setting.
 * @setting: the setting; @name: its variable; a file without it changes nothing.
 *
 * What the user gets: the next save of the project (Add Item) writes the
 * options as the file has them, not the words of the last command, which lost
 * their quotes, stood there twice, or were his own after "Use mine".
 */
static void e_prj_keep_setting(char **setting, char *name)
{
 char *value = e_find_var(name), *kept = value ? WpeStrdup(value) : NULL;

 if (!kept)
  return;
 if (*setting)
  FREE(*setting);
 *setting = kept;
}

/**
 * e_prj_setup_words - Put a variable's words behind both the link and the compile command.
 * @df: the words; the first word of an empty command is its slot 0, and slot 1 is left for the option
 * behind the compiler. @arg, @argc: the compile command; the link command is e_arg.
 */
static void e_prj_setup_words(struct dirfile *df, char ***arg, int *argc)
{
 int j, k;

 for (k = 0; k < df->anz; k++, e_argc++, (*argc)++)
 {
  j = e_argc == 1 ? 1 : 0;
  e_arg = REALLOC(e_arg, (e_argc+2)*sizeof(char *));
  e_arg[e_argc-j] = WpeStrdup(df->name[k]);
  *arg = REALLOC(*arg, (*argc+2)*sizeof(char *));
  (*arg)[*argc-j] = WpeStrdup(df->name[k]);
 }
}

/**
 * e_prj_files_silent - Is a file of the project just read on a mount that
 * does not answer?
 * @f: a window of the desktop.
 *
 * What the user gets: a project of his own disk that names one source, or its
 * library, on a dead mount says which one it is, and he goes on typing.
 * A mount is asked anew once at this key: an answer of a second ago may be
 * from before it died, and a project has many files in one folder.
 * Return: 1 when one is and the user has read so, else 0.
 */
static int e_prj_files_silent(FENSTER *f)
{
 static char *const holds[] = { "FILES", "LIBNAME", "EXENAME" };
 struct dirfile *df;
 size_t v;
 int k, silent = 0;

 wpe_read_answers_forget();
 for (v = 0; v < sizeof holds / sizeof holds[0] && !silent; v++)
 {
  if ((df = e_p_get_var(holds[v])) == NULL)
   continue;
  for (k = 0; k < df->anz && !silent; k++)
   silent = wpe_read_path_silent(df->name[k]) && e_build_path_silent(f, "file", df->name[k]);
  freedf(df);
 }
 return(silent);
}

/**
 * e_prj_setup - Read the project and prepare its compile command.
 * @f: the window the key was pressed in.
 * Return: 0, or the result of a project that cannot be built (said in a box).
 */
static int e_prj_setup(FENSTER *f)
{
 ECNT *cn = f->ed;
 struct dirfile *df = NULL;
 char **arg;
 int i, k, argc, ret;
 char ofile[WPE_PATH_SIZE];
 WpeReadOutcome why;

 e_p_l_comp = 0;
 if (e_new_message(f)) return(WPE_ESC);
 f = cn->f[cn->mxedt];
 e_s_prog.comp_sw &= ~1;
 e_argc = 1;
 argc = 1;
 i = e_find_dirty_project_window(f->ed);
 /* A list the file refuses was said by the writer; the build does not run
    on the old list after that. */
 if (i > 0 && e_p_update_prj_fl(f) != 0) return(WPE_ESC);
 ret = e_read_var(f, &why);
 if (ret == E_PRJ_READ_NOT_OPENED)
  e_prj_say_not_opened(f, e_prog.project, &why);
 if (ret != 0 || e_prj_files_silent(f))
  return(-1);
 e_prj_keep_setting(&e_s_prog.comp_str, E_PRJ_VAR_CMPFLAGS);
 e_prj_keep_setting(&e_s_prog.libraries, E_PRJ_VAR_LDFLAGS);
 if (e_prj_approve(f) || e_build_ask_first(e_p_source_window(f->ed)))
  return(WPE_ESC);
 e_build_record_begin(f);
 e_arg = (char **) MALLOC(e_argc*sizeof(char *));
 arg = (char **) MALLOC(argc*sizeof(char *));
 /* MALLOC leaves slot 0 uninitialised.  The CMP/FILES lookups below can bail
    out early (e.g. a project whose variables did not load) straight into
    e_free_arg, which FREEs every non-NULL slot -- so an unset slot must read
    NULL or it frees a wild pointer and glibc aborts.  The build loops set
    slot 0 on their first iteration, so this only matters on the early exits. */
 if (e_arg) e_arg[0] = NULL;
 if (arg) arg[0] = NULL;
 /* The compiler's word is slot 0 of both lists and the options go behind it,
    so a line "CMP=" with no word is as good as none. */
 df = e_prj_var(E_PRJ_VAR_CMP);
 if (!df || df->anz == 0)
 {
  if (df) freedf(df);
  e_error(e_p_msg[ERR_NO_COMPILER], 0, f->fb);
  e_free_arg(arg, argc);  e_free_arg(e_arg, e_argc);
  return(-1);
 }
 e_prj_setup_words(df, &arg, &argc);
 freedf(df);
 arg[1] = MALLOC(3);
 strcpy(arg[1], "-c");
 e_arg[1] = MALLOC(3);
 strcpy(e_arg[1], "-o");
 df = e_prj_var(E_PRJ_VAR_CMPFLAGS);
 if (df)
 {
  e_prj_setup_words(df, &arg, &argc);
  freedf(df);
 }
 df = e_p_get_var("EXENAME");
 if (e_prj_program_path(ofile, sizeof ofile, df, e_prog.exedir))
 {
  if (df) freedf(df);
  e_build_path_too_long(f, "program");
  e_free_arg(arg, argc);  e_free_arg(e_arg, e_argc);
  return(-1);
 }
 if (df) freedf(df);
 e_argc = e_add_arg(&e_arg, ofile, 2, e_argc);
 df = e_p_get_var("LIBNAME");
 e_prj_library_set("");
 if (df && df->anz > 0)
 {
  char libpath[WPE_PATH_SIZE];

  if (wpe_startplan_operand(libpath, sizeof libpath, NULL, df->name[0]))
  {
   freedf(df);
   e_build_path_too_long(f, "library");
   e_free_arg(arg, argc);  e_free_arg(e_arg, e_argc);
   return(-1);
  }
  e_prj_library_set(libpath);
 }
 if (df) freedf(df);
 df = e_p_get_var("CMPSWTCH");
 if (df)
 {
  if (df->anz > 0 && !strcmp(df->name[0], "other"))
   e_s_prog.comp_sw = 1;
  freedf(df);
 }
 df = e_p_get_var("CMPMESSAGE");
 if (df)
 {
  char *tmpstr = MALLOC(1);
  tmpstr[0] = '\0';
  for (k = 0; k < df->anz; k++)
  {
   tmpstr = REALLOC(tmpstr,
     (strlen(tmpstr)+strlen(df->name[k])+2)*sizeof(char));
   if (k) strcat(tmpstr, " ");
   strcat(tmpstr, df->name[k]);
  }
  if (e_s_prog.intstr) FREE(e_s_prog.intstr);
  e_s_prog.intstr = WpeStrdup(tmpstr);
  FREE(tmpstr);
  freedf(df);
 }
 else
 {
  if (e_s_prog.intstr) FREE(e_s_prog.intstr);
  e_s_prog.intstr = WpeStrdup(cc_intstr);
 }
 df = e_p_get_var("FILES");
 if (!df)
 {
  e_error(e_p_msg[ERR_NOTHING], 0, cn->fb);
  e_free_arg(arg, argc);  e_free_arg(e_arg, e_argc);
  return(-1);
 }
 if (e_prj_files_as_paths(df))
 {
  freedf(df);
  e_error(e_msg[ERR_LOWMEM], 0, cn->fb);
  e_free_arg(arg, argc);  e_free_arg(e_arg, e_argc);
  return(-1);
 }
 arg[argc] = NULL;
 memset(&g_prj, 0, sizeof g_prj);
 snprintf(g_prj.program, sizeof g_prj.program, "%s", ofile);
 g_prj.cn = cn;
 g_prj.arg = arg;
 g_prj.argc = argc;
 g_prj.df = df;
 e_prj_library_begin(df);
 return(0);
}

/**
 * e_prj_top - The window the project build's steps report to.
 *
 * Looked up for each step: the user may move between windows while the
 * build runs.
 */
static FENSTER *e_prj_top(void)
{
 return(g_prj.cn->f[g_prj.cn->mxedt]);
}

/**
 * e_prj_end - The project build is over: free its state, run what waits.
 * @result: 0 when every file was built, else the failing step's result.
 */
static void e_prj_end(int result)
{
 e_build_cont done = g_prj.done;
 void *data = g_prj.data;

 if (g_prj.arg)
  e_free_arg(g_prj.arg, g_prj.argc);
 g_prj.arg = NULL;
 if (g_prj.df)
  freedf(g_prj.df);
 g_prj.df = NULL;
 if (result)
  e_free_arg(e_arg, e_argc);
 e_build_continue(done, e_prj_top(), result, data);
}

/**
 * e_prj_end_unsaved - End the project build because a file was not saved.
 *
 * What the user gets: the status row's "not saved: nothing was built" stays,
 * and nothing says a build failed when no compiler refused anything.
 */
static void e_prj_end_unsaved(void)
{
 g_build_chain_cancelled = 1;
 e_prj_end(WPE_ESC);
}

/**
 * e_prj_step_done - A compile, ar or ranlib of the project has ended: go on
 * with the next file, or stop at the first file with errors.
 * @f: the top window; @result: the step's result; @data: unused.
 */
static void e_prj_step_done(FENSTER *f, int result, void *data)
{
 (void)data;
 e_build_step_end_of(f, result);
 if (result)
 {
  e_prj_end(result);
  return;
 }
 e_prj_run();
}

/** e_prj_word - A FILES word without the "./" that may lead it. */
static const char *e_prj_word(const char *name)
{
 while (!strncmp(name, "./", 2))
  name += 2;
 return(name);
}

/** e_prj_object_base - A file's name without its directory. */
static const char *e_prj_object_base(const char *path)
{
 const char *slash = strrchr(path, DIRC);

 return(slash ? slash + 1 : path);
}

/**
 * e_prj_one_file - Are two FILES words one source?
 *
 * The same name in the same real folder.  Two links of different folders to
 * one file are two sources, each compiled with the headers beside it.
 */
static int e_prj_one_file(const char *a, const char *b)
{
 char one[WPE_PATH_SIZE], other[WPE_PATH_SIZE];

 if (strcmp(e_prj_object_base(a), e_prj_object_base(b)))
  return(0);
 if (!strcmp(e_prj_word(a), e_prj_word(b)))
  return(1);
 e_build_real_name(a, one);
 e_build_real_name(b, other);
 return(!strcmp(one, other));
}

/* Which file each FILES word is, asked of the disk once for a plan or build. */
typedef struct {
 WpeSeen file;                /* known 0 when it cannot be looked at */
 unsigned long long folder;   /* a hash of its real folder           */
} E_PrjId;
static E_PrjId *g_prj_ids;
static const struct dirfile *g_prj_ids_of;

/** e_prj_ids_read - Look at every file of @files, for e_prj_same_source. */
static void e_prj_ids_read(const struct dirfile *files)
{
 char real[WPE_PATH_SIZE], *slash;
 int k;

 if (g_prj_ids)
  FREE(g_prj_ids);
 g_prj_ids_of = files;
 if (!(g_prj_ids = MALLOC(sizeof *g_prj_ids * (size_t)(files->anz + 1))))
  return;
 for (k = 0; k < files->anz; k++)
 {
  memset(&g_prj_ids[k], 0, sizeof g_prj_ids[k]);
  if (wpe_seen_look_name(files->name[k], 1, &g_prj_ids[k].file))
  {
   g_prj_ids[k].file.known = 0;
   continue;
  }
  e_build_real_name(files->name[k], real);
  if ((slash = strrchr(real, DIRC)))
   *slash = '\0';
  g_prj_ids[k].folder = wpe_progname_hash(WPE_HASH_START, real);
 }
}

/**
 * e_prj_same_source - Are FILES words @i and @j one source?
 *
 * One file by e_prj_one_file, or two links of one folder to one file: both
 * read the same headers, so the second gives nothing the first has not.  Not
 * when the suffixes differ: x.c and x.cc are compiled as two languages.
 */
static int e_prj_same_source(const struct dirfile *files, int i, int j)
{
 const E_PrjId *a, *b;

 if (e_prj_one_file(files->name[i], files->name[j]))
  return(1);
 /* A plan made while a build runs looks at a list of its own. */
 if (g_prj_ids_of != files)
  e_prj_ids_read(files);
 if (!g_prj_ids)
  return(0);
 a = &g_prj_ids[i];
 b = &g_prj_ids[j];
 return(a->file.known && b->file.known && a->folder == b->folder &&
        wpe_seen_judge(&a->file, &b->file) != WPE_SEEN_OTHER &&
        !strcmp(wpe_progname_extension(files->name[i]),
                wpe_progname_extension(files->name[j])));
}

/**
 * e_project_shares_name - Do two files of the open project have the name
 * @name in different folders?  A breakpoint then needs the whole path.
 */
int e_project_shares_name(const char *name)
{
 struct dirfile *files = e_project_is_open() && p_v_n ? e_p_get_var("FILES") : NULL;
 int k, seen = -1, shared = 0;

 for (k = 0; files && !shared && k < files->anz; k++)
 {
  if (strcmp(e_prj_object_base(files->name[k]), name))
   continue;
  shared = seen >= 0 && !e_prj_one_file(files->name[seen], files->name[k]);
  if (seen < 0)
   seen = k;
 }
 if (files)
  freedf(files);
 return(shared);
}

/**
 * e_prj_stem_shared - Would the object "stem.o" of @file be another file's?
 *
 * b.c and sub/b.c, or b.c and b.cc: the same stem.  b.c.c beside a b.c: its
 * stem is the whole name the other one's object may be named by.  A file
 * listed twice is one file.
 */
static int e_prj_stem_shared(const struct dirfile *files, const char *file)
{
 char stem[WPE_PATH_SIZE], other[WPE_PATH_SIZE];
 int k, self = 0;

 if (wpe_progname_stem(stem, sizeof stem, file))
  return(0);
 while (self < files->anz && files->name[self] != file)
  self++;
 for (k = 0; k < files->anz; k++)
 {
  if (!((!wpe_progname_stem(other, sizeof other, files->name[k]) &&
         !strcmp(stem, other)) ||
        (!wpe_progname_whole_name(other, sizeof other, files->name[k]) &&
         !strcmp(stem, other))))
   continue;
  /* Last, as it asks the disk. */
  if (self == files->anz ? !e_prj_one_file(files->name[k], file)
                         : !e_prj_same_source(files, k, self))
   return(1);
 }
 return(0);
}

/** e_prj_listed_before - Does FILES name file @k already, further up? */
static int e_prj_listed_before(const struct dirfile *files, int k)
{
 int i;

 for (i = 0; i < k; i++)
  if (e_prj_same_source(files, i, k))
   return(1);
 return(0);
}

/**
 * e_prj_files_mark - The word that stands for a project's library and files.
 *
 * A library holds the objects of the files it was made for, and a program is
 * linked from them: one made for another list is made again, so no object of
 * a file taken out, or named anew, stays in it.
 */
static void e_prj_files_mark(const struct dirfile *files, char *mark)
{
 /* (fills g_prj_objects, one object a source, for e_prj_library_mark) */
 unsigned long long hash = wpe_progname_hash(WPE_HASH_START, e_prj_library());
 char object[WPE_PATH_SIZE];
 int k;

 /* The object too: a link that becomes a file of its own changes which
    objects there are, and no word of FILES. */
 e_prj_objects_forget(files->anz);
 for (k = 0; k < files->anz; k++)
 {
  hash = wpe_progname_hash(hash, e_prj_word(files->name[k]));
  if (e_prj_listed_before(files, k) ||
      e_prj_object_of(files, files->name[k], e_prog.exedir, object, sizeof object))
   object[0] = '\0';
  hash = wpe_progname_hash(hash, object);
  if (object[0] && g_prj_objects &&
      (g_prj_objects[g_prj_nobjects] = WpeStrdup(object)) != NULL)
   g_prj_nobjects++;
 }
 e_build_mark(mark, hash);
}

/**
 * e_prj_library_mark - The word that stands for a library that holds every
 * object as it now is.
 *
 * What the user gets: an object the library did not take, as ar failed or the
 * build was stopped, is in it after the next F9, whatever the clock says.
 */
static void e_prj_library_mark(char mark[E_MARK_ROOM])
{
 unsigned long long hash = wpe_progname_hash(WPE_HASH_START, g_prj_mark);
 char state[WPE_PATH_MSG_MAX];
 int i;

 for (i = 0; i < g_prj_nobjects; i++)
  hash = wpe_progname_hash(hash, e_build_file_state(g_prj_objects[i], state, sizeof state));
 e_build_mark(mark, hash);
}

/**
 * e_prj_library_begin - Decide whether the library in place is added to or
 * made anew, and mark this build's files.
 * @files: the project's FILES.
 *
 * A library this editor did not build here is no library of the build: every
 * object goes into one made anew, and the shipped one, with any member it
 * carries, is removed before the first insert.  So is one made for other
 * files, as ar never drops a member by itself, and one that may have missed
 * an object.  Only a library this editor built is ever added to, so no member
 * of the user's own is lost.
 */
static void e_prj_library_begin(const struct dirfile *files)
{
 const char *library = e_prj_library();
 char mark[E_MARK_ROOM];
 struct stat st;

 e_prj_ids_read(files);
 e_prj_files_mark(files, g_prj_mark);
 if (library[0] == '\0')
  return;
 e_prj_library_mark(mark);
 if (e_build_stat(library, &st))
  g_prj.exlib = 1;
 else if (!e_build_current(library, &st) ||
          !wpe_startcmd_made_from(&g_built, library, mark))
  g_prj.exlib = g_prj.lib_remove = 1;
}

/**
 * e_prj_object_of - The object file a project file is compiled into.
 * @files: the project's FILES; @file: one of them, as the build names it;
 * @exedir: the output folder; @out/@sz: receive the object.
 *
 * The build and its plan both name objects through here, so a compile
 * writes exactly the object the plan judged.
 * Return: 0, or -1 when it does not fit.
 */
static int e_prj_object_of(const struct dirfile *files, const char *file,
  const char *exedir, char *out, size_t sz)
{
 WpeProgramSource s;

 memset(&s, 0, sizeof s);
 s.name = file;
 s.exedir = exedir;
 s.shared_stem = e_prj_stem_shared(files, file);
 return(wpe_progname_object(out, sz, &s));
}

/**
 * e_prj_object_name - The object file of project file @k, into g_prj.ofile.
 */
static void e_prj_object_name(int k)
{
 if (e_prj_object_of(g_prj.df, g_prj.df->name[k], e_prog.exedir, g_prj.ofile,
                     sizeof g_prj.ofile))
  g_prj.ofile[0] = '\0';
}

/**
 * e_prj_object_current - Is the object of project file @k made of its source
 * as it is now, by the compile as it is asked now?  Current objects are not
 * compiled again.
 */
static int e_prj_object_current(int k)
{
 char mark[E_MARK_ROOM];
 int unread = 0;

 g_prj.headers = WPE_HASH_START;
#ifdef CHECKHEADER
 unread = e_check_header(g_prj.df->name[k], g_prj.arg, g_prj.argc, g_prj.cn, &g_prj.headers);
#endif
 e_build_source_mark(g_prj.df->name[k], g_prj.arg, g_prj.argc, g_prj.headers, mark);
 return(!unread && e_build_object_current(g_prj.ofile, mark, &g_prj.obuf));
}

/** e_prj_headers_forget - A file is written, a step runs or the user has the keys: a header may change. */
static void e_prj_headers_forget(void)
{
#ifdef CHECKHEADER
 wpe_headers_forget(&g_prj_headers);
#endif
}

/**
 * e_prj_save_file - Save the window of project file @k when it has edits,
 * so the compile sees what the user typed.
 *
 * A header may be another name of the file, and the save may have asked and
 * waited for the answer: what was read of the headers is read again.
 * Return: 0 when a window could not be saved (the status row said why), else 1.
 */
static int e_prj_save_file(int k)
{
 ECNT *cn = g_prj.cn;
 int j;

 for (j = cn->mxedt; j > 0; j--)
 {
  if (!cn->f[j]->save || !e_build_window_holds(cn->f[j], g_prj.df->name[k]))
   continue;
  if (!e_build_saved(cn->f[j]))
   return(0);
  e_prj_headers_forget();
 }
 return(1);
}

/**
 * e_prj_save_headers - Save the edited headers project file @k includes.
 * Return: 0 when one could not be saved (the status row said why), else 1.
 */
static int e_prj_save_headers(int k)
{
#ifdef CHECKHEADER
 unsigned long long states = WPE_HASH_START;

 (void)e_check_header(g_prj.df->name[k], g_prj.arg, g_prj.argc, g_prj.cn, &states);
 return(!e_check_header_refused());
#else
 (void)k;
 return(1);
#endif
}

/**
 * e_prj_save_files - Save every file of the project that has edits, and the
 * headers they include, before the first compile.
 *
 * What the user gets: a save that needs his word (the file was replaced on
 * disk, or lost bytes when it was read) asks while his finger is still on the
 * key, not after the files before it compiled, in the middle of his typing.
 * A header is saved although the object of its source is stale or missing.
 * Return: 0 when one was not saved: nothing is to be built.  Else 1.
 */
static int e_prj_save_files(void)
{
 int k;

 for (k = 0; k < g_prj.df->anz; k++)
  if (!e_prj_save_file(k) || !e_prj_save_headers(k))
   return(0);
 return(1);
}

/**
 * e_prj_compile_file - Start the compile of project file @k.
 * Return: E_PRJ_WAIT: the machine goes on when the compile has ended.
 */
static int e_prj_compile_file(int k)
{
 FENSTER *f = e_prj_top();
 PIC *pic = NULL;
 int file = 0;
 char mark[E_MARK_ROOM];

 /* Before the file's own words join the line, and before the compiler
    reads the source: an edit made while it compiles is seen next time. */
 e_build_source_mark(g_prj.df->name[k], g_prj.arg, g_prj.argc, g_prj.headers, mark);
 g_prj.argc = e_add_arg(&g_prj.arg, g_prj.df->name[k], g_prj.argc, g_prj.argc);
#ifndef NO_MINUS_C_MINUS_O
 g_prj.argc = e_add_arg(&g_prj.arg, "-o", g_prj.argc, g_prj.argc);
 g_prj.argc = e_add_arg(&g_prj.arg, g_prj.ofile, g_prj.argc, g_prj.argc);
#endif
 g_prj.arg[g_prj.argc] = NULL;
 e_build_remove_stale(f, g_prj.ofile);
 e_built_step_begin(g_prj.ofile, NULL);
 e_built_step_from(mark);
 g_prj.sccs = 1;
 e_p_set_compiled_source(g_prj.df->name[k]);
 /* The child prints its own command line first (e_exec_planned), as every
    single-file build does; writing it here as well showed each command
    twice. */
 e_sys_ini();
 file = e_exec_planned(f, g_prj.arg);
 e_sys_end();
 if (!file)
 {
  if (pic) e_close_view(pic, 1);
  e_prj_end(WPE_ESC);
  return(E_PRJ_WAIT);
 }
 e_p_l_comp = 1;
 g_prj.phase = PRJ_COMPILED;
 e_p_exec(f, pic, e_prj_step_done, NULL);
 return(E_PRJ_WAIT);
}

/**
 * e_prj_plain_object - The object file @k would have by its stem alone.
 *
 * Which source is main.c, or is named after the program, is told by the stem:
 * a longer name for the object does not send it into the library.
 */
static const char *e_prj_plain_object(char *out, size_t sz)
{
 WpeProgramSource s;

 memset(&s, 0, sizeof s);
 s.name = g_prj.df->name[g_prj.k];
 s.exedir = e_prog.exedir;
 (void)wpe_progname_object(out, sz, &s);
 return(out);
}

/**
 * e_prj_is_program_object - Does the object go on the link line itself
 * (main.o, or one named after the program) rather than into the library?
 */
static int e_prj_is_program_object(void)
{
 char plain[WPE_PATH_SIZE];
 const char *base = e_prj_object_base(e_prj_plain_object(plain, sizeof plain));
 const char *program = e_prj_program();
 size_t len = strlen(program);

 if (!strcmp(base, "main.o"))
  return(1);
 return(!strncmp(program, base, len) && plain[len] == '.');
}

/**
 * e_prj_library_step_begin - A step is about to write the project's library.
 *
 * It may not hold every object until the build ends (e_prj_finish), so no
 * step of it says what it was made from.  Another editor may be building the
 * same project: a library that is not the one the step before left may lack
 * what that step put in, so this build does not call it whole.
 */
static void e_prj_library_step_begin(void)
{
 const char *library = e_prj_library();
 int ours = g_prj.lib_stepped || !g_prj.exlib;
 struct stat st;

 if (ours ? !e_build_current(library, NULL) : !e_build_stat(library, &st))
  g_prj.lib_others = 1;
 g_prj.lib_stepped = 1;
 e_built_step_begin(library, NULL);
}

/**
 * e_prj_insert - Put the object into the project's library as a step of
 * the build.
 * @next: the phase after the insert.
 */
static int e_prj_insert(enum e_prj_phase next)
{
 g_prj.phase = next;
 g_prj.libsw = 1;
 if (g_prj.lib_remove)
 {
  /* The library in the way is not one this editor built: ar makes it anew
     from the editor's own objects, so no member of the clone's survives. */
  e_build_remove_stale(e_prj_top(), e_prj_library());
  g_prj.lib_remove = 0;
 }
 e_prj_library_step_begin();
 e_make_library(e_prj_library(), g_prj.ofile, e_prj_top(), e_prj_step_done, NULL);
 return(E_PRJ_WAIT);
}

/**
 * e_prj_after_compile - File k compiled: insert it into the library when it
 * is a library object that the archive does not already take.
 */
static int e_prj_after_compile(void)
{
 g_prj.phase = PRJ_INSERTED;
 /* A library in place takes each object as it is compiled; one being made
    anew takes them all in e_prj_link_arg. */
 if (!g_prj.exlib && e_prj_library()[0] != '\0' && !e_prj_is_program_object())
  return(e_prj_insert(PRJ_INSERTED));
 return(E_PRJ_GO_ON);
}

/**
 * e_prj_drop_compile_args - Take file k's source and object off the
 * compile command, ready for the next file.
 */
static int e_prj_drop_compile_args(void)
{
 int j;

 for (j = 0; j < 3; j++) FREE(g_prj.arg[g_prj.argc-j-1])
  ;
 g_prj.argc -= 3;
 g_prj.phase = PRJ_LINK_ARG;
 return(E_PRJ_GO_ON);
}

/**
 * e_prj_link_arg - Add file k's object to the link, or to the library.
 */
static int e_prj_link_arg(void)
{
 g_prj.phase = PRJ_NEXT;
 if (e_prj_library()[0] == '\0' || e_prj_is_program_object())
 {
  e_argc = e_add_arg(&e_arg, g_prj.ofile, e_argc, e_argc);
  return(E_PRJ_GO_ON);
 }
 if (g_prj.exlib)
  return(e_prj_insert(PRJ_NEXT));
 return(E_PRJ_GO_ON);
}

/**
 * e_prj_look_at_file - The next project file: compile it, or skip to its
 * place in the link when its object is current.
 */
static int e_prj_look_at_file(void)
{
 int k = g_prj.k;
 int current;

 if (k >= g_prj.df->anz)
 {
  g_prj.phase = PRJ_RANLIB;
  return(E_PRJ_GO_ON);
 }
 /* One file listed twice is one object, built and linked once. */
 if (e_prj_listed_before(g_prj.df, k))
 {
  g_prj.phase = PRJ_NEXT;
  return(E_PRJ_GO_ON);
 }
 if (!e_prj_save_file(k))
 {
  e_prj_end_unsaved();
  return(E_PRJ_WAIT);
 }
 e_prj_object_name(k);
 current = e_prj_object_current(k);
#ifdef CHECKHEADER
 if (e_check_header_refused())
 {
  e_prj_end_unsaved();
  return(E_PRJ_WAIT);
 }
#endif
 if (current)
 {
  g_prj.phase = PRJ_LINK_ARG;
  return(E_PRJ_GO_ON);
 }
 return(e_prj_compile_file(k));
}

/**
 * e_prj_ranlib - Every file is built: index the library if it changed.
 */
static int e_prj_ranlib(void)
{
 g_prj.phase = PRJ_FINISH;
#ifdef RANLIB
 if (g_prj.libsw && e_prj_library()[0] != '\0')
 {
  FENSTER *f = e_prj_top();
  PIC *pic = NULL;
  char *ar_arg[3];
  int file = 0;

  ar_arg[0] = E_PRJ_RANLIB;
  ar_arg[1] = e_prj_library();
  ar_arg[2] = NULL;
  e_prj_library_step_begin();
  /* The child prints its command line itself (e_exec_planned). */
  e_sys_ini();
  file = e_exec_planned(f, ar_arg);
  e_sys_end();
  if (!file)
  {
   e_prj_end(-1);
   return(E_PRJ_WAIT);
  }
  e_p_exec(f, pic, e_prj_step_done, NULL);
  return(E_PRJ_WAIT);
 }
#endif
 return(E_PRJ_GO_ON);
}

/**
 * e_built_note_whole - A library holds every object: say from what.
 * @library: the library; @mark: the word of e_prj_library_mark.
 *
 * Said only at the end of the build, so a build that stopped half way leaves
 * a library the next F9 makes anew, with no file missing from it.
 */
static void e_built_note_whole(FENSTER *f, const char *library, const char *mark)
{
 struct stat st;

 if (!g_built_ready || !e_build_current(library, &st) ||
     wpe_startcmd_made_from(&g_built, library, mark))
  return;
 wpe_startcmd_note_made(&g_built, library, &st, mark);
 if (g_built.dirty && wpe_startcmd_built_save(&g_built))
  e_build_record_failed(f, E_BUILT_NOT_SAVED);
}

/**
 * e_prj_library_in_link - Is there a library of this build to link?  Not one
 * left by somebody else, and not one that no file of the project goes into.
 */
static int e_prj_library_in_link(void)
{
 return(e_prj_library()[0] != '\0' && !g_prj.lib_remove &&
        (!g_prj.exlib || g_prj.libsw));
}

/**
 * e_prj_finish - Hand the link command to F9's link step.
 */
static int e_prj_finish(void)
{
 struct dirfile *df;
 e_build_cont done = g_prj.done;
 void *data = g_prj.data;
 int k;

 if (e_prj_library_in_link())
 {
  char mark[E_MARK_ROOM];

  e_prj_library_mark(mark);
  if (!g_prj.lib_others)
   e_built_note_whole(e_prj_top(), e_prj_library(), mark);
  e_argc = e_add_arg(&e_arg, e_prj_library(), e_argc, e_argc);
 }
 freedf(g_prj.df);
 g_prj.df = NULL;
 df = e_prj_var(E_PRJ_VAR_LDFLAGS);
 if (df)
 {
  for (k = 0; k < df->anz; k++, e_argc++)
  {
   e_arg = REALLOC(e_arg, (e_argc+2)*sizeof(char *));
   e_arg[e_argc] = MALLOC(strlen(df->name[k]) + 1);
   strcpy(e_arg[e_argc], df->name[k]);
  }
  freedf(df);
 }
 e_arg[e_argc] = NULL;
 e_free_arg(g_prj.arg, g_prj.argc);
 g_prj.arg = NULL;
 g_prj.phase = PRJ_DONE;
 if (!g_prj.sccs)
 {
  e_p_exec(e_prj_top(), NULL, done, data);   /* nothing compiled: "Success" */
  return(E_PRJ_WAIT);
 }
 e_build_continue(done, e_prj_top(), 0, data);
 return(E_PRJ_WAIT);
}

/**
 * e_prj_run - Drive the project build until it waits for a step or ends.
 *
 * Each compile, ar and ranlib runs in the background; its end calls
 * e_prj_step_done, which comes back here for the next phase.
 */
static void e_prj_run(void)
{
 int wait = E_PRJ_GO_ON;

 while (wait == E_PRJ_GO_ON)
 {
  switch (g_prj.phase)
  {
   case PRJ_FILE:     wait = e_prj_look_at_file();       break;
   case PRJ_COMPILED: wait = e_prj_after_compile();      break;
   case PRJ_INSERTED: wait = e_prj_drop_compile_args();  break;
   case PRJ_LINK_ARG: wait = e_prj_link_arg();           break;
   case PRJ_NEXT:     g_prj.k++;  g_prj.phase = PRJ_FILE; break;
   case PRJ_RANLIB:   wait = e_prj_ranlib();             break;
   case PRJ_FINISH:   wait = e_prj_finish();             break;
   default:           wait = E_PRJ_WAIT;                 break;
  }
 }
 e_prj_headers_forget();
}

/**
 * e_c_project - Build the open project's files, one compile at a time, in
 * the background.
 * @f: the window the key was pressed in; @done: what runs when every file
 * is built or the first one fails, exactly once; @data: handed to @done.
 * Return: 0.
 */
int e_c_project(FENSTER *f, e_build_cont done, void *data)
{
 char cwd_saved[WPE_PATH_SIZE];
 ECNT *cn = f->ed;
 int ret, cwd_chg;

 /* The project builds in its own directory, whichever one the editor was
    started from; every later step runs where the first one did. */
 e_prj_anchor_path();
 cwd_chg = e_build_pushd(f, cwd_saved, sizeof cwd_saved);
 ret = e_prj_setup(f);
 if (ret)
 {
  /* e_prj_setup opens a fresh Messages window, closing the old one, which
     may be the window the key was pressed in: the build ends on the window
     now on top. */
  f = cn->f[cn->mxedt];
  if (cwd_chg)
   e_build_popd(cwd_saved);
  e_build_continue(done, f, ret, data);
  return(0);
 }
 g_prj.done = done;
 g_prj.data = data;
 g_prj.k = 0;
 g_prj.phase = PRJ_FILE;
 e_prj_headers_forget();
 if (e_prj_save_files())
  e_prj_run();
 else
 {
  e_prj_headers_forget();
  e_prj_end_unsaved();
 }
 if (cwd_chg)
  e_build_popd(cwd_saved);
 return(0);
}

int e_free_arg(char **arg, int argc)
{
 int i;

 for(i = 0; i < argc; i++)
  if(arg[i])
   FREE(arg[i]);
 FREE(arg);
 return(i);
}

char *e_find_var(char *var)
{
 int i;

 for(i = 0; i < p_v_n && strcmp(p_v[i]->var, var); i++);
 if(i >= p_v_n)
  return(NULL);
 else
  return(p_v[i]->string);
}

/**
 * e_find_var_raw - A project variable as the project file writes it.
 * @var: its name.
 *
 * The box shows what the file says ("$(HOME)/.local/bin/git") beside what
 * the build makes of it, so the user sees a variable's effect.
 * Return: the text before expansion, or "" when the variable is not set.
 */
const char *e_find_var_raw(const char *var)
{
 int i;

 for (i = 0; i < p_v_n; i++)
  if (!strcmp(p_v[i]->var, var) && p_v[i]->raw)
   return(p_v[i]->raw);
 return("");
}

/****************************************************/
/**** reloading watches and breakpoints from prj ****/
/**** based on p_v variable ****/

/****
  this function is called only on project opening.
  It is used for additional parsing variables from
  project file, ie for loading BREAKPOINTS and WATCHES.
****/  
  
int e_rel_brkwtch(FENSTER *f)
{
 int i;

 for (i = 0; i < p_v_n; i++)
 {
  if (!strcmp(p_v[i]->var, "BREAKPOINTS"))
  {
   e_d_reinit_brks(f,p_v[i]->string);
  }
  else if (!strcmp(p_v[i]->var, "WATCHES"))
  {
   e_d_reinit_watches(f,p_v[i]->string);
  }
 }
 return 0;
}

/****************************************************/

/****
  this function is called each time options window
  is opened. But unfortunately also reloads variables
  from project file, which is not good for WATCHES
  and BREAKPOINTS.
****/  
/**
 * e_make_prj_opt_finish - The one way out of e_make_prj_opt.
 * @save_df: the Files list of a Project window with unsaved edits, or NULL.
 *
 * Every way e_make_prj_opt can end, including the ones that stop early
 * because the project file is short or unreadable, goes through here. The
 * window the user is editing gets its own list back, and the three project
 * lists (Files, Variables, Install) are sealed whatever the file held: a
 * project with no FILES line or no install section still opens, adds,
 * edits and deletes without a list that is missing or half built.
 *
 * Return: the three project lists.
 */
static struct dirfile **e_make_prj_opt_finish(struct dirfile *save_df)
{
 int i;

 if (save_df)
 {
  if (e_p_df[0] && e_p_df[0] != save_df)
   freedf(e_p_df[0]);
  e_p_df[0] = save_df;
 }
 for (i = 0; i < 3; i++)
  wpe_listsel_seal(&e_p_df[i]);
 return(e_p_df);
}

/**
 * e_make_prj_opt_read - Read the open project's lists and settings, and say who refused.
 * @f: a window of the desktop; @why: receives the read owner's outcome,
 * WPE_READ_DONE when the project was read; @ask: what the user is asked
 * and what he answered, or NULL (see e_prj_read_open).
 * Return: the three project lists, as e_make_prj_opt.
 *
 * The project is opened once, before anything of the open project is torn
 * down, and both parses (the variables, then the install lines) read that
 * one stream.  A project the owner refuses (a pipe, a device, a file over
 * the bound, the system's refusal) or that the user would not read (another
 * file took the name) is said once in a box, and @why tells the caller that
 * no project was read: the lists and the settings are left as they were, and
 * the caller stops instead of opening a window or a box on defaults.
 */
static struct dirfile **e_make_prj_opt_read(FENSTER *f, WpeReadOutcome *why, PrjAsk *ask)
{
 int i, j, ret;
 char **tmp, *sp, *tp, text[256];
 FILE *fp;
 struct dirfile *save_df = NULL;

 memset(why, 0, sizeof *why);
 if ((fp = e_prj_read_open(f, why, ask)) == NULL)
 {
  e_prj_say_not_opened(f, e_prog.project, why);
  return(e_p_df);
 }
 i = e_find_dirty_project_window(f->ed);
 if (i > 0) {  save_df = e_p_df[0];  e_p_df[0] = NULL;  }
 if (e_p_df) freedfN(e_p_df, 3);
 e_p_df = MALLOC(3 * sizeof(struct dirfile *));
 if (!e_p_df) {  fclose(fp);  return(e_p_df);  }
 for (i = 0; i < 3; i++) e_p_df[i] = NULL;
 e_s_prog.comp_sw = 0;
 ret = e_prj_parse_vars(f, fp);
 if (ret)
 {
  fclose(fp);
  if (e_s_prog.compiler) FREE(e_s_prog.compiler);
  e_s_prog.compiler = WpeStrdup(e_default_c_compiler());
  if (e_s_prog.comp_str) FREE(e_s_prog.comp_str);
  e_s_prog.comp_str = WpeStrdup("-g");
  if (e_s_prog.libraries) FREE(e_s_prog.libraries);
  e_s_prog.libraries = WpeStrdup("");
  if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
  e_s_prog.exe_name = WpeStrdup(WPE_PROJECT_DEFAULT_PROGRAM);
  if (e_s_prog.intstr) FREE(e_s_prog.intstr);
  e_s_prog.intstr = WpeStrdup(cc_intstr);
  e_prj_library_set("");
  return(e_make_prj_opt_finish(save_df));
 }
 if (!(e_p_df[1] = wpe_listsel_new_empty())) {  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
 if (!(e_p_df[2] = wpe_listsel_new_empty())) {  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
 for (i = 0; i < p_v_n; i++)
 {
  if (!strcmp(p_v[i]->var, "CMP"))
  {
   if (e_s_prog.compiler) FREE(e_s_prog.compiler);
   e_s_prog.compiler = WpeStrdup(p_v[i]->string);
  }
  else if (!strcmp(p_v[i]->var, "CMPFLAGS"))
  {
   if (e_s_prog.comp_str) FREE(e_s_prog.comp_str);
   e_s_prog.comp_str = WpeStrdup(p_v[i]->string);
  }
  else if (!strcmp(p_v[i]->var, "LDFLAGS"))
  {
   if (e_s_prog.libraries) FREE(e_s_prog.libraries);
   e_s_prog.libraries = WpeStrdup(p_v[i]->string);
  }
  else if (!strcmp(p_v[i]->var, "EXENAME"))
  {
   if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
   e_s_prog.exe_name = WpeStrdup(p_v[i]->string);
  }
  else if (!strcmp(p_v[i]->var, "CMPMESSAGE"))
  {
   if (e_s_prog.intstr) FREE(e_s_prog.intstr);
   e_s_prog.intstr = WpeStrdup(e_interpr_var(p_v[i]->string));
  }

/**************************/
/**** 
  this is needed, because this function needs to understand that
  BREAKPOINTS and WATCHES are project variables.
  These variables will be processed later on in e_rel_brkwtch
  function.
****/  
  else if (!strcmp(p_v[i]->var, "BREAKPOINTS"))
  {
  }
  else if (!strcmp(p_v[i]->var, "WATCHES"))
  {
  }
/**************************/

  else if (!strcmp(p_v[i]->var, "LIBNAME"))
   e_prj_library_set(p_v[i]->string);
  else if (!strcmp(p_v[i]->var, "CMPSWTCH"))
  {
   if (!strcmp(p_v[i]->string, "other")) e_s_prog.comp_sw = 1;
  }
  else if (!strcmp(p_v[i]->var, "FILES"))
   e_p_df[0] = e_p_get_args(p_v[i]->string);
  else
  {
   e_p_df[1]->anz++;
   if (!(e_p_df[1]->name = REALLOC(tmp =
				e_p_df[1]->name, e_p_df[1]->anz * sizeof(char *))))
   {  e_p_df[1]->anz--;  e_p_df[1]->name = tmp;  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
   if (!(e_p_df[1]->name[e_p_df[1]->anz-1] =
			wpe_fmt_dup("%s=%s", p_v[i]->var, p_v[i]->string)))
   {  e_p_df[1]->anz--;  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
  }
 }
 if (!e_s_prog.compiler)
  e_s_prog.compiler = WpeStrdup(e_default_c_compiler());
 if (!e_s_prog.comp_str)
  e_s_prog.comp_str = WpeStrdup("-g");
 if (!e_s_prog.libraries)
  e_s_prog.libraries = WpeStrdup("");
 if (!e_s_prog.exe_name || !e_s_prog.exe_name[0])
 {
  /* A project that names no program builds a.out; Project-Options offers it */
  if (e_s_prog.exe_name) FREE(e_s_prog.exe_name);
  e_s_prog.exe_name = WpeStrdup(WPE_PROJECT_DEFAULT_PROGRAM);
 }
 if (!e_s_prog.intstr)
  e_s_prog.intstr = WpeStrdup(cc_intstr);
 rewind(fp);
 while ((tp = e_prj_fgets(text, 256, fp)))
 {
  if (text[0] == '\t') continue;
  for (i = 0; isspace(text[i]); i++);
  if (!strncmp(text+i, "install:", 8))
  {
   tp = e_prj_line_skip(text, fp);
   break;
  }
 }
 if (!tp) {  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
 while(tp && (tp = e_prj_fgets(text, 256, fp)))
 {
  for (i = 0; isspace(text[i]); i++);
  sp = text+i;
  if (sp[0] == '#')
  {
   tp = e_prj_line_skip(text, fp);
   continue;
  }
  if (text[0] != '\t') break;
  if (sp[0] == '\0') continue;
  e_p_df[2]->anz++;
  if (!(e_p_df[2]->name = REALLOC(tmp =
				e_p_df[2]->name, e_p_df[2]->anz * sizeof(char *))))
  {  e_p_df[2]->anz--;  e_p_df[2]->name = tmp;  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }
  if (!(e_p_df[2]->name[e_p_df[2]->anz-1] = MALLOC((strlen(sp) + 1))))
  {  e_p_df[2]->anz--;  fclose(fp);  return(e_make_prj_opt_finish(save_df));  }

  strcpy(e_p_df[2]->name[e_p_df[2]->anz-1], sp);
  if (!(sp = e_prj_line_whole(e_p_df[2]->name[e_p_df[2]->anz-1], fp, 1)))
  {
   e_p_df[2]->anz--;
   fclose(fp);
   e_error(e_msg[ERR_LOWMEM], 0, f->fb);
   return(e_make_prj_opt_finish(save_df));
  }
  e_prj_value_drop_newline(sp);
  e_p_df[2]->name[e_p_df[2]->anz-1] = sp;
 }
 fclose(fp);
 return(e_make_prj_opt_finish(save_df));
}

/**
 * e_make_prj_opt - Read the open project's lists and settings.
 * @f: a window of the desktop.
 * Return: the three project lists, or NULL when memory ran out or the
 * project was not read.
 *
 * A refused project, or one the user would not read because another file
 * took the name, is said (or asked) once in a box by the reader and gives
 * NULL: the settings and lists are left as they were, and the caller stops
 * instead of working on defaults it would then write into the file.
 */
struct dirfile **e_make_prj_opt(FENSTER *f)
{
 WpeReadOutcome why;
 struct dirfile **lists = e_make_prj_opt_read(f, &why, NULL);

 if (why.why != WPE_READ_DONE)
  return(NULL);
 return(lists);
}

int freedfN(struct dirfile **df, int n)
{
 int i;

 for(i = 0; i < n; i++)
  if(df[i])
   freedf(df[i]);
 FREE(df);
 return(0);
}

/**
 * e_prj_write_flags - How the open project's file may be opened for writing.
 * Return: WPE_WRITE_NOFOLLOW when a start folder's xwperc named the project,
 * else 0.
 *
 * What the user gets: a project a cloned folder names is never rewritten
 * through a link the repository committed at its name (a link to a shell
 * start-up file, say).  A project the user opened, typed or named in his own
 * configuration is his file and is followed as before.
 */
static int e_prj_write_flags(void)
{
 if (e_opt_value_from(E_OPT_SCOPE_PROGRAMMING, "Project", e_prog.project) == WPE_FROM_FOLDER)
  return(WPE_WRITE_NOFOLLOW);
 return(0);
}

/**
 * e_prj_say_write_refused - Tell why the project's file could not be opened.
 * @f: a window of the desktop; @o: the refusal.
 *
 * A link at the name of a project the start folder named has its own
 * sentence, so the user knows the folder, not the disk, is the reason and
 * that the list is still in its window; any other refusal is the owner's.
 */
static void e_prj_say_write_refused(FENSTER *f, const WpeWriteOutcome *o)
{
 char text[WPE_PATH_SIZE + 256];

 if (!o->replaced_by_link)
 {
  wpe_write_say(f, o, WPE_WRITE_THEN_PROJECT_KEPT);
  return;
 }
 snprintf(text, sizeof text,
          "%s is a link, and the xwperc of the folder you started in named this project: "
          "the project list was not written through it.  The project list is still in its "
          "window.", o->path);
 e_message(0, text, f);
}

/**
 * e_prj_write_open - Open the project's file for the list, asking when it is another file.
 * @f: a window of the desktop; @path: the project's file; @ask: how a
 * question is shaped and where its answer goes, or NULL; @o: receives the
 * outcome.
 * Return: 0 when the file may be written, or -1 (the outcome says why; a
 * user who was asked and did not say Yes leaves o->status
 * WPE_WRITE_DECLINED).  Nothing is opened for writing or cut: this is the
 * question that comes before anything is written, and the text is then
 * given to the write owner's side-file function.
 *
 * What the user gets: a project list is written into the file the editor
 * read as the project, or into one the user said Yes about, and into no
 * other (a checkout, a rename or a link may have put another project's file
 * under the name).  The first pass writes nothing when the name leads to
 * another file; after a Yes the second pass writes only the file the user
 * was asked about.
 */
static int e_prj_write_open(FENSTER *f, const char *path, PrjAsk *ask, WpeWriteOutcome *o)
{
 int rc = wpe_write_judge_own(path, e_prj_write_flags(), e_prj_hold_expect_write(path), NULL, o);
 WpeFileIdentity asked;
 PrjAnswer answer;

 if (rc == 0 || !o->ask_overwrite)
  return(rc);
 asked = o->asked;           /* the second pass clears the outcome the file was named in */
 answer = e_prj_ask_write_other(f, path, o->unsure, ask != NULL && ask->closing);
 if (ask != NULL)
  ask->answer = answer;
 if (answer != E_PRJ_ANSWER_YES)
 {
  o->ask_overwrite = 0;
  o->status = WPE_WRITE_DECLINED;
  return(-1);
 }
 return(wpe_write_judge_own(path, e_prj_write_flags(), e_prj_hold_expect_write(path), &asked, o));
}

/* The project's save in progress: what could not be written as a line of the
   file (see we_optline.h). */
static WpeOptLineW e_prj_w;

/** A tab may stand in a project setting (a flag, a command). */
#define E_PRJ_TAB_OK 1
/** A file's name holds no tab: the list splits on blanks. */
#define E_PRJ_TAB_NO 0
/** The sentence that says which project entries a save left out. */
#define E_PRJ_REFUSED_FMT \
 "Left out of the project file: %s. A name or a setting cannot hold a line break or " \
 "another control character. The rest of the project was saved."
#define E_PRJ_REFUSED_TEXT_MAX (WPE_OPTLINE_REFUSED_MAX + 200)

/* The lines the project file held before the save in progress, and the text
   they were cut from. */
static struct {
 char *text;
 const char **line;
 int n;
 int open_end;                      /* 1: its last line had no line end */
} e_prj_old;

/* The refusal the user was last told of, so one session says it once. */
static char e_prj_told[WPE_OPTLINE_REFUSED_MAX];
static unsigned long e_prj_told_sig;

/** The largest project file whose old lines are kept: as a project may be. */
#define E_PRJ_OLD_MAX ((size_t)1024 * 1024)

/**
 * e_prj_forget_told - Forget what the user was told was left out.
 *
 * Called when another project is opened: what its first save leaves out is
 * news, whatever the last project's was.
 */
static void e_prj_forget_told(void)
{
 e_prj_told[0] = '\0';
 e_prj_told_sig = 0;
 e_prj_nul_told[0] = '\0';
}

/**
 * e_prj_old_free - Let go of the old lines.
 */
static void e_prj_old_free(void)
{
 free(e_prj_old.text);
 free((void *)e_prj_old.line);
 memset(&e_prj_old, 0, sizeof e_prj_old);
}

/**
 * e_prj_old_load - Keep the project file as it is, line by line.
 * @path: the file.
 *
 * What the user gets: a setting whose new text cannot be one line keeps the
 * value the file had, so his compiler flags are not lost to a bad edit.
 * A file that cannot be read whole leaves no old lines.
 */
static void e_prj_old_load(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("project file", E_PRJ_OLD_MAX);
 WpeReadOutcome why;
 size_t len, i, nl = 0;
 int start = 1;
 char *text;

 e_prj_old_free();
 text = wpe_read_text(path, &ask, &len, &why);
 if (text == NULL)
  return;
 for (i = 0; i < len; i++)
  if (text[i] == '\n') nl++;
 e_prj_old.line = calloc(nl + 1, sizeof *e_prj_old.line);
 if (e_prj_old.line == NULL)
 {
  free(text);
  return;
 }
 e_prj_old.text = text;
 e_prj_old.open_end = len > 0 && text[len - 1] != '\n';
 for (i = 0; i < len; i++)
 {
  /* Lines are cut at line ends only: a NUL byte starts nothing. */
  if (start)
   e_prj_old.line[e_prj_old.n++] = text + i;
  start = 0;
  if (text[i] == '\n')
  {
   if (i > 0 && text[i - 1] == '\r') text[i - 1] = '\0';
   text[i] = '\0';
   start = 1;
  }
 }
}

/**
 * e_prj_put_setting - Print one "KEY=<tab>value" setting of the project file.
 * @fp: the file; @key: the setting; @value: its text.
 */
static void e_prj_put_setting(FILE *fp, const char *key, const char *value)
{
 char lead[WPE_OPTLINE_SECTION_MAX];

 if (WPE_FMT_WHOLE(lead, "%s=\t", key) != WPE_FMT_OK) return;
 (void)wpe_optline_put_assign(&e_prj_w, fp, key, lead, value, E_PRJ_TAB_OK);
}

/**
 * e_prj_put_line - Print one line of the project file made of a setting.
 * @fp: the file; @key: the setting, for the sentence; @lead: what the line
 * starts with ("CMP=<tab>") or NULL; @value: the setting's text.
 *
 * What the user gets: a text with a line break never starts a line of its own
 * in the project file; the line is left out and the save says so.
 */
static void e_prj_put_line(FILE *fp, const char *key, const char *lead, const char *value)
{
 (void)wpe_optline_put_entry(&e_prj_w, fp, key, lead, value, E_PRJ_TAB_OK);
}

/**
 * e_prj_switch_word - The word the project file names the compiler switch by.
 */
static const char *e_prj_switch_word(void)
{
 if (e_s_prog.comp_sw)
  return("other");
 return("gnu");
}

/**
 * e_prj_put_marks - Print the breakpoints and watches of the project.
 * @fp: the file.
 *
 * Each is one entry of a list joined by ";"; an entry whose text cannot be
 * one line is left out with its ";".
 */
static void e_prj_put_marks(FILE *fp)
{
 int i, wrote = 0;
 const char *sep;

 if (e_d_nbrpts > 0)
 {
  fputs("\nBREAKPOINTS=\t", fp);
  for (i = 0; i < e_d_nbrpts; i++)
  {
   sep = wrote ? ";" : NULL;
   if (wpe_optline_put_value(&e_prj_w, fp, "BREAKPOINTS", sep,
                             e_d_brk_project_name(e_d_sbrpts[i]), E_PRJ_TAB_NO) == 0)
   {
    /* the file's line as the text stands, whatever Max. Columns is */
    fprintf(fp, ":%d", e_d_brk_line_of_text(i));
    wrote = 1;
   }
  }
 }
 wrote = 0;
 if (e_d_nwtchs > 0)
 {
  fputs("\nWATCHES=\t", fp);
  for (i = 0; i < e_d_nwtchs; i++)
  {
   sep = wrote ? ";" : NULL;
   if (wpe_optline_put_value(&e_prj_w, fp, "WATCHES", sep, e_d_swtchs[i], E_PRJ_TAB_OK) == 0)
    wrote = 1;
  }
 }
 fputc('\n', fp);
}

/**
 * e_prj_say_refused - Say which project entries the save left out.
 * @f: a window of the desktop.
 */
static void e_prj_say_refused(FENSTER *f)
{
 char text[E_PRJ_REFUSED_TEXT_MAX];

 if (e_prj_w.nrefused == 0)
 {
  e_prj_told[0] = '\0';
  e_prj_told_sig = 0;
  return;
 }
 if (e_prj_w.sig == e_prj_told_sig && strcmp(e_prj_told, wpe_optline_refused(&e_prj_w)) == 0) return;
 if (WPE_FMT_WHOLE(e_prj_told, "%s", wpe_optline_refused(&e_prj_w)) != WPE_FMT_OK) return;
 e_prj_told_sig = e_prj_w.sig;
 if (WPE_FMT_SHOWN(text, E_PRJ_REFUSED_FMT, e_prj_told) < 0) return;
 e_message(0, text, f);
}

/**
 * e_prj_put_install - Print the install lines, the last thing in the project file.
 * @fp: the file.
 *
 * What the user gets: a command that ends in a backslash on the last line of
 * the file stays when the editor writes the project, with a line end behind
 * it only when the file had one (the shell reads the two differently).
 */
static void e_prj_put_install(FILE *fp)
{
 int i, last = wpe_listsel_count(e_p_df[2], 1) - 1;

 if (last < 0)
  return;
 fputs("\ninstall:\n", fp);
 for (i = 0; i < last; i++)
  e_prj_put_line(fp, "install", "\t", wpe_listsel_entry(e_p_df[2], i, 1));
 (void)wpe_optline_put_last_entry(&e_prj_w, fp, "install", "\t", wpe_listsel_entry(e_p_df[2], last, 1),
                                  E_PRJ_TAB_OK, !e_prj_old.open_end);
}

/**
 * e_prj_put_file - Print one name of the FILES list, a blank behind it.
 * @fp: the file; @name: an entry of the project window, one file whatever
 * blanks it holds.
 */
static void e_prj_put_file(FILE *fp, const char *name)
{
 char *text = e_prj_word_text(name);

 if (wpe_optline_put_value(&e_prj_w, fp, "FILES", NULL, text ? text : name, E_PRJ_TAB_NO) == 0)
  fputc(' ', fp);
 if (text)
  FREE(text);
}

/**
 * e_prj_setting_text - A setting as the project file is to hold it.
 * @key: its variable; @value: the setting, its $(NAME) replaced.
 *
 * What the user gets: Add Item leaves "-g $(INCLUDES)" as he wrote it, so a
 * later change of INCLUDES still counts.
 * Return: the file's own text while the setting is what it stands for.
 */
static const char *e_prj_setting_text(char *key, const char *value)
{
 const char *stands_for = e_find_var(key);

 return(value && stands_for && !strcmp(stands_for, value) ? e_find_var_raw(key) : value);
}

/**
 * e_prj_library_written - LIBNAME as the project file is to hold it.
 *
 * A build keeps the library as the path it hands to ar; the file's own text
 * stays while it stands for that path.
 */
static const char *e_prj_library_written(void)
{
 char path[WPE_PATH_SIZE];
 struct dirfile *df = e_p_get_var("LIBNAME");
 int same = df && df->anz > 0 && !wpe_startplan_operand(path, sizeof path, NULL, df->name[0]) &&
            !strcmp(path, e_prj_library());

 if (df) freedf(df);
 return(same ? e_find_var_raw("LIBNAME") : e_prj_setting_text("LIBNAME", e_prj_library()));
}

/**
 * e_prj_print_list - Print the open project's list and settings into its stream.
 * @fp: the stream of the project's file, open for the write.
 */
static void e_prj_print_list(FILE *fp)
{
 int i, len;

 wpe_optline_begin(&e_prj_w, e_prj_old.line, e_prj_old.n);
 fputs("#\n# xwpe - project-file: ", fp);
 (void)wpe_optline_put_comment(fp, e_prog.project);
 fputs("\n# created by xwpe version ", fp);
 (void)wpe_optline_put_comment(fp, VERSION);
 fputs("\n#\n", fp);
 for (i = 0; i < wpe_listsel_count(e_p_df[1], 1); i++)
  e_prj_put_line(fp, "variables", NULL, wpe_listsel_entry(e_p_df[1], i, 1));
 fputc('\n', fp);
 e_prj_put_setting(fp, "CMP", e_prj_setting_text("CMP", e_s_prog.compiler));
 e_prj_put_setting(fp, "CMPFLAGS", e_prj_setting_text("CMPFLAGS", e_s_prog.comp_str));
 e_prj_put_setting(fp, "LDFLAGS", e_prj_setting_text("LDFLAGS", e_s_prog.libraries));
 e_prj_put_setting(fp, "EXENAME", e_prj_setting_text("EXENAME", e_s_prog.exe_name));
 if (e_prj_library()[0])
  e_prj_put_setting(fp, "LIBNAME", e_prj_library_written());
 e_prj_put_setting(fp, "CMPSWTCH", e_prj_switch_word());
 wpe_optline_put_quoted(&e_prj_w, fp, "CMPMESSAGE", e_s_prog.intstr);
 fputs("\nFILES=\t", fp);
 for (i = 0, len = 8; i < wpe_listsel_count(e_p_df[0], 1); i++)
 {
  len += strlen(wpe_listsel_entry(e_p_df[0], i, 1));
  if (len > 80)
  {
   fprintf(fp, " \\\n\t");
   len = 1;
  }
  e_prj_put_file(fp, wpe_listsel_entry(e_p_df[0], i, 1));
 }
 fputc('\n', fp);
 e_prj_put_marks(fp);
 e_prj_put_install(fp);
}

/**
 * e_prj_render - Make the text of the open project's file in memory.
 * Return: the malloc'd text, or NULL out of memory.
 */
static char *e_prj_render(void)
{
 char *body = NULL;
 size_t len = 0;
 FILE *ms = open_memstream(&body, &len);

 if (ms == NULL)
  return(NULL);
 e_prj_print_list(ms);
 if (fclose(ms) != 0)
 {
  free(body);
  return(NULL);
 }
 return(body);
}

/**
 * e_prj_say_not_made - Say that the project was not written, and where else to put it.
 * @f: a window of the desktop; @o: the outcome of the side file.
 *
 * What the user gets: a full disk, a quota or a folder that takes no new
 * file leaves the .prj as it was, the project list stays in its window, and
 * the box names Save As, which writes it somewhere that can take it.
 */
static void e_prj_say_not_made(FENSTER *f, const WpeWriteOutcome *o, const char *kept)
{
 char base[WPE_WRITE_SENTENCE_MAX], text[WPE_WRITE_SENTENCE_MAX + WPE_PATH_SIZE + 128];

 if (o->replaced_by_link)
 {
  e_prj_say_write_refused(f, o);
  return;
 }
 if (wpe_write_sentence(base, sizeof base, o, WPE_WRITE_THEN_PROJECT_KEPT) < 0)
  return;
 if (kept != NULL && kept[0] != '\0')
 {
  if (WPE_FMT_SHOWN(text, "%s The whole new project is kept in %s. Use Save As to write it elsewhere.",
                    base, kept) < 0)
   return;
 }
 else if (WPE_FMT_SHOWN(text, "%s Use Save As to write it elsewhere.", base) < 0)
  return;
 e_message(0, text, f);
}

/**
 * e_prj_write - Write the open project's list and settings to its .prj.
 * @f: a window of the desktop; @ask: how a question about another file is
 * shaped and where its answer goes, or NULL.
 * Return: 0 when the file holds the project, -1 when not.
 *
 * The one writer of the project's file.  It hands the hold to the write
 * owner as the file the project owns, and takes back the file the owner
 * reports it wrote, so the editor's own save is never taken for another
 * file by its next read.
 */
static int e_prj_write(FENSTER *f, PrjAsk *ask)
{
 char *path, *body;
 WpeWriteOutcome o;
 WpeWriteAside side;
 int ret = 0;

 path = e_prj_path();
 if (path == NULL)
 {
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return(-1);
 }
 (void)wpe_write_aside_sweep(path, wpe_child_process_exists, NULL, 0);
 e_prj_old_load(path);
 body = e_prj_render();
 if (body == NULL)
 {
  e_prj_old_free();
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  FREE(path);
  return(-1);
 }
 e_prj_old_free();
 /* The question comes first, before anything is written; then the text is
    given to the side-file function. */
 if (e_prj_write_open(f, path, ask, &o) != 0)
 {
  free(body);
  if (o.status != WPE_WRITE_DECLINED)
   e_prj_say_write_refused(f, &o);
  FREE(path);
  return(-1);
 }
 if (wpe_write_aside_make(&side, path, e_prj_write_flags(), body, &o) != 0 ||
     wpe_write_aside_commit(&side, body, &o) != 0)
 {
  e_prj_say_not_made(f, &o, side.kept);
  wpe_write_aside_drop(&side);
  free(body);
  FREE(path);
  return(-1);
 }
 wpe_write_aside_drop(&side);
 free(body);
 e_prj_say_refused(f);
 e_prj_hold_take(&side.written, path);
 FREE(path);
 return(ret);
}

/**
 * e_wrt_prj_fl - Write the open project's list and settings to its .prj.
 * @f: a window of the desktop.
 * Return: 0 when the file holds the project, -1 when not.
 *
 * A file the system refuses is told with its reason (a read-only .prj, a
 * full disk) and "The project list is still in its window.", so the user
 * knows the edits are not lost.  The caller keeps the project window open
 * on -1.  Running out of memory for the path says so and writes nothing.
 * A link at the name of a project a start folder's xwperc named is refused
 * (e_prj_write_flags).  When the name leads to another file than the one
 * the editor read as the project the user is asked, and No leaves that file
 * as it is (-1).
 */
int e_wrt_prj_fl(FENSTER *f)
{
 return(e_prj_write(f, NULL));
}

/**
 * e_prj_update - Read the project's settings, then write its list.
 * @f: a window of the desktop; @ask: as for e_prj_write.
 * Return: 0 when the file holds the list, -1 when the project was not read
 * or the list was not written (the user was told or asked).
 *
 * Stops at the first refusal: a project the user would not read, or could
 * not be read, is never written over with settings the editor made up.
 */
static int e_prj_update(FENSTER *f, PrjAsk *ask)
{
 WpeReadOutcome why;
 struct dirfile **lists = e_make_prj_opt_read(f, &why, ask);

 if (why.why != WPE_READ_DONE || lists == NULL)
  return(-1);
 return(e_prj_write(f, ask));
}

int e_p_update_prj_fl(FENSTER *f)
{
 return(e_prj_update(f, NULL));
}

/**
 * e_prj_persist - Write the project list now, and keep it marked unsaved if that fails.
 * @f: a window of the desktop.
 * Return: 0 when the .prj holds the list, -1 when not (the user was told why).
 *
 * Add, Delete and Project Options save at once so the file never drifts
 * from the project window.  When the file refuses, the project window is
 * left marked unsaved so closing it tries again and the list is not lost
 * silently.
 */
int e_prj_persist(FENSTER *f)
{
 int i;

 if (e_wrt_prj_fl(f) == 0)
  return(0);
 i = e_find_project_window(f->ed);
 if (i > 0)
  f->ed->f[i]->save = 1;
 return(-1);
}

/**
 * e_prj_save_before_close - Write an unsaved project list before its window closes.
 * @f: the project window.
 * Return: 0 when the window may close (nothing was unsaved, or the file now
 * holds the list); -1 when the write failed and the window must stay.
 *
 * The window stays open on a failure, with the box already shown, so the
 * edits are not thrown away; fixing the file and closing again writes them.
 * Called by both close paths, so the list is written once per close.
 *
 * When the project's file is not the one the editor read (a checkout or a
 * rename put another file under the name) the box has three answers: Yes
 * reads or writes that file, No closes the window and leaves the file as it
 * is (the list in the window is lost, and the box says so), Cancel keeps the
 * window.  So a project that cannot be written is never one that cannot be
 * closed.
 */
int e_prj_save_before_close(FENSTER *f)
{
 PrjAsk ask = { 1, E_PRJ_ANSWER_YES };

 if (!f->save)
  return(0);
 if (e_prj_update(f, &ask) != 0)
 {
  if (ask.answer != E_PRJ_ANSWER_NO)
   return(-1);
  f->save = 0;       /* No: the user chose to close without writing */
  return(0);
 }
 f->save = 0;
 return(0);
}

/**
 * e_prj_file_there - Is there a file called @name, seen from the project's folder?
 *
 * What the user gets: a name typed wrong in Add Item is told from one that is
 * there, and a folder that does not answer never holds the editor.
 * Return: 1 there, 0 not there, -1 when it cannot be told: its folder is
 * silent or closed to him, or the path is too long to ask for.
 */
int e_prj_file_there(const char *name)
{
 char folder[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
 struct stat st;
 int cut;

 if (name[0] == DIRC)
  cut = wpe_path_copy(path, sizeof path, name);
 else
 {
  e_prj_folder(folder, sizeof folder);
  cut = wpe_path_join(path, sizeof path, folder, name);
 }
 if (cut || !wpe_far_answers_asked(path, WPE_FAR_ANSWER_MS))
  return(-1);
 if (stat(path, &st) == 0)
  return(1);
 return(errno == ENOENT || errno == ENOTDIR ? 0 : -1);
}

/**
 * e_prj_typed_files - The files typed in the Name field of Add Item.
 * @typed: the text.
 *
 * What the user gets: "a.c b.c" is two files, as it always was, and
 * "my file.c" is one when there is a file of that name.  For one still to be
 * written he types "my\ file.c", as the project file has it.
 * Return: the names, freed by the caller, or NULL when memory ran out.
 */
struct dirfile *e_prj_typed_files(const char *typed)
{
 int plain = !strpbrk(typed, " \t\\") || e_prj_file_there(typed) == 1;
 char *text = plain ? e_prj_word_text(typed) : WpeStrdup(typed);
 struct dirfile *df = text ? e_p_get_args(text) : NULL;

 if (text)
  FREE(text);
 return(df);
}

int e_p_add_df(FLWND *fw, int kind)
{
 char *title = NULL, str[WPE_PATH_SIZE];

 if (kind == WPE_LISTKIND_PROJECT_FILES)
  title = "Add File";
 else if (kind == WPE_LISTKIND_PROJECT_VARIABLES)
  title = "Add Variable";
 else if (kind == WPE_LISTKIND_PROJECT_INSTALL)
  title = "Add Command";
 str[0] = '\0'; /* terminate new string to prevent garbage in display */
 if (e_add_arguments(str, sizeof str, title, fw->f, 0, AltA, NULL))
  wpe_listsel_insert(fw->df, fw->nf, str);
 return(0);
}

int e_p_edit_df(FLWND *fw, int kind)
{
 char *title = NULL, *typed;
 int row;

 if (kind == WPE_LISTKIND_PROJECT_FILES)
  title = "Change Filename";
 else if (kind == WPE_LISTKIND_PROJECT_VARIABLES)
  title = "Change Variable";
 else if (kind == WPE_LISTKIND_PROJECT_INSTALL)
  title = "Change Command";
 typed = e_add_arguments_whole(wpe_listsel_name(fw->df, fw->nf, 1), title, fw->f, 0, AltA, NULL);
 if (!typed)
  return(0);
 row = wpe_listsel_set(fw->df, fw->nf, typed);
 if (row >= 0)
  fw->nf = row;
 FREE(typed);
 return(0);
}

int e_p_del_df(FLWND *fw, int kind)
{
 (void)kind;
 /* Delete removes an entry, never the blank row that ends the list, and the
    last real file stays deletable because the list is sealed. */
 wpe_listsel_remove(fw->df, &fw->nf);
 return(0);
}

int e_p_mess_win(char *header, int argc, char **argv, PIC **pic, FENSTER *f)
{
 char *tmp = MALLOC(sizeof(char));
 int i;

 tmp[0] = '\0';
 for (i = 0; i < argc && argv[i] != NULL; i++)
 {
  if(!(tmp = REALLOC(tmp, (strlen(tmp)+strlen(argv[i])+2)*sizeof(char))))
   return(-2);
  strcat(tmp, argv[i]);
  strcat(tmp, " ");
 }
 e_d_p_message(tmp, f, 1);
 FREE(tmp);
 return(0);
}

/**
 * e_new_message - Start Messages afresh for a new build.
 * @f: the window the build was asked from; it may be Messages itself (F6 to
 * Messages, then Alt-K).
 *
 * The old Messages window is closed and a new one opened.  The desktop is
 * taken before the close: when @f is the Messages window, closing it frees
 * @f, and reading the desktop through it afterwards was a use after free.
 * The old pane is found by what the editor opened and never by the title it
 * carries, so a file the user named "Messages" survives a build with its own
 * text in it.  A Messages the assistant's task was started from stays, emptied:
 * a build ends no task.
 * Return: 0, or WPE_ESC when the new window could not be opened.
 */
int e_new_message(FENSTER *f)
{
 ECNT *cn = f->ed;
 FENSTER *old = e_window_pane_find(cn, WPE_PANE_MESSAGES);

 if (e_p_m_buffer && wpe_wait_messages_clear(e_p_m_buffer) != E_BUFFER_OK)
  wpe_buffer_say_nomem(e_p_m_buffer, "the new build's messages");
 else
  g_build_first_row = 0;           /* emptied: every row from here on is the build's */
 if (old != NULL)
  (void)e_window_put_away(old);
 if (e_window_pane_open(cn, WPE_PANE_MESSAGES) == NULL)
  return(WPE_ESC);
 return(0);
}

int e_p_show_messages(FENSTER *f)
{
 FENSTER *pane = e_window_pane_open(f->ed, WPE_PANE_MESSAGES);

 if (pane == NULL)
  return(-1);
 e_window_raise(f->ed, pane);       /* the user asked to see it */
#ifdef DEBUGGER
 e_d_messages_asked_for();
#endif
 f = pane;
 if (e_window_text(f)->mxlines == 1 && wpe_row_len(e_window_text(f), 0) == 0)
 {
  e_ins_nchar(e_window_text(f), e_window_screen(f), "No Messages", 0, 0, 11);
  e_schirm(f, 1);
 }
 return(0);
}

/**
 * e_p_show_program_output - Reveal the running program's output (Ctrl-G P).
 *
 * Bound to "Output" (Ctrl-G P / Alt-F5).  In 1993 this switched the whole
 * screen to a separate "user screen" because the program shared the one
 * terminal with the editor.  With the pty architecture every byte the
 * program prints is already captured into the Messages window, so in X11
 * mode there is no separate screen to switch to -- the output lives in the
 * integrated panel.  This raises and focuses the Messages window and scrolls
 * it to the latest output, the way a modern IDE focuses its output panel:
 * the user presses Ctrl-G P and immediately sees what the program printed,
 * scrollable and in colour, with no modal popup to dismiss.
 *
 * Return: 0 always (Window-menu callback convention).
 */
int e_p_show_program_output(FENSTER *f)
{
 FENSTER *mf;

 e_p_show_messages(f);                       /* find/create + focus */
 mf = f->ed->f[f->ed->mxedt];                /* now the active window */
 if (e_window_pane(mf) != WPE_PANE_MESSAGES)
  return(0);
 if (e_window_text(mf)->mxlines > 0)
 {
  int last = e_view_output_last(e_window_text(mf));

  if (last < 0)
   last = 0;
  /* Sit at the stream write position -- the end of the last line, like a
     tailing terminal -- so output continues (and interactive input goes)
     right after the last character, not on top of it.  For a line ending
     in a newline the last line is empty, so this is column 0. */
  e_buffer_cursor_set(e_window_text(mf), last, wpe_row_len(e_window_text(mf), last));
 }
 e_messages_scroll_to_bottom(mf);
 e_schirm(mf, 1);
 return(0);
}

/**
 * e_p_file_exists - Is there a file by this name where the build ran?
 * @name: a name as a compiler printed it.
 */
static int e_p_file_exists(const char *name)
{
 struct stat st;

 if (!name || !name[0])
  return(0);
 return(stat(name, &st) == 0);
}

/**
 * e_p_unquoted_copy - A copy of @s without the blanks around it and the
 * quotes a compiler may put around a file name.
 * Return: a new string the caller frees.
 */
static char *e_p_unquoted_copy(const char *s)
{
 char *copy = MALLOC(strlen(s) + 1);

 wpe_errpat_file_token(copy, s);
 return(copy);
}

/* make writes the makefile of a failed recipe inside brackets. */
#define E_P_NAME_OPENER '['

/**
 * e_p_row_file - The file name an error row is filed under.
 * @token: the whole text the pattern's ${FILE} delimited.
 *
 * The whole token wins when it names a file, so "my file.c" and a path of
 * any length jump where the compiler said.  A pattern that lets ${FILE}
 * swallow a lead-in, as Python's "  File "t.py"", a Scala 3 heading or
 * make's "make: *** [Makefile:3: all]" do, still finds the file: the token
 * is tried from each blank or opening bracket onwards, longest first.
 * When nothing exists the whole token is kept, so the jump can say which
 * name it could not find.
 * Return: a new string the caller frees.
 */
static char *e_p_row_file(const char *token)
{
 const char *p;
 char *candidate;

 if (e_p_file_exists(token))
  return(WpeStrdup(token));
 for (p = token; *p; p++)
 {
  if (!isspace((unsigned char)*p) && *p != E_P_NAME_OPENER)
   continue;
  candidate = e_p_unquoted_copy(p + 1);
  if (e_p_file_exists(candidate))
   return(candidate);
  FREE(candidate);
 }
 return(WpeStrdup(token));
}

/* The file a pattern without ${FILE} names: the source being compiled.  A
   compiler that checks one file at a time (a68g) prints only the line. */
static char *e_p_compiled_source = NULL;

/**
 * e_p_set_compiled_source - Remember which source the next rows are about.
 * @name: the file handed to the compiler, or NULL when a step compiles no
 * single file (a link, a make).
 *
 * Lets an error row of a compiler that never repeats the file name still
 * take the user to the right file.
 */
static void e_p_set_compiled_source(const char *name)
{
 if (e_p_compiled_source)
  FREE(e_p_compiled_source);
 e_p_compiled_source = NULL;
 if (name && name[0])
  e_p_compiled_source = WpeStrdup(name);
}

/**
 * e_p_pattern_name - Name the pattern a build is using.
 * @own: 1 when the pattern is the one the user wrote (the "other" style),
 * 0 when it is the built-in GNU pattern;
 * @name: room for E_P_PATTERN_NAME_SIZE bytes.
 *
 * The row the build writes names the pattern, so the user knows which
 * setting to fix: a project's CMPMESSAGE, a language's MessageString, or,
 * when the GNU style is in use, the built-in pattern, which the user
 * replaces by switching the style to Other.
 */
static void e_p_pattern_name(int own, char name[E_P_PATTERN_NAME_SIZE])
{
 if (!own)
  snprintf(name, E_P_PATTERN_NAME_SIZE, "the built-in GNU pattern "
    "(switch the style to Other to use your own)");
 else if (e__project)
  snprintf(name, E_P_PATTERN_NAME_SIZE, "the project's CMPMESSAGE");
 else if (e_s_prog.language)
  snprintf(name, E_P_PATTERN_NAME_SIZE, "MessageString of %s",
    e_s_prog.language);
 else
  snprintf(name, E_P_PATTERN_NAME_SIZE, "the compiler's MessageString");
}

/**
 * e_p_say_refused - Record that the pattern cannot be used and why.
 * @name: what e_p_pattern_name made for the run; @reason: the owner's
 * reason, naming the token.
 *
 * The build output still reaches Messages; the row says no error row of it
 * could be recognised because of the pattern.
 */
static void e_p_say_refused(const char *name, const char *reason)
{
 WPE_FMT_SHOWN(g_build_pattern_say,
   "%s not used: %s; no error rows recognised", name, reason);
}

/**
 * e_p_say_piece - Add one remark about how the pattern was read to the row.
 * @name: what e_p_pattern_name made for the run; @piece: the remark.
 *
 * The first remark starts the row with the pattern's name; later ones follow
 * it after a semicolon, so one row says everything.
 */
static void e_p_say_piece(const char *name, const char *piece)
{
 WpeFmtText text;

 /* The row is one sentence: what does not fit ends it in "...". */
 wpe_fmt_resume_shown(&text, g_build_pattern_say, sizeof g_build_pattern_say);
 if (wpe_fmt_len(&text) == 0)
  wpe_fmt_add(&text, "%s: %s", name, piece);
 else
  wpe_fmt_add(&text, "; %s", piece);
}

/**
 * e_p_say_costly_row - Record the row the pattern was too costly for.
 * @run: the run that has just walked Messages.
 *
 * A row that takes the pattern more steps than the budget allows is left
 * unrecognised; the user learns which Messages row it was, so a pattern
 * that backtracks too much can be simplified.
 */
static void e_p_say_costly_row(const struct e_p_run *run)
{
 char piece[E_P_PATTERN_NAME_SIZE];
 int row;

 if (!run->walk)
  return;
 row = wpe_errpat_walk_costly_row(run->walk);
 if (row < 0)
  return;
 WPE_FMT_SHOWN(piece, "pattern too costly for row %d", row + 1);
 e_p_say_piece(run->name, piece);
}

/**
 * e_p_run_begin - Read the compiler's pattern and index the rows of Messages.
 * @b: the Messages buffer; @run: filled in.
 *
 * The pattern is the one of the language being compiled, or GNU's when the
 * language has none.  When it cannot be read the run holds no pattern and
 * every row of the build output stays unrecognised, so the build still ends
 * with its count line and the row that says why.
 */
static void e_p_run_begin(BUFFER *b, struct e_p_run *run)
{
 int own = e_s_prog.comp_sw != 0;
 const char *text = own ? e_s_prog.intstr : gnu_intstr;
 char diag[WPE_ERRPAT_DIAG];
 int i;

 memset(run, 0, sizeof *run);
 e_p_pattern_name(own, run->name);
 run->pat = wpe_errpat_compile(text ? text : "", diag);
 if (!run->pat)
 {
  e_p_say_refused(run->name, diag);
  return;
 }
 if (wpe_errpat_note_count(run->pat))
  e_p_say_piece(run->name, wpe_errpat_notes(run->pat));
 run->rows = MALLOC(sizeof(WpeErrRow) * (b->mxlines + 1));
 run->hits = MALLOC(sizeof(WpeErrHit) * (b->mxlines + 1));
 if (!run->rows || !run->hits)
 {
  e_p_run_end(run);
  return;
 }
 for (i = 0; i < b->mxlines; i++)
 {
  wpe_row_view(b, i, &run->rows[i].s, &run->rows[i].len);
 }
 run->walk = wpe_errpat_walk_begin(run->pat, run->rows, b->mxlines,
   e_p_compiled_source, (b->cn->edopt & ED_MESSAGES_STOP_AT) != 0);
 if (!run->walk)
  e_p_run_end(run);
}

/** Give back everything a run holds; a run that holds nothing stays empty. */
static void e_p_run_end(struct e_p_run *run)
{
 wpe_errpat_walk_end(run->walk);
 wpe_errpat_free(run->pat);
 FREE(run->rows);
 FREE(run->hits);
 memset(run, 0, sizeof *run);
}

/** The kind of an error-list row for the kind the pattern gave an entry. */
static int e_p_kind_of_hit(const WpeErrHit *hit)
{
 if (hit->kind == WPE_ERRPAT_WARNING)
  return(E_ROW_WARNING);
 return(E_ROW_ERROR);
}

/**
 * e_p_file_hit - File one entry the pattern made in the error list.
 * @k: the slot; @hit: the entry, whose file and search text pass to the list;
 * @b: the Messages buffer, which holds the row the entry shows.
 *
 * Alt-T and Enter on the row take the user to the file, line and column
 * filed here.  The file is the part of the pattern's ${FILE} that names a
 * file that exists, or the whole text so the jump can say what is missing.
 */
static void e_p_file_hit(int k, WpeErrHit *hit, BUFFER *b)
{
 err_li[k].file = e_p_row_file(hit->file);
 FREE(hit->file);
 hit->file = NULL;
 err_li[k].line = hit->line;
 err_li[k].srch = hit->srch;
 hit->srch = NULL;
 err_li[k].x = hit->x;
 err_li[k].colunit = E_COL_UNIT_DISPLAY;
 err_li[k].y = err_li[k].row = hit->row;
 err_li[k].kind = e_p_kind_of_hit(hit);
 err_li[k].text = MALLOC(strlen(wpe_row_text(b, hit->text_row, 0)) + 1);
 strcpy(err_li[k].text, wpe_row_text(b, hit->text_row, 0));
 err_li[k].text[wpe_row_len(b, hit->text_row)] = '\0';
 err_num++;
}

/**
 * e_p_hits_verdict - What the entries of one message say about the build.
 * @ret: the verdict so far; @hits, @nhits: the entries just made.
 *
 * The build fails at the first entry that stops it; a build that only made
 * warnings the pattern marks passes.
 * Return: @ret when it is already set, else -1 or 0.
 */
static int e_p_hits_verdict(int ret, const WpeErrHit *hits, int nhits)
{
 int h;

 if (ret)
  return(ret);
 for (h = 0; h < nhits; h++)
  if (hits[h].stops)
   return(-1);
 return(0);
}

/**
 * e_p_match_message - Read the message that starts at Messages row *@ii.
 * @b: the Messages buffer; @run: the pattern run; @ii: the row, moved to the
 * last row the message used; @kk: the next free slot of the error list;
 * @ret: the verdict so far.
 *
 * Each error the compiler printed becomes an entry of the list, so the user
 * can step through them with Alt-T.
 * Return: the verdict, -1 once an entry stops the build.
 */
static int e_p_match_message(BUFFER *b, struct e_p_run *run, int *ii, int *kk,
  int ret)
{
 int nh = 0, h;

 if (!run->walk)
  return(ret);
 *ii = wpe_errpat_walk_from(run->walk, *ii, run->hits, &nh);
 for (h = 0; h < nh; h++)
  e_p_file_hit(*kk + h, &run->hits[h], b);
 *kk += nh;
 return(e_p_hits_verdict(ret, run->hits, nh));
}

#endif

