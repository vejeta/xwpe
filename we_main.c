/* we_main.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*
                       Window - Editor (WE)
                           Version 1.0
                                       Copyright by F.Kruse       */

/* includes */
#include <signal.h>
#include "messages.h"
#include "edit.h"
#include "we_ai.h"      /* AI assistant config init (guarded by WPE_AI) */
#include "we_contain.h"
#include "we_features.h"
#include "we_fit.h"
#include "we_lineend.h"
#include "we_read.h"
#include "we_testdump.h"
#include "we_testseam.h"
#include "we_write.h"
#include "we_far.h"
#include "we_rundir.h"      /* the editor's temporary folder of this run */

#ifdef UNIX
#include <sys/types.h>
#include <sys/stat.h>
#include "attrb.h"
#endif

#ifdef DJGPP
#include <dpmi.h>
#endif

/* externals */
extern char *info_file;
extern char *e_hlp_str[];

extern int col_num;

extern FARBE *u_fb, *x_fb;

/* globals */
struct CNT *WpeEditor;
int fk__cursor = 0;

WOPT *eblst, *fblst, *mblst, *dblst, *xblst, *wblst, *rblst;
WOPT *ablst, *sblst, *hblst, *gblst, *oblst;

char *e_hlp, *user_shell;
WOPT *blst;
int nblst = 7;

#if MOUSE
int fk__mouse_stat = 1;
struct mouse e_mouse = {  0, 0, 0  };
#endif

/* prototypes */
int e_read_help_str(void);

/* preinitialized arrays */
char *e_msg[] = {  "Not Enough Memory",
		   "Option-File got the Wrong Version",
		   "Can\'t read Option-File",
		   "More Than 35 Windows",
		   "String NOT found",
		   "",                               /*  Number 5, unused: the write owner and the project reporter say it  */
		   "Can\'t close File",
		   "No more Undo",
		   "Execute Command: %s\n",
		   "Command not found",
		   "\nStrike <Return> to continue\n", /*  Number 10 */
		   "Not Installed",
		   "",                               /*  Number 12, unused: the write owner says it  */
		   "Can\'t write to Option-File",
		   "File failed to save",
		   "Not all files saved",             /*  Number 15  */
		   "Can\'t Print File",
		   "No more Redo",
                   "Can\'t open directory",
                   "Can\'t open HOME directory",
                   "System error",                    /*  Number 20 */
                   "Wastebasket is not available",
                   "Can\'t create directory",
                   "Can\'t access file or directory",
                   "Can\'t remove file or directory",
                   "Can\'t link file or directory",   /*  Number 25 */
                   "File already exist with \"new.dir\" name",
                   "Cannot change permissions",
                   "Can\'t rename file or directory",
                   "Can\'t open file for reading",
                   "Can\'t open file for writing",    /*  Number 30 */
                   "Can\'t allocate buffer for copying",
                   "Inconsistent copying"
		};

/* The menu bar (opt[]) is laid out from the table of we_menus.c. */

/* The bottom bars are built from the key table: see we_bars.c. */

void ECNT_Init(ECNT *cn)
{
 cn->mxedt = -1;         /* the desktop's start value: not the stack top */
 cn->curedt = 0;
 cn->edt[0] = 0;         /* the clipboard's slot: not the stack top */
 cn->fb = NULL;
 cn->print_cmd = WpeStrdup(PRNTCMD);

 cn->dirct = WpeGetCurrentDir(cn);

 strcpy(cn->fd.search, "");
 strcpy(cn->fd.replace, "");
 strcpy(cn->fd.file, SUDIR);
 cn->fd.dirct = WpeStrdup(cn->dirct);

 cn->fd.sw = 16;
 cn->fd.sn = 0;
 cn->fd.rn = 0;

 cn->sdf = cn->rdf = cn->fdf = cn->ddf = cn->wdf = cn->hdf = cn->shdf = NULL;

 /*   standard adjustments    */
 cn->dtmd = DTMD_NORMAL;
 cn->eol_default = E_EOL_LF;
 cn->autosv = 0;
 e_number_defaults(cn);
 cn->flopt = FM_REKURSIVE_ACTIONS | FM_REMOVE_INTO_WB | FM_MOVE_PROMPT |
   FM_MOVE_PROMPT | FM_PROMPT_DELETE;
 cn->edopt = ED_SOURCE_AUTO_INDENT | ED_ERRORS_STOP_AT | ED_SYNTAX_HIGHLIGHT;
}

/**
 * e_info_search_path - Build the Help > Info file-search path, xwpe's own
 * infodir first.
 *
 * `make install` drops xwpe.info in the configured infodir -- /usr/share/info on
 * a Debian (--prefix=/usr) build, but ~/.local/share/info, a Homebrew prefix, or
 * /usr/local/share/info for the from-source installs people do on macOS and the
 * BSDs.  The old path was a fixed "/usr/share/info:...", so Help > Info found the
 * manual ONLY when the prefix happened to be /usr -- elsewhere it silently fell
 * back to the system dir node.  Putting the compiled-in infodir (XWPE_INFODIR,
 * set from $(infodir) at build time) ahead of `fallback` makes Help > Info open
 * OUR manual wherever it was installed, for any --prefix.
 *
 * Return: a malloc'd "infodir:fallback" string (caller frees), or a copy of
 * fallback when XWPE_INFODIR is unset.
 */
static char *e_info_search_path(const char *fallback)
{
 char *path;
#ifdef XWPE_INFODIR
 if (XWPE_INFODIR[0])
 {
  return(wpe_fmt_dup("%s%c%s", XWPE_INFODIR, PTHD, fallback));
 }
#endif
 path = MALLOC(strlen(fallback) + 1);
 if (path)
  strcpy(path, fallback);
 return(path);
}

/* The most an option file the migration copies may be: an old xwperc is a
   few kilobytes, and one beyond this is not an option file to carry over. */
#define E_MIGRATE_MAX (1024 * 1024)
#define E_MIGRATE_WHAT "options file"   /* the noun of a refusal; the copy is best effort and says nothing */

/**
 * e_config_dir_make - Make the user's configuration folder, if it is missing.
 *
 * What the user gets: Options > Save works on a fresh machine.  The folder
 * is made readable by you alone and judged as the editor's own (a link at
 * its name is the user's choice and is followed; another user's folder is not
 * taken for it).  Best effort: when it cannot be made the options are read
 * from, and saved to, what is there, and the save says why it failed.
 */
static void e_config_dir_make(void)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_CONFIG, NULL, WPE_OWN_MAKE, &d, &o) != 0)
  return;                       /* said by the save that needs the folder */
}

/**
 * e_read_whole - Read a small file into memory.
 * @path: the file; @out: receives a malloc'd copy; @len: receives its size.
 * Return: 0, or -1 when it cannot be read whole or is over E_MIGRATE_MAX.
 */
static int e_read_whole(const char *path, char **out, size_t *len)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED(E_MIGRATE_WHAT, (size_t)E_MIGRATE_MAX);
 WpeReadOutcome o;
 char *buf;

 *out = NULL;
 buf = wpe_read_text(path, &ask, len, &o);
 if (buf == NULL) return -1;
 *out = buf;
 return 0;
}

/**
 * e_copy_legacy_options - Carry the old ~/.xwpe/xwperc over to the XDG folder.
 * @legacy: the old file.
 * Return: 0 when the new file holds it, -1 when it could not be carried over
 * (the caller then keeps reading the old one, so nothing is lost).
 *
 * The new file is made new in the configuration folder, readable by you alone;
 * a link or another user's file at its name is never written through.
 */
static int e_copy_legacy_options(const char *legacy)
{
 WpeWriteOutcome o;
 char *text;
 size_t len;
 int rc;

 if (e_read_whole(legacy, &text, &len) != 0) return -1;
 rc = wpe_write_own_bytes(WPE_OWN_CONFIG, NULL, OPTION_FILE, text, len, &o);
 FREE(text);
 return rc;
}

/**
 * e_xdg_config_paths - Where the configuration folder, its xwperc and the
 * legacy xwperc are.
 * @dir/@xdgfile/@legacy: receive the paths, each of WPE_PATH_SIZE bytes;
 * @legacy is "" when there is no home folder, so no legacy file exists.
 *
 * The places come from we_places.c: an absolute $XDG_CONFIG_HOME, else the
 * user's home.  With neither there is no configuration folder, and the call
 * fails: the editor reads no personal configuration, and never takes a
 * ".config" in the folder it was started in for one.  A path is whole or the
 * call fails: cut at some length, the configuration folder would be created,
 * and the options saved, somewhere the user never named.
 * Return: 0, or -1 when there is no place or one of them does not fit.
 */
static int e_xdg_config_paths(char *dir, char *xdgfile, char *legacy)
{
 char home[WPE_PATH_SIZE];

 legacy[0] = '\0';
 if (wpe_config_dir(dir, WPE_PATH_SIZE) != 0) return -1;
 if (wpe_path_join(xdgfile, WPE_PATH_SIZE, dir, OPTION_FILE)) return -1;
 if (wpe_user_home(home, sizeof home) != 0) return 0;
 if (wpe_path_join(legacy, WPE_PATH_SIZE, home, XWPE_HOME)) return -1;
 if (wpe_path_cat(legacy, WPE_PATH_SIZE, "/" OPTION_FILE)) return -1;
 return 0;
}

/**
 * e_legacy_exists - Is there a legacy option file to migrate?
 * @legacy: its path, or "" when there is no home folder.
 * Return: 1 when it is there.
 */
static int e_legacy_exists(const char *legacy)
{
 return legacy[0] != '\0' && access(legacy, F_OK) == 0;
}

/* The note a migration leaves in the old folder. */
#define E_MOVED_NOTE_LEAF "MOVED_TO_XDG.txt"

/**
 * e_leave_moved_note - Tell anyone who looks in the old folder where the
 * settings went.
 * @xdgfile: the new option file's path.
 *
 * Written in the old folder after the migration copy, as a new file readable
 * by you alone (never through a link); the old folder is kept as a backup,
 * not deleted.  Best effort: no note is not a failed migration.
 */
static void e_leave_moved_note(const char *xdgfile)
{
 char text[WPE_PATH_SIZE + sizeof WPE_PLACES_MOVED_NOTE_FMT + sizeof XWPE_HOME];
 WpeWriteOutcome o;

 if (WPE_FMT_WHOLE(text, WPE_PLACES_MOVED_NOTE_FMT, xdgfile, XWPE_HOME) != WPE_FMT_OK)
  return;
 if (wpe_write_own_bytes(WPE_OWN_LEGACY, NULL, E_MOVED_NOTE_LEAF, text, strlen(text), &o) != 0)
  return;
}

/* The user config file per the XDG Base Directory spec:
   $XDG_CONFIG_HOME/xwpe/xwperc (default ~/.config/xwpe/xwperc).  A legacy
   ~/.xwpe/xwperc is migrated (copied) the first time so existing settings carry
   over; if that copy fails, the legacy file is used so nothing is lost.  Returns
   a malloc'd path, or NULL when there is no configuration folder (no home
   folder is known) or its path is longer than the system allows: the editor
   then runs with its defaults and says so. */
static char *e_xdg_config_file(void)
{
 char dir[WPE_PATH_SIZE], xdgfile[WPE_PATH_SIZE], legacy[WPE_PATH_SIZE];
 char *p;
 size_t n;
 if (e_xdg_config_paths(dir, xdgfile, legacy) != 0)
  return NULL;

 e_config_dir_make();                    /* so saving here works even on a fresh box */
 if (access(xdgfile, F_OK) != 0 && e_legacy_exists(legacy)) {
  if (e_copy_legacy_options(legacy) != 0) {   /* migration failed: keep the legacy file */
   n = strlen(legacy) + 1; p = MALLOC(n); if (p) memcpy(p, legacy, n); return p;
  }
  e_leave_moved_note(xdgfile);
 }
 n = strlen(xdgfile) + 1; p = MALLOC(n); if (p) memcpy(p, xdgfile, n); return p;
}

/**
 * e_binding_trace - Append one dispatch of the key table to the file
 * XWPE_UI_TRACE names, for the tests that drive every key of a table.
 */
static void e_binding_trace(int code, int style, int context, int action)
{
 (void)style;
 wpe_ui_trace("binding context=%s code=%d action=%s", wpe_context_name(context),
              wpe_key_number(code), wpe_action_name((WpeAction)action));
}

/**
 * e_profile_is_new - Has this user never run the editor?
 *
 * The editor creates its configuration folder at every start, so "no option
 * file" is not enough: a profile is new only when there is no xwperc in the
 * configuration folder or in the legacy ~/.xwpe, and neither folder exists.
 * An installation of 1.6 has the first, an older one the second, and neither
 * is ever asked which keys it wants, so an existing user's style never
 * changes under him.  It must run before e_xdg_config_file creates the
 * folder.  An xwperc in the folder the editor was started in is a project's
 * decision, not a new profile.
 * Return: 1 when the profile is new.
 */
static int e_profile_is_new(void)
{
 char home[WPE_PATH_SIZE];
 char dir[WPE_PATH_SIZE], xdgfile[WPE_PATH_SIZE], legacy[WPE_PATH_SIZE], legacydir[WPE_PATH_SIZE];

 if (e_xdg_config_paths(dir, xdgfile, legacy) != 0)
  return 0;                        /* no configuration folder: no profile to be new */
 legacydir[0] = '\0';
 if (wpe_user_home(home, sizeof home) == 0 &&
     wpe_path_join(legacydir, WPE_PATH_SIZE, home, XWPE_HOME) != 0)
  return 0;
 if (access(OPTION_FILE, F_OK) == 0)
  return 0;
 return access(xdgfile, F_OK) != 0 && !e_legacy_exists(legacy) &&
        access(dir, F_OK) != 0 && (legacydir[0] == '\0' || access(legacydir, F_OK) != 0);
}

/**
 * e_xdg_config_file_or_none - The user's own option file, or "" when its
 * folder's path is longer than the system allows.
 *
 * "" is the state every reader of an option file treats as "there is none"
 * (e_opt_file_missing), so the editor runs with its defaults and says so.
 * It must never be NULL for the user's own file beside a start-folder
 * xwperc: NULL there means "the options come from the user's own file",
 * and a cloned folder's xwperc would then set the keys only the user may
 * set (a hook, an engine command, an endpoint).
 * Return: a malloc'd path, "" included.
 */
char *e_xdg_config_file_or_none(void)
{
 char *path = e_xdg_config_file();

 if (path)
  return path;
 return WpeStrdup("");
}

/**
 * e_open_named_arg - Open one file named on the command line.
 * @cn: the editor; @name: the file; @as_messages: set by `-pm`, taken back
 * here once the file it names is opened.
 *
 * What the user gets: `wpe -pm build.log` shows the log as the Messages window
 * with its compiler lines listed as errors; every other name is a file of
 * his own, whatever it is called.  Only the programming modes read a log as
 * messages.
 */
static void e_open_named_arg(ECNT *cn, char *name, int *as_messages)
{
 if (*as_messages && WpeIsProg())
 {
  *as_messages = 0;
  e_open_messages_file(cn, name);
  return;
 }
 e_open_named_file(cn, name);
}

/**
 * e_test_seams_start - Decide whether this run is a test run, before the run
 * notes anything about the system it is on.
 * @program: argv[0].
 *
 * A stray test variable in the user's environment changes nothing.  With the
 * test guard, a value that means nothing stops the editor here, on the
 * shell's own terminal, with the reason on stderr.  What the run was asked
 * for goes to the trace file, so a test can read it back.
 *
 * This is the first thing main does: an owner that learns a fact of this
 * system once, at the start, keeps what it learned, and a seam that plays a
 * system whose facts differ has to be armed before that look.  The read
 * owner's probe of this system's pipes, in wpe_read_note_start, is the first
 * such look.
 *
 * Return: 0, or the status the editor leaves with.
 */
static int e_test_seams_start(const char *program)
{
 const char *note;
 int n;
 int status = wpe_test_seams_begin(program);

 for (n = 0; (note = wpe_test_seams_note(n)) != NULL; n++)
  wpe_ui_trace("%s", note);
 return status;
}

/**
 * e_fit_home_start - Tell the fit owner the user's home folder, once at start,
 * so a path below it that does not fit a title or a row is shown with ~
 * before any of it is cut.  Without a known home no path gets a ~.
 */
static void e_fit_home_start(void)
{
 char home[WPE_PATH_SIZE];

 if (wpe_user_home(home, sizeof home) != 0)
 {
  wpe_fit_set_home(NULL);
  return;
 }
 wpe_fit_set_home(home);
}

/**
 * e_run_folder_say_trouble - Tell the user, once at the start, that TMPDIR could not hold the folder.
 * @cn: the editor.
 *
 * What the user gets: a TMPDIR that names no folder, or one he cannot write or that is full, is said
 * on the bottom row until the next key (what it said, why, where the folder is instead, what to do),
 * where the scratch files used to go to /tmp with no word.
 */
static void e_run_folder_say_trouble(ECNT *cn)
{
 char line[WPE_PATH_SIZE * 2];

 if (!cn || !cn->f[0] || wpe_run_folder_trouble(line, sizeof line) != 0)
  return;
 e_status_say_at_start(cn->f[0], line);
}

/** Room for the words of the sentence around the two names. */
#define E_CUT_SAVE_WORDS 256

/**
 * e_cut_saves_say - Tell the user of each Save the end of an earlier editor cut,
 * and of the rescue copies it could not put beside their files.
 * @cn: the editor.
 *
 * What the user gets: after a kill, a closed terminal or a lost display in the
 * middle of a long Save, the next start says which file may be short and where
 * the text is, instead of the user finding a cut file later.  A copy that went
 * to the state folder is named too: its terminal may have been gone when the
 * end said so.
 */
static void e_cut_saves_say(ECNT *cn)
{
 char file[WPE_PATH_SIZE], copy[WPE_PATH_SIZE], text[2 * WPE_PATH_SIZE + E_CUT_SAVE_WORDS];

 while (wpe_write_cut_save_take(file, sizeof file, copy, sizeof copy))
 {
  (void)wpe_write_cut_save_sentence(text, sizeof text, file, copy);
  (void)e_message(0, text, cn->f[cn->mxedt]);
 }
 while (wpe_write_rescue_take(file, sizeof file))
 {
  (void)wpe_write_rescue_sentence(text, sizeof text, file);
  (void)e_message(0, text, cn->f[cn->mxedt]);
 }
}

/**
 * e_far_end_fd - What makes a wait for a folder give up: an end asked for.
 * Not while the end itself asks where the copies, or the note of a cut Save, can go.
 */
static int e_far_end_fd(void)
{
 return(e_emergency_save_running() || wpe_write_asks_for_note() ? -1 : wpe_end_wake_fd());
}

/** main_start_folder_begins - Note the folder the editor starts in; from here on a
 * folder is asked before a file in it is looked at.
 * @cn: the editor.
 *
 * Done before the first look at a file of the user's, the xwperc of that folder:
 * the editor comes up although the folder, or the project it names, is on a
 * network mount that died.
 */
static void main_start_folder_begins(ECNT *cn)
{
 e_opt_note_launch_dir(cn->dirct);             /* where ./xwperc and the instructions are read */
 wpe_far_set_end(e_far_end_fd);                /* an end asked for gives up a wait for a folder */
 wpe_read_set_far_hook(wpe_far_answers, wpe_far_answers_asked);   /* a read asks the mounts on its way */
}

/** e_write_hooks_set - Tell the owner of the Save whom to tell and whom to ask. */
static void e_write_hooks_set(void)
{
 wpe_write_set_saved_hook(e_lsp_after_save);   /* a save is told to the language server */
 wpe_write_set_end_hooks(wpe_end_requested, e_err_save);   /* a Save the end finds running keeps the text */
 wpe_write_set_ahead_hook(e_err_save_ahead);    /* and before a write to a slow folder all of it is kept */
 wpe_write_set_far_hook(wpe_far_answers_asked, wpe_far_asks_no_more);   /* a Save asks a folder first */
}

#ifdef WPE_AI
/** main_assistant_begins - Give the assistant its options, and tell the owners of the Save and of the quit about it. */
static void main_assistant_begins(void)
{
 wpe_ai_config_init();  /* bake defaults + apply XWPE_AI_* env over the config */
 wpe_write_set_user_saved_hook(wpe_ai_user_saved);   /* the review knows a Save of the user's own */
 wpe_write_set_user_saving_hook(wpe_ai_user_saving); /* and what it writes over */
 wpe_ai_endwork_register();
}
#endif

/**
 * main_files_are_open - The project and the named files are open: show the File Manager when there are none.
 *
 * What the user gets: the workspace is known now, so a review of it that waits since the last time is named.
 */
static void main_files_are_open(ECNT *cn)
{
 if (cn->mxedt == 0) WpeManager(cn->f[cn->mxedt]);
#ifdef WPE_AI
 if (WpeIsProg()) wpe_ai_review_left_say(cn);
#endif
}

/** main_names_option_file - Is this argument -sf, whose value is the argument behind it? */
static int main_names_option_file(const char *arg)
{
 return strncmp(arg, "-sf", strlen("-sf")) == 0;
}

/**
 * main_option_file_args - Take from the command line which option file this run reads.
 *
 * What the user gets: -so starts with the built-in settings, -sf FILE with those of FILE.
 * An -sf that is the last word names no file and changes nothing.
 */
static void main_option_file_args(ECNT *cn, int argc, char **argv, int *so, int *sd)
{
 int i;

 for (i = 1; i < argc; i++)
 {
  if (strncmp(argv[i], "-so", strlen("-so")) == 0) *so = 1;
  else if (main_names_option_file(argv[i]) && i + 1 < argc)
  {
   *sd = 0;
   cn->optfile = WpeStrdup(argv[i+1]);
  }
 }
}

int main(int argc, char **argv)
{
 FARBE *fb;
 ECNT *cn;
 int as_messages = 0;     /* `-pm` was given: the next file is read as messages */
 int i, err = 0, g[4];
 int so = 0, sd = 1;
 char *tp;
 const char *bad_keys = NULL;
 int new_profile;

 /* What this run was asked for by a test, before anything looks at the
    system: the read owner learns this system's pipes from the probe it makes
    while it notes the descriptors below, and a seam that plays a system whose
    pipes differ is armed too late once that probe has run. */
 if (e_test_seams_start(argv[0]) != 0)
  return WPE_TEST_SEAMS_EXIT;

 /* Which descriptors the editor was started with, before anything opens one:
    a name such as /dev/fd/63 is the user's data only if its number is here. */
 wpe_read_note_start();

#ifdef WPE_AI
 /* The editor started again by itself to ask the system what the sandbox can do,
    beside the editor that waits for the answer: no screen, no files. */
 wpe_contain_self_note(argv[0]);
 if (argc == 2 && strcmp(argv[1], WPE_CONTAIN_PROBE_ARG) == 0) {
  e_ini_probe_mode();
  return wpe_contain_probe_main();
 }
#endif

 /* Non-interactive query flags, answered before any terminal/UI setup so they
    work with no controlling tty -- in scripts, pipes and packaging test suites.
    They never start the editor. */
 for (i = 1; i < argc; i++)
 {
  if (!strcmp(argv[i], "--version") || !strcmp(argv[i], "-V"))
  {
   printf("xwpe %s\n", VERSION);
   printf("%s\n", wpe_features_line());
   return 0;
  }
  if (!strcmp(argv[i], "--help"))
  {
   printf("Usage: %s [file ...]\n"
          "Wpe/Xwpe programming editor.  With no file it starts the full-screen\n"
          "editor; file arguments are opened on start.\n"
          "  --keys STYLE    key style for this run: borland or modern\n"
          "                  (also $XWPE_KEYS; the option file is not changed)\n"
          "  --version, -V   print the version and what the build contains, and exit\n"
          "  --help          print this help and exit\n", argv[0]);
   return 0;
  }
 }
 if (e_keys_session_read(argc, argv, &bad_keys) != 0)
 {
  fprintf(stderr, "%s: unknown key style '%s' (borland or modern)\n", argv[0], bad_keys);
  return 2;
 }
 if (main_names_option_file(argv[argc - 1]))
 {
  fprintf(stderr, "%s: -sf needs the name of an option file behind it\n", argv[0]);
  return 2;
 }
 new_profile = e_profile_is_new();  /* before anything makes the configuration folder */
 e_fit_home_start();

 if ((cn = (ECNT *)MALLOC(sizeof(ECNT))) == NULL) {
  printf(" Fatal Error: %s\n", e_msg[ERR_LOWMEM]);
  return 0;
 }
 ECNT_Init(cn);
 e_paint_desk_ready();
 e_layout_desk_ready();
 e_ini_unix(&argc, argv);
 e_switch_screen(1);
 fb = e_ini_farbe();
 WpeEditor = cn;
 cn->fb = fb;
 e_buffer_test_fault_arm_from_owner();
 wpe_test_dump_from_env();

 info_file = e_info_search_path(INFO_DIR);   /* our infodir first, then the system dirs */
 e_read_help_str();
 e_hlp = e_hlp_str[0];
 if (!(user_shell = getenv("SHELL"))) user_shell = DEF_SHELL;
 if (wpe_run_folder_begin() != 0)
 {
  char sentence[WPE_PATH_SIZE * 2];

  if (wpe_run_folder_failure(sentence, sizeof sentence) == 0)
   fprintf(stderr, "%s\n", sentence);
  else
   perror("Xwpe: ");
  return 1;
 }
 wpe_run_folders_sweep();
#ifdef WPE_AI
 wpe_ai_checkpoint_folders_sweep();   /* the copies an earlier editor left: removed when nothing waits for the user */
#endif

 main_option_file_args(cn, argc, argv, &so, &sd);
#ifdef PROG
 e_ini_prog(cn);
#endif
 main_start_folder_begins(cn);
 if (sd != 0)
 {
  /* Only whether the name exists: the read judges what is under it, so a
     link, a pipe or a device named xwperc is refused there and said once. */
  WpeSeen probe;
  if (!wpe_read_path_silent(OPTION_FILE) && wpe_seen_look_name(OPTION_FILE, 0, &probe) == 0)
  {
   cn->optfile = e_mkfilename(cn->dirct, OPTION_FILE);
   e_opt_use_user_file(e_xdg_config_file_or_none());   /* the keys a project may not set */
  }
  else
  {
   /* ~/.config/xwpe/xwperc (XDG), legacy migrated; "" when its folder's
      path is longer than the system allows. */
   cn->optfile = e_xdg_config_file_or_none();
  }
 }
 if (so == 0) err = e_opt_read(cn);
 e_keys_migrate(cn);          /* a 1.6 CUA profile becomes Modern, once */
 e_keys_session_apply(cn);    /* --keys and $XWPE_KEYS over the file, this run only */
#ifdef DEBUGGER
 wpe_binding_set_session_probe(e_d_session_runs);   /* F10 steps while a session is open */
#endif
 e_write_hooks_set();
 if (getenv("XWPE_UI_TRACE"))
  wpe_binding_set_trace(e_binding_trace);
#ifdef WPE_AI
 main_assistant_begins();
#endif
 e_window_pane_open(cn, WPE_PANE_CLIPBOARD); /* Clipboard (must first read option file) */
 if ((tp = getenv("INFOPATH")) != NULL)
 {
  if (info_file) FREE(info_file);
  info_file = e_info_search_path(tp);    /* keep our infodir ahead of $INFOPATH too */
 }
 blst = eblst_bar;
 e_ini_desk(cn);
 e_use_editor_bar(cn->f[0], eblst);
#if MOUSE
 g[0] = 4; g[2] = 0; g[3] = 0;
 fk_mouse(g);
 g[0] = 1;
 fk_mouse(g);
#endif
 /* this error comes from reading the options file */
 e_opt_report_refused(cn);   /* an option file the owner refused, before any bad line of the one used */
 if (err == ERR_READ_OPF) e_opt_report_unreadable(cn);
 else if (err > 0) e_error(e_msg[err], 0, cn->fb);
 e_opt_say_ignored_keys(cn);
 e_number_say_refused(cn);   /* joined to the line above, when there is one */
 e_run_folder_say_trouble(cn);   /* a TMPDIR that could not hold the folder, said once on the status row */
 e_opt_say_file_missing(cn, E_OPT_NOT_READ);
 e_cut_saves_say(cn);
 if (e_keys_notice_wanted()) e_keys_notice_shown(cn);
 if (new_profile && e_keys_ask_allowed()) e_keys_first_run(cn);
 if (WpeIsProg()) WpeSyntaxReadFile(cn);
#ifdef UNIX
 for (i = 1; i < argc; i++)
  if (!strcmp(argv[i], "-r")) e_recover(cn);
#endif
 for (i = 1; i < argc; i++)
 {
  if (*argv[i] == '-')
  {
   if (*(argv[i]+1) == 's' && *(argv[i]+2) == 'f') i++;
   else if (e_keys_arg_takes_value(argv[i])) i++;   /* the style, not a file */
#if defined(UNIX) && defined(PROG)
   else if (*(argv[i]+1) == 'p' && *(argv[i]+2) == 'm') as_messages = 1;
#endif
   continue;
  }
  else e_open_named_arg(cn, argv[i], &as_messages);
 }
 main_files_are_open(cn);
 do
 {
  e_window_reap(cn);   /* nothing below holds a window that ended before this turn */
  if (cn->mxedt == 0)
  {
   /* No user windows left: cn->f[0] is the internal clipboard "Buffer" and
      must NEVER be drawn as a real editor window (no frame, no [X], not
      draggable).  Repaint the desktop, clear the status hints leftover from
      whichever window was last active, hide the cursor and drive the top
      menu bar.  Picking File>New / File-Manager / etc. bumps mxedt and the
      next iteration resumes the normal editor / FM dispatch. */
   e_show_empty_desk(cn);
   i = WpeHandleMainmenu(-1, cn->f[0]);
  }
  else if (cn->f[cn->mxedt]->dtmd == DTMD_FILEMANAGER) i = WpeHandleFileManager(cn);
  else if (cn->f[cn->mxedt]->dtmd == DTMD_DATA) i = e_data_eingabe(cn);
  else i = e_eingabe(cn);
  if (i == WPE_RESULT_QUIT) i = e_quit(cn->f[cn->mxedt]);
 }
 while (i != WPE_RESULT_QUIT);
 WpeExit(0);
 return 0;
}

/* The editor-window bars: the ones that name F9 have one more entry than
   the plain one.  The debug bar belongs here too, so a window that gets
   it paints and takes clicks on exactly its own entries. */
static WOPT *const e_editor_bars[] = {
 eblst_bar, eblst_prog_bar, eblst_lsp_bar,
 dblst_src_bar, dblst_run_bar, dblst_run_asks_bar,
#ifdef WPE_AI
 eblst_ai_bar, eblst_lspai_bar,
#endif
};

#define E_EDITOR_BARS ((int)(sizeof(e_editor_bars) / sizeof(e_editor_bars[0])))

/**
 * e_is_editor_bar - Is @bar one of the editor-window bars?
 */
static int e_is_editor_bar(WOPT *bar)
{
 int i;

 for (i = 0; i < E_EDITOR_BARS; i++)
  if (e_editor_bars[i] == bar)
   return(1);
 return(0);
}

/**
 * e_editor_bar_size - How many entries an editor-window bar has.
 * @bar: one of the editor bars.
 *
 * The bars of the programming modes name F9 and have one entry more than
 * the plain editor's, and the CUA style's bars have fewer than the
 * Borland style's, so the count travels with the bar: a window that
 * changes bar (the AI switch, the CUA keys) paints and takes clicks on
 * exactly the entries its new bar has in the style in use.
 * Return: the number of entries, 0 for a bar that is not an editor bar.
 */
int e_editor_bar_size(WOPT *bar)
{
 return(e_is_editor_bar(bar) ? e_bar_length(bar) : 0);
}

/**
 * e_use_editor_bar - Give an editor window @bar, with its entry count.
 * @f: the window; @bar: one of the editor bars.
 */
void e_use_editor_bar(FENSTER *f, WOPT *bar)
{
 f->blst = bar;
 f->nblst = e_editor_bar_size(bar);
}

/**
 * e_plain_editor_bar - The bar of an editor window with no language
 * server and no assistant.
 * @style: WPE_STYLE_*.
 *
 * wpe and xwpe show F9, which builds there; we does not build and keeps
 * the classic bar.
 */
WOPT *e_plain_editor_bar(int style)
{
 if (WpeIsProg())
  return(eblst_prog_bar);
 return(eblst_bar);
}

/**
 * e_use_style_bars - Make the bars of a key style the ones every kind of window
 * draws from.
 * @style: WPE_STYLE_*.
 *
 * Every bar is one array that windows point at; this fills them for the style
 * and names the plain editor bar the style and the mode call for.
 */
static void e_use_style_bars(int style)
{
 e_bars_use_style(style);
 eblst = e_plain_editor_bar(style);
 fblst = fblst_bar; mblst = mblst_bar; dblst = dblst_bar;
 xblst = xblst_bar; wblst = wblst_bar; rblst = rblst_bar; ablst = ablst_bar;
 sblst = sblst_bar; hblst = hblst_bar; gblst = gblst_bar; oblst = oblst_bar;
}

/**
 * e_switch_blst - The key style changed: draw the bars again for it.
 * @cn: the editor.
 *
 * The bars are filled for the new style and every editor window takes the
 * bar its style offers, with the length that style gives it.  The debugger's
 * bar belongs to the Borland style alone, so the editor bars are all picked
 * again.
 */
int e_switch_blst(ECNT *cn)
{
 e_use_style_bars(wpe_binding_style(cn->edopt));
 e_refresh_editor_bars(cn);
 return(0);
}

#ifdef WPE_AI
extern int wpe_ai_enabled(void);                   /* runtime AI toggle (ED_AI_ENABLE bit) */

/**
 * e_ai_bar_wanted - Should an editor file window show the "Alt-A AI" bar entry?
 *
 * Only when the assistant is enabled AND the editor runs in programming mode
 * (wpe, xwpe).  Under we the assistant's key is not bound and a click on the
 * entry would open nothing, so the plain editor keeps its classic bar and the user is not
 * shown a key that does something else.
 */
int e_ai_bar_wanted(void)
{
 if (!wpe_ai_enabled()) return 0;
 if (!WpeIsProg()) return 0;
 return 1;
}
#endif

#ifdef DEBUGGER
extern int e_lsp_has_server(FENSTER *);  /* of the kind of file, installed or not */
extern const char *e_lsp_server_label(FENSTER *);  /* its name, after a look on PATH */

/**
 * e_lsp_bar_wanted - Should an editor window show the language-server bar?
 * @f: the window.
 *
 * Only in the programming modes, where Alt-Q reaches the server: under we
 * the whole programming layer is off, and the bar would offer a key and
 * an F9 that do nothing there.
 */
int e_lsp_bar_wanted(FENSTER *f)
{
 if (!WpeIsProg())
  return(0);
 return(e_lsp_has_server(f));
}
#endif

/**
 * e_editor_bar_for - The editing bar a file window shows right now.
 * @f: the window; @style: the key style.
 *
 * One place decides which editing keys a file window offers, so a window
 * never keeps a bar that a change made wrong: the assistant switched off, a
 * language server that answered for a different file.  A file with both a
 * server and the assistant gets the combined bar, so neither hint is lost.
 * Return: the bar to give the window.
 */
static WOPT *e_editor_bar_for(FENSTER *f, int style)
{
#ifdef WPE_AI
#ifdef DEBUGGER
 if (e_ai_bar_wanted() && e_lsp_bar_wanted(f))
  return(eblst_lspai_bar);
#endif
 if (e_ai_bar_wanted())
  return(eblst_ai_bar);
#endif
#ifdef DEBUGGER
 if (e_lsp_bar_wanted(f))
  return(eblst_lsp_bar);
#endif
 return(e_plain_editor_bar(style));
}

/**
 * e_debug_bar_wanted - Should the editor windows show the debugger's bar?
 * @cn: the editor.
 *
 * Only while a session runs; both key styles have decided debugger keys and
 * the bar names the ones of the style in use.
 * Return: 1 when the debugger's bar is the one to show.
 */
int e_debug_bar_wanted(ECNT *cn)
{
#ifndef DEBUGGER
 return(0);
#else
 (void)cn;
 return(e_d_session_runs());
#endif
}

/**
 * e_bottom_bar_repaint - Draw the bottom row again from the active window.
 * @cn: the editor.
 *
 * A bar chosen after the window was drawn (a session that started, the
 * assistant switched off) reaches the screen at once, so the user reads the
 * keys that work now instead of the ones the last repaint happened to show.
 */
void e_bottom_bar_repaint(ECNT *cn)
{
 FENSTER *f = cn->f[cn->mxedt];

 if (!f || !f->fb)
  return;
 e_row_bar_take(f);
 e_pr_uul(cn->fb);
 e_refresh();
}

/**
 * e_debug_program_runs - Does the debugger's bar say the program runs?
 * @cn: the editor.
 * Return: 1 while the program runs under the debugger in the Borland style.
 */
static int e_debug_program_runs(ECNT *cn)
{
#ifndef DEBUGGER
 return(0);
#else
 return(e_debug_bar_wanted(cn) && e_d_program_runs());
#endif
}

/**
 * e_is_messages_window - Is @f the Messages window?
 */
static int e_is_messages_window(FENSTER *f)
{
 return(f && e_window_pane(f) == WPE_PANE_MESSAGES);
}

/**
 * e_run_bar_for - The bar of a window while the program runs.
 * @f: the window.
 *
 * What the user gets: where the program's input goes, all the time it runs
 * and not only after a refused key.  In Messages the row says that he types
 * to the program, anywhere else that its input is in Messages.  A program
 * the editor can give no input (a68g, the debug adapters) has the short row.
 */
static WOPT *e_run_bar_for(FENSTER *f)
{
#ifdef DEBUGGER
 if (e_d_run_takes_typed_text())
  return(e_is_messages_window(f) ? dblst_run_input_bar : dblst_run_asks_bar);
#endif
 (void)f;
 return(dblst_run_bar);
}

/** e_is_run_bar - Is @bar one a window has only while the program runs? */
static int e_is_run_bar(const WOPT *bar)
{
 return(bar == dblst_run_bar || bar == dblst_run_asks_bar || bar == dblst_run_input_bar);
}

/**
 * e_use_run_bar - Give a debug window the bar that names Pause while the
 * program runs, and its own bar back when the program stops.
 * @f: the window; @running: whether the program runs under the debugger;
 * @own_bar: the window's bar when the program does not run.
 *
 * The program's output makes Messages the window the user types in, so it
 * is the window on top for most of a run under gdb: its bar must name Pause
 * too, or a terminal user whose Ctrl-Break never arrives would have nothing
 * to click.  The Watches and Stack windows read the same: while the program
 * runs, Trace, Step and Run are refused and a bar that names them lies.
 */
static void e_use_run_bar(FENSTER *f, int running, WOPT *own_bar)
{
 if (running)
 {
  f->blst = e_run_bar_for(f);
  f->nblst = e_bar_length(f->blst);
 }
 else if (e_is_run_bar(f->blst))
 {
  f->blst = own_bar;
  f->nblst = e_bar_length(own_bar);
 }
}

/**
 * e_is_debug_pane - Is @f the Watches or the Stack window?
 */
static int e_is_debug_pane(FENSTER *f)
{
 int pane = f ? e_window_pane(f) : WPE_PANE_FILE;

 return(pane == WPE_PANE_WATCHES || pane == WPE_PANE_STACK);
}

/**
 * e_refresh_editor_bars - Re-pick every editor window's bottom bar.
 * @cn: the editor.
 *
 * Called when a debug session starts or ends, when the assistant's runtime
 * toggle flips in Options > AI, and when the key style changes: without it an
 * open window keeps the bar it was given when it was opened, so the user is
 * shown keys that no longer do what they say.  Only the swappable file bars
 * are touched; Help, Watches and Stack keep their own, and Messages keeps
 * its own except while the program runs (see e_use_messages_bar).
 */
void e_refresh_editor_bars(ECNT *cn)
{
 e_pick_editor_bars(cn);
 e_status_stand_gives_way();
 e_bottom_bar_repaint(cn);
}

static int e_row_bar_waits;     /* the row names an older bar: a box is owed to the user first */

/**
 * e_row_bar_take - The one place where the bottom row's bar is chosen: the bar of window @f.
 * @f: the window whose bar the row is to name.
 *
 * What the user gets: a stop whose box opens at the key loop's turn does not
 * name the stepping keys under that box, where they do nothing.  While such a
 * box is owed the choice stays the one from before; the row itself is drawn
 * as always, so it is never empty.
 */
void e_row_bar_take(FENSTER *f)
{
 e_row_bar_waits = wpe_paint_notices_kept() > 0;    /* choose anew only when no notice is left to show */
 if (e_row_bar_waits)
  return;
 blst = f->blst;
 nblst = f->nblst;
}

/**
 * e_row_bar_after_box - A box that was owed has gone: name the keys that work now.
 * @cn: the editor.
 *
 * Does nothing when no choice of the row's bar waited for the box.
 */
void e_row_bar_after_box(ECNT *cn)
{
 if (e_row_bar_waits)
  e_bottom_bar_repaint(cn);
}

/**
 * e_give_pane_bar - Give Messages, Watches or the Stack window the bar for
 * what the program does now.
 * @f: the window.
 *
 * Asked for each one open when the program starts or stops, and for one that
 * opens meanwhile: Messages opened for a program that asks says at once that
 * what he types goes to it.
 * Return: 1 when @f is one of the three.
 */
int e_give_pane_bar(FENSTER *f)
{
 int messages = e_is_messages_window(f);

 if (!messages && !e_is_debug_pane(f))
  return(0);
 e_use_run_bar(f, e_debug_program_runs(f->ed), messages ? mblst_bar : dblst_bar);
 return(1);
}

/**
 * e_pick_editor_bars - Choose every editor window's bottom bar, without
 * drawing the bottom row.
 * @cn: the editor.
 *
 * For a change that happens while a box may be in front: the bars are set
 * now and the row is drawn (e_bottom_bar_repaint) once the box is gone,
 * so the row under a box keeps showing the bar that box's window had.
 */
void e_pick_editor_bars(ECNT *cn)
{
 int i, style = wpe_binding_style(cn->edopt);
 int debugging = e_debug_bar_wanted(cn);

 for (i = 0; i <= cn->mxedt; i++)
 {
  FENSTER *f = cn->f[i];

  if (e_give_pane_bar(f))
   continue;
  if (!e_is_editor_bar(f->blst))
   continue;                            /* not an editor-file bar -- leave it   */
  if (!debugging || !e_give_debug_bar(f))
   e_use_editor_bar(f, e_editor_bar_for(f, style));
 }
}

/**
 * e_give_debug_bar - Give a source window the debugger's bar while a
 * session runs.
 * @f: a file window.
 *
 * Used for every source window, the ones open when the session starts and
 * the ones it opens later (a step into another file, a stop in a file not
 * yet open, F3 in the middle of a session), so F4 is Go to cursor in each
 * of them and none shows the editing keys until the session ends.  While
 * the program runs the bar names Pause and the keys that work then; at a
 * stop it names the stepping keys.
 * Return: 1 when the window got the debugger's bar.
 */
int e_give_debug_bar(FENSTER *f)
{
 if (!f || !e_debug_bar_wanted(f->ed))
  return(0);
#ifdef DEBUGGER
 if (e_d_program_runs())
  e_use_editor_bar(f, e_run_bar_for(f));
 else
  e_use_editor_bar(f, dblst_src_bar);
#endif
 return(1);
}

/**
 * e_give_opened_file_bar - Give the window of a file that was just opened its
 * bar: the debugger's while a session runs, else the editing bar for the file.
 * @f: the window, which has its file's name.
 *
 * What the user gets: the first frame names the keys that work in this file,
 * and the language server of its language, also one installed since the last
 * look on PATH: opening a file looks there again, drawing does not.
 */
void e_give_opened_file_bar(FENSTER *f)
{
#ifdef DEBUGGER
 if (e_lsp_bar_wanted(f))
  (void)e_lsp_server_label(f);
#endif
 if (!e_give_debug_bar(f))
  e_use_editor_bar(f, e_editor_bar_for(f, wpe_binding_style(f->ed->edopt)));
}

/**
 * e_bar_offers_goto_cursor - Does this window's bar offer F4 Go to cursor?
 * @f: the window F4 was pressed in.
 *
 * F4 runs to the cursor only where the bottom row says it does: a source
 * window during a session.  In Messages, Watches or Stack, and in the CUA
 * style, F4 keeps doing what it did before.
 * Return: 1 when F4 is Go to cursor in @f.
 */
int e_bar_offers_goto_cursor(FENSTER *f)
{
 return(f && f->blst == dblst_src_bar);
}

/* Render the empty desktop shown when no user windows are open.  Keep blst
   pointing at a valid array (defensive: e_pr_uul indexes blst[i] up to nblst-1)
   but force nblst=0 so the bottom hint bar is BLANK -- the previous window's
   hints (FM "Edit Move COpy Remove ^W Close W. Alt-X Quit" etc.) would
   otherwise stay on screen and lie about what is currently actionable.  Then
   repaint background + top menu bar via e_ini_desk and hide the cursor (the
   internal clipboard Buffer at f[0] has no visible frame to host it). */
void e_show_empty_desk(ECNT *cn)
{
 blst = eblst_bar;
 nblst = 0;
 e_ini_desk(cn);
 fk_cursor(0);
 e_refresh();
}

void e_ini_desk(ECNT *cn)
{
 extern int e_mn_men;
 extern OPT opt[];
 int i;

 e_use_style_bars(wpe_binding_style(cn->edopt));
 /* Pack the project (Data window) status bar compactly like the editor bar,
    leaving the right edge free for the "Project: <name>" label drawn by
    e_pr_uul. Two-column gap matches the editor's button spacing. */
 e_pack_button_bar(oblst, 5, 0, 2);
 e_cls(cn->fb->df.fb, cn->fb->dc);
 e_blk(MAXSCOL, 0, 0, cn->fb->mt.fb);

 /* put out the main menu */
 for (i = 0; i < MENOPT; ++i)
 {
    e_pr_str_wsd(opt[i].x, 0, opt[i].t, cn->fb->mt.fb, 0, 1, cn->fb->ms.fb,
                 ( i == 0 ? 0 : opt[i].x-e_mn_men),
                 (i == MENOPT-1) ? MAXSCOL-1 : opt[i+1].x-e_mn_men-1);
 }

 e_pr_uul(cn->fb);
}

void FARBE_Init(FARBE *fb)
{
 fb->er = e_s_x_clr(15,4);  /*  Editor Frames         */
 fb->et = e_s_x_clr(11,4);  /*  Editor Text           */
 fb->ez = e_s_x_clr(4,7);   /*  Editors Text highlighted  */
 fb->es = e_s_x_clr(10,4);  /*  Editors Window-Button */
 fb->ek = e_s_x_clr(11,6);  /*  Editors highlighted (find) */
 fb->em = e_s_x_clr(4,6);   /*  Mouse slider bar         */
 fb->mr = e_s_x_clr(0,7);   /*  Menu Frame             */
 fb->mt = e_s_x_clr(0,7);   /*  Menu Text               */
 fb->mz = e_s_x_clr(0,2);   /*  Menu Text highlighted      */
 fb->ms = e_s_x_clr(1,7);   /*  Menu-Switch           */
 fb->nr = e_s_x_clr(0,7);   /*  Options/Data/FileManager Frame + title: black
                               on light-grey. Was (15,7) white-on-white, which
                               made the frame border and the window TITLE
                               (drawn in this colour by e_std_rahmen) invisible
                               on Options, Message, File-Manager and Project
                               (Data) windows. */
 fb->nt = e_s_x_clr(0,7);   /*  Options Text           */
 fb->nsnt = e_s_x_clr(11,7);/*  Options Text-Switch  */
 fb->ne = e_s_x_clr(1, 7);  /*  Options Window-Button */
 fb->fr = e_s_x_clr(15,4);  /*  Editor Control Bar (?) (Schreibleiste) passive */
 fb->fa = e_s_x_clr(15,5);  /*  Field active: white on magenta (unique focus) */
 fb->ft = e_s_x_clr(0,6);   /*  Data Text		  */
 fb->fz = e_s_x_clr(15,2);  /*  Data active highlighted	  */
 fb->frft = e_s_x_clr(15,6);/*  Data passive highlighted	  */
 fb->fs = e_s_x_clr(0,6);   /*  Switch Text		  */
 fb->nsft = e_s_x_clr(15,6);/*  Switch shortcut (white on cyan)  */
 fb->fsm = e_s_x_clr(15,5); /*  Switch active: white on magenta (matches focus) */
 fb->nz = e_s_x_clr(0,6);   /*  Button passive: black on cyan (neutral) */
 fb->ns = e_s_x_clr(15,6);  /*  Button shortcut: white on cyan  */
 fb->nm = e_s_x_clr(15,1);  /*  Button active: white on red (action) */
 fb->hh = e_s_x_clr(12,6);  /*  Help Header		  */
 fb->hb = e_s_x_clr(11,2);  /*  Help Button		  */
 fb->hm = e_s_x_clr(10,4);  /*  Help highlighted		  */
 fb->df = e_s_x_clr(7,0);   /*  Background		  */
 fb->of = e_s_x_clr(8,0);   /*  void	(unused)	  */
 fb->db = e_s_x_clr(0,1);   /*  Breakpoint: black on Red3             */
 fb->dy = e_s_x_clr(0,10);  /*  Debugger Stop (current line): black on
                                Green.  Was Blue(12)-on-Turquoise(6), which is
                                low-contrast against the Dark Slate Blue editor
                                background; a green bar reads clearly as
                                "executing here" and stays distinct from the
                                red breakpoint bar. */
 fb->ct = e_s_x_clr(11, 4); /*  C-Prog. Text                 */
 fb->cr = e_s_x_clr(15, 4); /*  C-Prog. res. Words           */
 fb->ck = e_s_x_clr(13, 4); /*  C-Prog. Constants (bright magenta on blue) */
 fb->cp = e_s_x_clr(10, 4); /*  C-Prog. Pre-processor         */
 fb->cc = e_s_x_clr( 7, 4); /*  C-Prog. Comments               */
 /* The AI pane's roles on its blue background: the user's words stand out in
    white, the machinery steps back in the grey of a comment, a line that
    waits for a key wears a dialog's default-button green, an error is red. */
 fb->aiu = e_s_x_clr(15, 4); /*  AI pane: user, white on blue        */
 fb->aim = e_s_x_clr( 7, 4); /*  AI pane: machinery, light grey      */
 fb->aia = e_s_x_clr(15, 2); /*  AI pane: attention, white on green  */
 fb->aie = e_s_x_clr( 9, 4); /*  AI pane: error, light red           */
 /* A breakpoint the debugger has not confirmed: the breakpoint's red as the
    text colour on the editor's own background, so it reads as the outline of
    the solid red bar. */
 fb->du = e_s_x_clr( 1, 4); /*  Breakpoint not confirmed: red on blue */
 fb->dc = ' ';
 fb->ws = 7;
}

FARBE *e_ini_farbe()
{
 if (WpeIsXwin())
 {
  if (!x_fb)
   x_fb = WpeMalloc(sizeof(FARBE));
  FARBE_Init(x_fb);
  return x_fb;
 }
 else
 {
  if (!u_fb)
   u_fb = WpeMalloc(sizeof(FARBE));
  if (col_num)
  {
   FARBE_Init(u_fb);
  }
  else
  {
   u_fb->er = e_n_t_clr(0);
   u_fb->et = e_n_t_clr(0);
   u_fb->ez = e_n_t_clr(A_REVERSE);
   u_fb->es = e_n_t_clr(0);
   u_fb->ek = e_n_t_clr(A_UNDERLINE);
   u_fb->em = e_n_t_clr(A_STANDOUT);
   u_fb->mr = e_n_t_clr(A_STANDOUT);
   u_fb->mt = e_n_t_clr(A_STANDOUT);
   u_fb->mz = e_n_t_clr(0);
   u_fb->ms = e_n_t_clr(0);
   u_fb->nr = e_n_t_clr(A_STANDOUT);
   u_fb->nt = e_n_t_clr(A_REVERSE);
   u_fb->nsnt = e_n_t_clr(A_BOLD);
   u_fb->ne = e_n_t_clr(0);
   u_fb->fr = e_n_t_clr(0);
   u_fb->fa = e_n_t_clr(A_REVERSE);
   u_fb->ft = e_n_t_clr(0);
   u_fb->fz = e_n_t_clr(A_STANDOUT);
   u_fb->frft = e_n_t_clr(0);
   u_fb->fs = e_n_t_clr(0);
   u_fb->nsft = e_n_t_clr(A_BOLD);
   u_fb->fsm = e_n_t_clr(A_BOLD);
   u_fb->nz = e_n_t_clr(0);
   u_fb->ns = e_n_t_clr(A_BOLD);
   u_fb->nm = e_n_t_clr(A_BOLD);
   u_fb->hh = e_n_t_clr(A_REVERSE);
   u_fb->hb = e_n_t_clr(A_REVERSE);
   u_fb->hm = e_n_t_clr(A_BOLD);
   u_fb->of = e_n_t_clr(A_STANDOUT);
   u_fb->df = e_n_t_clr(0);
   u_fb->db = e_n_t_clr(A_STANDOUT);
   u_fb->dy = e_n_t_clr(A_STANDOUT);
   u_fb->ct = e_n_t_clr(0);
   u_fb->cr = e_n_t_clr(0);
   u_fb->ck = e_n_t_clr(0);
   u_fb->cp = e_n_t_clr(0);
   u_fb->cc = e_n_t_clr(0);
   /* No colour: the user's words bold, the machinery dim, a line awaiting a
      key in reverse, an error bold. */
   u_fb->aiu = e_n_t_clr(A_BOLD);
   u_fb->aim = e_n_t_clr(A_DIM);
   u_fb->aia = e_n_t_clr(A_REVERSE);
   u_fb->aie = e_n_t_clr(A_BOLD);
   u_fb->du = e_n_t_clr(A_UNDERLINE);   /* not confirmed: underlined */
   u_fb->dc = 0x20;
   u_fb->ws = 0;
  }
  return u_fb;
 }
}

void e_free_find(FIND *fd)
{
 if (fd->dirct)
 {
  free(fd->dirct);
  fd->dirct = NULL;
 }
}

