/* we_homehold.c -- what a command may not write when the workspace is the user's home.  See we_homehold.h. */
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

#include "we_fmt.h"
#include "we_homehold.h"
#include "we_path.h"
#include "we_places.h"
#include "we_read.h"
#include "we_testseam.h"

extern char **environ;

/* The bounds of the look.  Past one of them nothing of the home is open, so a bound never lets a place out. */
#define HOLD_ENTRIES_MAX  1024      /* entries of the top that are opened one by one: each is a mount */
#define HOLD_ENTRIES_MAX_TEXT "1024"
#define HOLD_SETTINGS_MAX (64 * 1024)   /* a larger file of a settings folder is data */
#define HOLD_WALK_MAX     200000    /* names looked at for links below the folders of start files */
#define HOLD_WALK_DEPTH   24
#define HOLD_LINKS_MAX    40        /* links followed on one way, as the system does */
#define HOLD_READ_DEPTH   4         /* a start file that reads a file that reads a file ... */
#define HOLD_READ_FILES   100000    /* about 15 microseconds each */
#define HOLD_START_DEPTH  2         /* folders below a folder of start files */
#define HOLD_READ_MAX     ((size_t)1 << 20)

/* The entries of the top with no dot whose files run by themselves: the login shells put ~/bin in the PATH, and the
   desktop starts what lies on it. */
static const char *const hold_plain_names[] = { "bin", "Desktop", "snap", NULL };     /* snap: each application's own .config */

/* Folders of the home whose files start by themselves.  A workspace that is one, lies in one or holds one is held
   whole; a project somewhere else below a dot folder (~/.local/src/x) is a project. */
static const char *const hold_start_folders[] = {
 "bin", "Desktop", "snap", ".config", ".ssh", ".vim", ".emacs.d", ".bashrc.d", ".zsh", ".oh-my-zsh", ".cargo/bin",
 ".local/bin", ".local/lib", ".local/share/applications", ".local/share/systemd", ".local/share/dbus-1", NULL
};

/* Folders looked through for links that lead out of the dot folders (a set of dotfiles kept in ~/dotfiles). */
static const char *const hold_link_folders[] = {
 ".config", ".ssh", ".vim", ".emacs.d", ".bashrc.d", ".zsh", ".oh-my-zsh", ".local/bin", ".local/share/applications",
 ".local/share/systemd", NULL
};

/* Folders looked through for links that lead into a project: settings, with no programs in them. */
static const char *const hold_settings_folders[] = { ".config", ".ssh", NULL };

/* Start files that are read for the files and PATH folders they name. */
static const char *const hold_start_files[] = {
 ".bashrc", ".bash_profile", ".bash_login", ".bash_logout", ".bash_aliases", ".profile", ".zshrc", ".zshenv",
 ".zprofile", ".zlogin", ".zlogout", ".kshrc", ".cshrc", ".tcshrc", ".login", ".xprofile", ".xinitrc", ".xsession",
 ".xsessionrc", ".pam_environment", ".gitconfig", ".vimrc", ".gvimrc", ".emacs", ".tmux.conf", ".screenrc", ".gdbinit",
 ".inputrc", ".config/git/config", ".config/fish/config.fish", ".config/user-dirs.dirs", NULL
};
/* Folders each file of which is such a start file. */
static const char *const hold_start_file_folders[] = {
 ".config/autostart", ".config/systemd/user", ".config/fish/conf.d", ".config/environment.d", ".bashrc.d", NULL
};

/* The look at one home. */
typedef struct {
 WpeHomeHold *h;
 const char *root;       /* the home, at its real path */
 char spelled[2][WPE_PATH_SIZE];   /* the home as HOME and the account spell it, "" when that is the real path */
 char shown[WPE_PATH_SIZE];        /* a path as a sentence shows it */
 size_t walked;          /* names looked at for links */
 int files;              /* start files read */
 const char *project;    /* a project below the home: only whether a link leads into it is asked, or NULL */
 char from[WPE_PATH_SIZE], into[WPE_PATH_SIZE];   /* with @project: the first such link, and where it leads */
 const char *link;       /* the link that is followed now */
 int settings;           /* 1 while a file is read that is any file of a settings folder, not a start file by name */
 int every;              /* 1 to list the places of a way that lie in a dot folder too, which the top holds already */
 int memory;             /* 1 when memory was refused */
} HoldLook;

/* ---- what a folder is to the home ------------------------------------------------------- */

/** hold_inside - Does @path lie at or below @dir (both at real paths)? */
static int hold_inside(const char *path, const char *dir)
{
 size_t n = strlen(dir);

 if (strcmp(dir, "/") == 0)
  return path[0] == '/';
 return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/** hold_account_home - The home the account has, whatever HOME says, or "". */
static void hold_account_home(char *out, size_t n)
{
 char home[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 out[0] = '\0';
 if (wpe_user_database_home(home, sizeof home) == 0 && realpath(home, real) && strcmp(real, "/") != 0 &&
     wpe_path_copy(out, n, real) != 0)
  out[0] = '\0';
}

/** hold_env_home - The home HOME names, at its real path, or "". */
static void hold_env_home(char *out, size_t n)
{
 char home[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 out[0] = '\0';
 if (wpe_user_home(home, sizeof home) == 0 && realpath(home, real) && strcmp(real, "/") != 0 &&
     wpe_path_copy(out, n, real) != 0)
  out[0] = '\0';
}

/** hold_same_folder - Are the two paths one folder (a link or a second mount of it counts)? */
static int hold_same_folder(const char *a, const char *b)
{
 struct stat x, y;

 return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

/** hold_part_starts - Is @rel, a folder below the home, one whose files start by themselves? */
static int hold_part_starts(const char *rel)
{
 int i;

 if (rel[0] == '.' && !strchr(rel, '/'))
  return 1;                                  /* a dot folder itself, not a project below it */
 for (i = 0; hold_start_folders[i]; i++)
  if (hold_inside(rel, hold_start_folders[i]) || hold_inside(hold_start_folders[i], rel))
   return 1;
 return 0;
}

/** hold_kind_for - What the folder @real is to the one home @home ("" for none). */
static int hold_kind_for(const char *real, const char *home)
{
 char up[WPE_PATH_SIZE], *slash;
 size_t n;

 if (!home[0])
  return WPE_HOME_HOLD_NONE;
 if (hold_inside(home, real))
  return WPE_HOME_HOLD_ITSELF;
 if (wpe_path_copy(up, sizeof up, real) != 0)
  return WPE_HOME_HOLD_NONE;
 for (;;) {                                  /* by identity: the home may be shown at a second path */
  n = strlen(up);
  if (hold_same_folder(up, home)) {
   if (real[n] == '\0')
    return WPE_HOME_HOLD_ITSELF;
   return hold_part_starts(real + n + 1) ? WPE_HOME_HOLD_PART : WPE_HOME_HOLD_NONE;
  }
  slash = strrchr(up, '/');
  if (!slash || slash == up)
   return WPE_HOME_HOLD_NONE;
  *slash = '\0';
 }
}

/**
 * wpe_home_hold_kind - Is this workspace the user's home, or a part of it that starts by itself?
 * @root: the workspace folder, however it is spelled.
 * Return: WPE_HOME_HOLD_*; a folder that is not there is NONE.
 *
 * What the user gets: a project folder is worked in as always; in the home the assistant asks about its commands.
 * Both the home HOME names and the account's own count.
 */
int wpe_home_hold_kind(const char *root)
{
 char real[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 int kind;

 if (!root || !realpath(root, real) || wpe_test_home_is_a_project())
  return WPE_HOME_HOLD_NONE;
 hold_env_home(home, sizeof home);
 kind = hold_kind_for(real, home);
 if (kind != WPE_HOME_HOLD_NONE)
  return kind;
 hold_account_home(home, sizeof home);
 return hold_kind_for(real, home);
}

/**
 * hold_home_below - The home that a workspace is, or that lies below it.
 * @real: the workspace at its real path; @out: receives the home as seen from there, "" when there is none.
 */
static void hold_home_below(const char *real, char *out, size_t n)
{
 hold_env_home(out, n);
 if (out[0] && hold_same_folder(real, out) && wpe_path_copy(out, n, real) == 0)
  return;                                    /* the home shown at a second path: that path */
 if (out[0] && hold_inside(out, real))
  return;
 hold_account_home(out, n);
 if (out[0] && !hold_inside(out, real) && hold_same_folder(real, out) && wpe_path_copy(out, n, real) == 0)
  return;
 if (out[0] && !hold_inside(out, real))
  out[0] = '\0';
}

/* ---- the way to a place ------------------------------------------------------------------ */

/** hold_below_root - The part of @path strictly below the home, or NULL. */
static const char *hold_below_root(const HoldLook *k, const char *path)
{
 size_t n = strlen(k->root);

 return hold_inside(path, k->root) && path[n] == '/' ? path + n + 1 : NULL;
}

/** hold_close - Open nothing of the home: @what, a sentence's subject with one %s for @path, is the reason. */
static void hold_close(HoldLook *k, const char *what, const char *path)
{
 const char *rel = hold_below_root(k, path);

 if (k->h->whole)
  return;                                    /* the first reason is the one said */
 k->h->whole = 1;
 if (strcmp(path, k->root) == 0)
  path = "your home";
 if (wpe_path_copy(k->shown, sizeof k->shown, rel ? "~/" : "") != 0 ||
     wpe_path_cat(k->shown, sizeof k->shown, rel ? rel : path) != 0)
  k->shown[0] = '\0';
 WPE_FMT_SHOWN(k->h->why, what, k->shown);
}

/** hold_add - Keep @path, at its real path, read-only, when the open part of the home could hold it. */
static void hold_add(HoldLook *k, const char *path)
{
 const char *rel = hold_below_root(k, path);

 if (k->project) {
  if (rel && k->link && (!k->from[0] || strcmp(k->from, k->link) == 0) &&     /* the last place of a way is where it ends */
      (hold_inside(path, k->project) || hold_inside(k->project, path)) &&
      wpe_path_copy(k->into, sizeof k->into, path) == 0 && wpe_path_copy(k->from, sizeof k->from, k->link) != 0)
   k->from[0] = '\0';
  return;
 }
 if (!rel || (rel[0] == '.' && !k->every))
  return;                                    /* outside the home, or held by the top already */
 if (wpe_contain_list_add(&k->h->held, path) != 0)
  k->memory = 1;
}

/**
 * hold_add_left - Keep @path, a folder a way goes back out of with "..".
 *
 * An entry of the home's top cannot be replaced (the top is held), so ~/project/../x leaves ~/project open.  And no
 * link leads into a project because its way only passes through one of its folders.
 */
static void hold_add_left(HoldLook *k, const char *path)
{
 const char *rel = hold_below_root(k, path);

 if (!k->project && rel && strchr(rel, '/'))
  hold_add(k, path);
}

/**
 * hold_way_link - Go through one link of a way.
 * @done: the way so far, without the link; @link: the link's own path; @rest: what follows it, "" or "/x/y";
 * @way: receives the way to go on with.
 * Return: 1, or 0 when it does not fit or cannot be read.
 */
static int hold_way_link(const char *done, const char *link, const char *rest, char *way, size_t n)
{
 char target[WPE_PATH_SIZE], next[WPE_PATH_SIZE];
 ssize_t len = readlink(link, target, sizeof target - 1);

 if (len <= 0)
  return 0;
 target[len] = '\0';
 if (target[0] == '/') {
  if (wpe_path_copy(next, sizeof next, target) != 0)
   return 0;
 } else if (wpe_path_join(next, sizeof next, done[0] ? done : "/", target) != 0)
  return 0;
 return wpe_path_cat(next, sizeof next, rest) == 0 && wpe_path_copy(way, n, next) == 0;
}

/* Why nothing of a home is open. */
#define HOLD_WHY_WAY    "the link %s cannot be followed to its end"
#define HOLD_WHY_NAMES  "%s has a second name (a hard link), which would let a command write it"
#define HOLD_WHY_WALK   "%s holds more files than can be looked through"
#define HOLD_WHY_READ   "%s cannot be listed"

/* What the next name of a way comes to. */
#define HOLD_STEP_END  0     /* there is no next name */
#define HOLD_STEP_NAME 1
#define HOLD_STEP_LONG 2     /* it does not fit */
#define HOLD_STEP_BACK 3     /* it is "..": the way went back out of a folder */

/**
 * hold_way_step - Take the next name of a way.
 * @done: the way so far, "" at the root, shortened by a ".."; @p: the rest, moved past the name;
 * @here: receives the way with the name on it, for a ".." the folder that was left.
 */
static int hold_way_step(char *done, char **p, char *here, size_t n)
{
 char name[WPE_PATH_SIZE], *slash;
 size_t len;

 for (;;) {
  *p += strspn(*p, "/");
  len = strcspn(*p, "/");
  if (len == 0)
   return HOLD_STEP_END;
  memcpy(name, *p, len);                     /* a piece of a way that fits the same room */
  name[len] = '\0';
  *p += len;
  if (strcmp(name, "..") == 0 && (slash = strrchr(done, '/')) != NULL) {
   if (wpe_path_copy(here, n, done) != 0)
    return HOLD_STEP_LONG;
   *slash = '\0';
   return HOLD_STEP_BACK;
  }
  if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0)
   break;
 }
 if (wpe_path_copy(here, n, done) != 0 || wpe_path_cat(here, n, "/") != 0 || wpe_path_cat(here, n, name) != 0)
  return HOLD_STEP_LONG;
 return HOLD_STEP_NAME;
}

/**
 * hold_way - Hold the place @path leads to, and each place on the way that decides where it leads.
 * @k: the look; @path: an absolute path.
 *
 * A link inside an open folder could be replaced, so the folder it lies in is held.  A place that does not exist
 * yet could be made, so the folder it would be made in is held.  A folder the way goes back out of (a/b/../c) could
 * be replaced by a link, and ".." would be somewhere else, so it is held.
 */
static void hold_way(HoldLook *k, const char *path)
{
 char way[WPE_PATH_SIZE], done[WPE_PATH_SIZE], here[WPE_PATH_SIZE], *p = way;
 struct stat st;
 int links = 0, step;

 done[0] = here[0] = '\0';
 if (wpe_path_copy(way, sizeof way, path) != 0)
  hold_close(k, HOLD_WHY_WAY, path);
 while (!k->h->whole && (step = hold_way_step(done, &p, here, sizeof here)) != HOLD_STEP_END) {
  if (step == HOLD_STEP_LONG) {
   hold_close(k, HOLD_WHY_WAY, path);
  } else if (step == HOLD_STEP_BACK) {
   hold_add_left(k, here);
  } else if (lstat(here, &st) != 0) {
   break;                                    /* not there: it would be made in the folder reached so far */
  } else if (!S_ISLNK(st.st_mode)) {
   memcpy(done, here, sizeof done);
  } else {
   hold_add(k, done);
   if (++links > HOLD_LINKS_MAX || !hold_way_link(done, here, p, way, sizeof way))
    hold_close(k, HOLD_WHY_WAY, path);
   done[0] = '\0';
   p = way;
  }
 }
 hold_add(k, done);
}

/** hold_way_home - hold_way for a name below the home, when it is there (a link that leads nowhere is). */
static void hold_way_home(HoldLook *k, const char *rel)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(path, sizeof path, k->root, rel) == 0 && lstat(path, &st) == 0)
  hold_way(k, path);
}

/* ---- links below the folders of start files ----------------------------------------------- */

static void hold_start_file(HoldLook *k, const char *path);

/** hold_is_cache - Is a folder of this name one a program keeps copies in (Cache, Code Cache, blob_cache)? */
static int hold_is_cache(const char *name)
{
 return strstr(name, "Cache") || strstr(name, "cache");
}

/**
 * hold_settings_file - Hold what one file of a settings folder names (a window manager's exec, an Include).
 * @path: the file, or a link to it.  A large file and one that is not text are no settings to follow.
 */
static void hold_settings_file(HoldLook *k, const char *path)
{
 struct stat st;

 if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
  return;
 if (st.st_nlink > 1) {
  hold_close(k, HOLD_WHY_NAMES, path);
  return;
 }
 if (st.st_size == 0 || st.st_size > HOLD_SETTINGS_MAX)
  return;
 k->settings = !(st.st_mode & S_IXUSR) && strcmp(strrchr(path, '/'), "/autostart") != 0;     /* a script is a start file */
 hold_start_file(k, path);
 k->settings = 0;
}

/**
 * hold_links_below - Hold what the files and the links below a settings folder lead to; a link is never entered.
 * @dir: the folder; @depth: how deep it is; @cache: it lies in a program's cache, whose files are not read.
 */
static void hold_links_below(HoldLook *k, const char *dir, int depth, int cache)
{
 char path[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d;

 if (depth > HOLD_WALK_DEPTH) {
  hold_close(k, HOLD_WHY_WALK, dir);
  return;
 }
 d = opendir(dir);
 while (d && !k->h->whole && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  if (++k->walked > HOLD_WALK_MAX || wpe_path_join(path, sizeof path, dir, e->d_name) != 0) {
   hold_close(k, HOLD_WHY_WALK, dir);
   break;
  }
  if (lstat(path, &st) != 0)
   continue;
  k->link = path;
  if (S_ISLNK(st.st_mode))
   hold_way(k, path);
  k->link = NULL;
  if (S_ISDIR(st.st_mode))
   hold_links_below(k, path, depth + 1, cache || hold_is_cache(e->d_name));
  else if (!cache)
   hold_settings_file(k, path);
 }
 if (d)
  closedir(d);
}

/* ---- what a start file names --------------------------------------------------------------- */

/* The spellings of the home in a start file ("%h" is a systemd unit's). */
static const char *const hold_home_words[] = { "~/", "$HOME/", "${HOME}/", "$HOME\"/", "${HOME}\"/", "%h/", NULL };
#define HOLD_WORD_ENDS " \t\r\"'`;:,|&<>()"
#define HOLD_GLOB      "*?[$"

/** hold_settings_line_runs - Does this line of a settings file run or read what it names (exec, source, Include, ProxyCommand)? */
static int hold_settings_line_runs(const char *line)
{
 return strstr(line, "xec") || strstr(line, "ource") || strstr(line, "nclude") || strstr(line, "ommand") ||
        strstr(line, "ofile") || strncmp(line, ". ", 2) == 0;
}

/** hold_line_reads - Does this line read or start a file it names, so that a missing one matters too? */
static int hold_line_reads(const char *line)
{
 return strncmp(line, ". ", 2) == 0 || strstr(line, "source ") || strstr(line, " . ") || strstr(line, "Exec") ||
        strstr(line, "for ") || strstr(line, "path =");
}

/** hold_line_folders - Does this line name folders programs are found in (or the desktop's folder)? */
static int hold_line_folders(const char *line)
{
 return (strstr(line, "PATH") && !strstr(line, "CDPATH")) || strstr(line, "fpath") || strstr(line, "hooks") ||
        strstr(line, "XDG_DESKTOP_DIR");
}

static void hold_read_file(HoldLook *k, const char *path, int depth);

/* Names of the folder of an installation that its programs lie in: the rest of it is code they load. */
static const char *const hold_program_folders[] = { "bin", ".bin", "sbin", "condabin", "Scripts", NULL };

/** hold_is_program_folder - Is the last name of @path one an installation keeps its programs in? */
static int hold_is_program_folder(const char *path)
{
 const char *name = strrchr(path, '/');
 int i;

 for (i = 0; name && hold_program_folders[i]; i++)
  if (strcmp(name + 1, hold_program_folders[i]) == 0)
   return 1;
 return 0;
}

/**
 * hold_installation - Hold the installation a program or its folder belongs to (~/miniconda3 for ~/miniconda3/bin).
 * @path: the folder, or a file in it.  ~/bin belongs to none.
 */
static void hold_installation(HoldLook *k, const char *path)
{
 char real[WPE_PATH_SIZE];
 struct stat st;

 if (!realpath(path, real) || stat(real, &st) != 0)
  return;
 if (!S_ISDIR(st.st_mode))
  *strrchr(real, '/') = '\0';
 if (!hold_is_program_folder(real))
  return;
 *strrchr(real, '/') = '\0';
 hold_add(k, real);
}

/**
 * hold_word_take - Copy one word of a line, a quoted one to its closing quote.
 * @tail: where it begins; @quote: the quote it stands in, or 0; @list: it may be one of a list, "a:b".
 * @word: receives it, a blank after a backslash kept as the shell keeps it.  Return: 1, or 0 for none that fits.
 */
static int hold_word_take(const char *tail, int quote, int list, char *word, size_t size)
{
 size_t n = 0;

 for (; *tail && n + 1 < size; tail++) {
  if (*tail == '\\' && tail[1] == ' ')
   tail++;
  else if (quote ? (*tail == quote || (list && *tail == ':')) : strchr(HOLD_WORD_ENDS, *tail) != NULL)
   break;
  word[n++] = *tail;
 }
 word[n] = '\0';
 return n > 0 && n + 1 < size;
}

/** hold_runs - Is this an executable file? */
static int hold_runs(const struct stat *st)
{
 return S_ISREG(st->st_mode) && (st->st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
}

/**
 * hold_word - Hold the place one word of a start file names.
 * @tail: the word after the home's spelling, not ended; @quote: the quote it stands in, or 0;
 * @reads, @folders: what its line does with it.
 * Return: 1 when the place is there.
 *
 * A file a start file names is held whatever the line does; in any other settings file only one its line runs or
 * reads, or a program, so a list of recent documents holds none.  A folder is held only where programs are looked
 * for in it, so an alias that goes to ~/projects leaves ~/projects open.
 */
static int hold_word(HoldLook *k, const char *tail, int quote, int reads, int folders, int depth)
{
 char word[WPE_PATH_SIZE], path[WPE_PATH_SIZE], *cut;
 size_t glob;
 struct stat st;
 int there;

 if (!hold_word_take(tail, quote, folders, word, sizeof word))
  return 0;
 glob = strcspn(word, HOLD_GLOB);
 if (word[glob]) {                           /* ~/scripts/<any>.sh: the folder decides what is read */
  if (!reads && !folders)
   return 1;
  word[glob] = '\0';
  cut = strrchr(word, '/');
  if (!cut)
   return 1;
  *cut = '\0';
  folders = 1;
 }
 if (wpe_path_join(path, sizeof path, k->root, word) != 0)
  return 0;
 there = stat(path, &st) == 0;
 if (there && S_ISDIR(st.st_mode) && !folders)
  return 1;
 if (!reads && !folders && (!there || (k->settings && !hold_runs(&st))))
  return there;
 hold_way(k, path);
 if (there)
  hold_installation(k, path);
 if (there && S_ISREG(st.st_mode) && st.st_nlink > 1)
  hold_close(k, HOLD_WHY_NAMES, path);
 if (there && S_ISREG(st.st_mode) && reads)
  hold_read_file(k, path, depth + 1);
 return there;
}

/**
 * hold_line_words - Hold what the words of a line name that begin with one spelling of the home.
 * @word: the spelling, with its slash.  A quoted name ends at its quote; when there is no such place the word up to
 * the first blank is looked at too (sh -c "~/x.sh --all").
 */
static void hold_line_words(HoldLook *k, const char *line, const char *word, int reads, int folders, int depth)
{
 const char *at, *tail;
 int quote;

 for (at = strstr(line, word); at; at = strstr(at + 1, word)) {
  tail = at + strlen(word);
  quote = at > line && (at[-1] == '"' || at[-1] == '\'') && !strchr(word, '"') ? at[-1] : 0;
  if (!hold_word(k, tail, quote, reads, folders, depth) && quote)
   hold_word(k, tail, 0, reads, folders, depth);
 }
}

/** hold_line - Hold what one line of a start file names below the home. */
static void hold_line(HoldLook *k, char *line, int depth)
{
 const char *spelled[] = { k->root, k->spelled[0], k->spelled[1] };
 char absolute[WPE_PATH_SIZE];
 size_t i;
 int reads, folders;

 line += strspn(line, " \t");
 if (line[0] == '#')
  return;
 reads = k->settings ? hold_settings_line_runs(line) : hold_line_reads(line);
 folders = hold_line_folders(line);
 for (i = 0; hold_home_words[i]; i++)
  hold_line_words(k, line, hold_home_words[i], reads, folders, depth);
 for (i = 0; i < sizeof spelled / sizeof spelled[0]; i++)
  if (spelled[i][0] && wpe_path_copy(absolute, sizeof absolute, spelled[i]) == 0 &&
      wpe_path_cat(absolute, sizeof absolute, "/") == 0)
   hold_line_words(k, line, absolute, reads, folders, depth);
}

/** hold_read_file - Hold what the start file @path names, and what the files it reads name. */
static void hold_read_file(HoldLook *k, const char *path, int depth)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("start file", HOLD_READ_MAX);
 WpeReadOutcome o;
 char *text, *line, *end;
 size_t len = 0;

 if (depth > HOLD_READ_DEPTH)
  return;                                    /* a file that reads itself ends here; what it names is held already */
 if (++k->files > HOLD_READ_FILES) {
  hold_close(k, HOLD_WHY_WALK, k->root);
  return;
 }
 text = wpe_read_text(path, &ask, &len, &o);
 if (!text)
  return;
 if (text[0] == '#' && text[1] == '!')
  k->settings = 0;                           /* a script: every line of it runs */
 for (line = text; line; line = end ? end + 1 : NULL) {
  end = strchr(line, '\n');
  if (end)
   *end = '\0';
  hold_line(k, line, depth);
 }
 free(text);
}

/**
 * hold_start_file - Read one start file for what it names.
 * @path: the file.
 *
 * A start file with a second name is one a command could write by that name, and the other name cannot be found, so
 * nothing of the home is open then.
 */
static void hold_start_file(HoldLook *k, const char *path)
{
 struct stat st;

 if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
  return;
 if (st.st_nlink > 1)
  hold_close(k, HOLD_WHY_NAMES, path);
 else
  hold_read_file(k, path, 0);
}

/** hold_start_folder - Read each file of a folder of start files, and of its folders (a unit's .wants). */
static void hold_start_folder(HoldLook *k, const char *dir, int depth)
{
 char path[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d = opendir(dir);

 while (d && (e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
      wpe_path_join(path, sizeof path, dir, e->d_name) != 0)
   continue;
  if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && depth < HOLD_START_DEPTH)
   hold_start_folder(k, path, depth + 1);
  else
   hold_start_file(k, path);
 }
 if (d)
  closedir(d);
}

/** hold_start_files_read - Read every start file of the home. */
static void hold_start_files_read(HoldLook *k)
{
 char path[WPE_PATH_SIZE];
 int i;

 for (i = 0; hold_start_files[i]; i++)
  if (wpe_path_join(path, sizeof path, k->root, hold_start_files[i]) == 0)
   hold_start_file(k, path);
 for (i = 0; hold_start_file_folders[i]; i++)
  if (wpe_path_join(path, sizeof path, k->root, hold_start_file_folders[i]) == 0)
   hold_start_folder(k, path, 0);
}

/** hold_variable - Does the variable @name (@n bytes) hold folders that programs or settings are taken from? */
static int hold_variable(const char *name, size_t n)
{
 const char *at = strstr(name, "PATH");

 if (n == 5 && strncmp(name, "GOBIN", n) == 0)
  return 1;
 if (n > 9 && strncmp(name, "XDG_", 4) == 0 && strncmp(name + n - 5, "_HOME", 5) == 0)
  return 1;                                  /* where he moved ~/.config and its like to */
 return at && at < name + n && strncmp(name, "CDPATH=", 7) != 0 && strncmp(name, "XWPE_", 5) != 0;
}

/** hold_environment - Hold the PATH folders of the editor's own environment (PATH, PYTHONPATH and their like). */
static void hold_environment(HoldLook *k)
{
 char folder[WPE_PATH_SIZE], real[WPE_PATH_SIZE];
 const char *at, *eq;
 size_t n;
 int i;

 for (i = 0; environ && environ[i]; i++) {
  eq = strchr(environ[i], '=');
  if (!eq || !hold_variable(environ[i], (size_t)(eq - environ[i])))
   continue;
  for (at = eq + 1; *at; at += n + (at[n] == ':')) {
   n = strcspn(at, ":");
   if (at[0] != '/' || n >= sizeof folder)
    continue;
   memcpy(folder, at, n);
   folder[n] = '\0';
   if (realpath(folder, real) && strcmp(real, k->root) == 0)
    continue;                                /* the home itself: its top is held already */
   hold_way(k, folder);
   hold_installation(k, folder);
  }
 }
}

/* ---- the home, entry by entry ---------------------------------------------------------------- */

/** hold_plain_name - Is @name an entry with no dot that runs by itself? */
static int hold_plain_name(const char *name)
{
 int i;

 for (i = 0; hold_plain_names[i]; i++)
  if (strcmp(hold_plain_names[i], name) == 0)
   return 1;
 return 0;
}

/** hold_top_entry - Judge one entry of the home: open it, or hold what it leads to. */
static void hold_top_entry(HoldLook *k, const char *name)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (wpe_path_join(path, sizeof path, k->root, name) != 0 || lstat(path, &st) != 0)
  return;
 if (name[0] == '.' || hold_plain_name(name)) {
  if (S_ISLNK(st.st_mode))
   hold_way(k, path);
  return;
 }
 if (S_ISLNK(st.st_mode) || (S_ISREG(st.st_mode) && st.st_nlink > 1))
  return;                                    /* a link is not a place, and a second name may be a start file's */
 if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
  return;
 if (k->h->writable.n >= HOLD_ENTRIES_MAX)
  hold_close(k, "%s holds more than " HOLD_ENTRIES_MAX_TEXT " files and folders at its top", k->root);
 else if (wpe_contain_list_add(&k->h->writable, path) != 0)
  k->memory = 1;
}

/** hold_top - Judge every entry of the home. */
static void hold_top(HoldLook *k)
{
 struct dirent *e;
 DIR *d = opendir(k->root);

 if (!d)
  hold_close(k, HOLD_WHY_READ, k->root);
 while (d && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
   hold_top_entry(k, e->d_name);
 if (d)
  closedir(d);
}

static int hold_home_look(const char *real, WpeHomeHold *h);

/* What the last look said (wpe_home_hold_note). */
static int hold_last;
static char hold_last_why[WPE_HOME_HOLD_WHY_MAX];

/** wpe_home_hold_free - Give back the lists of @h. */
void wpe_home_hold_free(WpeHomeHold *h)
{
 wpe_contain_list_free(&h->held);
 wpe_contain_list_free(&h->writable);
}

/**
 * wpe_home_hold_make - What a command may and may not write below the workspace @root.
 * @root: the workspace; @h: receives the lists (free them with wpe_home_hold_free), empty for a project folder.
 * Return: 0, or -1 out of memory.
 *
 * What the user gets: a command works on his documents and projects, and cannot change what his next shell, login
 * or desktop runs, nor make a new entry at the top of the home (it could be such a file).  A workspace that is
 * itself a part that starts by itself is held whole.
 */
int wpe_home_hold_make(const char *root, WpeHomeHold *h)
{
 char real[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 int kind = wpe_home_hold_kind(root), rc = 0;

 memset(h, 0, sizeof *h);
 if (kind == WPE_HOME_HOLD_NONE || !realpath(root, real))
  return 0;
 if (wpe_contain_list_add(&h->held, real) != 0)
  return -1;
 hold_home_below(real, home, sizeof home);
 if (kind == WPE_HOME_HOLD_PART || strcmp(home, real) != 0) {     /* or it holds the home and more */
  h->whole = 1;
  WPE_FMT_SHOWN(h->why, "%s", "what is in this folder starts by itself");
 } else {
  rc = hold_home_look(real, h);
 }
 hold_last = h->whole ? WPE_HOME_HOLD_SAY_CLOSED : WPE_HOME_HOLD_SAY_TOP;
 WPE_FMT_SHOWN(hold_last_why, "%s", h->why);
 return rc;
}

/** wpe_home_hold_note_forget - A command is about to be started: what an earlier look said is not about it. */
void wpe_home_hold_note_forget(void)
{
 hold_last = WPE_HOME_HOLD_SAY_NOTHING;
}

/**
 * wpe_home_hold_note - What the last look means for a command, in words for the user and the model.
 * @buf, @n: receive one sentence.  Return: WPE_HOME_HOLD_SAY_*; NOTHING leaves the buffer empty.
 */
int wpe_home_hold_note(char *buf, size_t n)
{
 buf[0] = '\0';
 if (hold_last == WPE_HOME_HOLD_SAY_CLOSED)
  (void)wpe_fmt_shown(buf, n, "a command can write nothing in this folder: %s. The assistant's own edits still can, "
                      "or start the editor in a project folder.", hold_last_why);
 else if (hold_last == WPE_HOME_HOLD_SAY_TOP)
  (void)wpe_fmt_shown(buf, n, "%s", "this is the user's home folder: a command cannot make a new file or folder at its "
                      "top, nor change what his shell or desktop starts from. write_file can make one.");
 return hold_last;
}

/**
 * hold_home_look - Fill the lists for the home itself.
 * @real: the home at its real path; @h: the lists, the home in them already.  Return: 0, or -1 out of memory.
 */
static int hold_home_look(const char *real, WpeHomeHold *h)
{
 char path[WPE_PATH_SIZE];
 HoldLook k;
 int i;

 memset(&k, 0, sizeof k);
 k.h = h;
 k.root = real;
 if (wpe_user_home(k.spelled[0], sizeof k.spelled[0]) != 0 || strcmp(k.spelled[0], real) == 0)
  k.spelled[0][0] = '\0';
 if (wpe_user_database_home(k.spelled[1], sizeof k.spelled[1]) != 0 || strcmp(k.spelled[1], real) == 0 ||
     !hold_same_folder(k.spelled[1], real))
  k.spelled[1][0] = '\0';
 hold_top(&k);
 for (i = 0; hold_start_files[i]; i++)
  hold_way_home(&k, hold_start_files[i]);
 for (i = 0; hold_link_folders[i]; i++) {
  hold_way_home(&k, hold_link_folders[i]);
  if (wpe_path_join(path, sizeof path, real, hold_link_folders[i]) == 0)
   hold_links_below(&k, path, 0, 0);
 }
 hold_start_files_read(&k);
 hold_environment(&k);
 if (h->whole)
  wpe_contain_list_free(&h->writable);
 if (k.memory) {
  wpe_home_hold_free(h);
  return -1;
 }
 return 0;
}

/**
 * hold_feeds_look - Look for a link of the home's start files that leads into a project.
 * @k: the look, with its project.  Programs (~/.local/bin, the desktop's entries) are no start files here: a link to
 * a tool under development is what a project is for.
 */
static void hold_feeds_look(HoldLook *k)
{
 char path[WPE_PATH_SIZE];
 struct dirent *e;
 struct stat st;
 DIR *d = opendir(k->root);
 int i;

 while (d && !k->from[0] && (e = readdir(d)) != NULL) {
  if (e->d_name[0] != '.' || strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
      wpe_path_join(path, sizeof path, k->root, e->d_name) != 0 || lstat(path, &st) != 0 || !S_ISLNK(st.st_mode))
   continue;
  k->link = path;
  hold_way(k, path);
 }
 if (d)
  closedir(d);
 for (i = 0; !k->from[0] && hold_settings_folders[i]; i++)
  if (wpe_path_join(path, sizeof path, k->root, hold_settings_folders[i]) == 0)
   hold_links_below(k, path, 0, 1);
}

/**
 * wpe_home_hold_feeds - Does this project hold a file that a start file of the home is a link to?
 * @root: the project; @which, @n: receive "This folder holds bashrc, your ~/.bashrc".
 * Return: 1 when it does.
 *
 * What the user gets: his ~/dotfiles is a project of his, and a command there is asked about at auto too, because
 * what it writes is run by his next shell.
 */
int wpe_home_hold_feeds(const char *root, char *which, size_t n)
{
 char real[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 const char *rel;
 HoldLook k;
 WpeHomeHold none;

 which[0] = '\0';
 if (!root || !realpath(root, real) || wpe_test_home_is_a_project() || wpe_home_hold_kind(real) != WPE_HOME_HOLD_NONE)
  return 0;
 hold_env_home(home, sizeof home);
 if (!home[0])
  return 0;
 memset(&k, 0, sizeof k);
 memset(&none, 0, sizeof none);
 k.h = &none;
 k.root = home;
 k.project = real;
 hold_feeds_look(&k);
 if (!k.from[0])
  return 0;
 rel = hold_inside(k.into, real) && k.into[strlen(real)] ? k.into + strlen(real) + 1 : ".";
 (void)wpe_fmt_shown(which, n, "This folder holds %s, your ~/%s", rel, k.from + strlen(home) + 1);
 return 1;
}

/** hold_list_has - Does @path lie at or below a place of @l? */
static int hold_list_has(const WpeContainList *l, size_t from, const char *path)
{
 size_t i;

 for (i = from; i < l->n; i++)
  if (hold_inside(path, l->v[i]))
   return 1;
 return 0;
}

/**
 * wpe_home_hold_names - Is @path one of the places that are held in the workspace @root?
 * @root: the workspace; @path: where a write really lands.
 * Return: 1 when it is (or memory was refused), 0 when the write is an ordinary one.
 *
 * What the user gets: the assistant's own edit of a start file is put to him at every dial.  A new file or folder
 * at the top of the home with an ordinary name is an ordinary write here: he sees its name.
 */
int wpe_home_hold_names(const char *root, const char *path)
{
 char real[WPE_PATH_SIZE], home[WPE_PATH_SIZE];
 WpeHomeHold h;
 const char *rel;
 int kind = wpe_home_hold_kind(root), names;

 if (kind == WPE_HOME_HOLD_NONE || !realpath(root, real))
  return 0;
 if (kind == WPE_HOME_HOLD_PART)
  return 1;
 hold_home_below(real, home, sizeof home);
 if (home[0] && strcmp(home, real) != 0 && !hold_inside(path, home))
  return 0;                                  /* a workspace above the home, and a place beside the home */
 if (wpe_home_hold_make(home, &h) != 0 || h.held.n == 0)
  return 1;
 rel = path + strlen(h.held.v[0]);
 rel += rel[0] == '/';
 if (!hold_inside(path, h.held.v[0]) || rel[0] == '.' || hold_list_has(&h.held, 1, path))
  names = 1;
 else
 {
  WPE_FMT_SHOWN(home, "%.*s", (int)strcspn(rel, "/"), rel);       /* the entry of the top it lies in */
  names = h.whole || hold_plain_name(home) || (!hold_list_has(&h.writable, 0, path) && access(path, F_OK) == 0);
 }
 wpe_home_hold_free(&h);
 return names;
}

/**
 * hold_in_repository - Does @path lie in a repository of its own below a dot folder of the home (~/.local/src/x)?
 * @home: the home; @path: a place below it, both at real paths.
 *
 * Such a folder is a project a command works in when the editor is started there.  A repository that is the dot
 * folder itself (~/.nvm, ~/.pyenv) is none: as a workspace it is held whole.
 */
static int hold_in_repository(const char *home, const char *path)
{
 char up[WPE_PATH_SIZE], git[WPE_PATH_SIZE], *slash;
 struct stat st;
 size_t top = strlen(home) + 1;

 top += strcspn(path + top, "/");            /* the end of the entry of the top */
 if (wpe_path_copy(up, sizeof up, path) != 0)
  return 1;
 while ((slash = strrchr(up, '/')) != NULL && (size_t)(slash - up) >= top) {
  if (wpe_path_join(git, sizeof git, up, ".git") != 0 || lstat(git, &st) == 0)
   return 1;
  *slash = '\0';
 }
 return 0;
}

/**
 * wpe_home_hold_keeps - Is @path, in the workspace @root, a program or a PATH folder only the user can have put there?
 * @root: the workspace; @path: the program or the folder, as it is spelled.
 * Return: 1 when it is; 0 when a command can have, and for a workspace that is not the home itself.
 *
 * What the user gets: a program he installed in ~/.local/bin, ~/bin or ~/.nvm is his own when he opens his home.  The
 * rule is by place, so it holds for what a command did before too: every place on the way, links followed, lies in
 * an entry of the top no command can write (a dot folder, ~/bin), or outside the home, where the caller judges.  A
 * folder with an ordinary name is held from a command in the home while it is in the PATH, but it is a project's to
 * write when the editor is started there, and so is a repository below a dot folder.  A file with a second name could
 * be written by that name.
 */
int wpe_home_hold_keeps(const char *root, const char *path)
{
 char real[WPE_PATH_SIZE], home[WPE_PATH_SIZE], end[WPE_PATH_SIZE], name[WPE_PATH_SIZE];
 WpeHomeHold h;
 HoldLook k;
 struct stat st;
 const char *rel;
 size_t i;
 int keeps;

 if (wpe_home_hold_kind(root) != WPE_HOME_HOLD_ITSELF || !realpath(root, real))
  return 0;
 hold_home_below(real, home, sizeof home);
 if (strcmp(home, real) != 0 || !realpath(path, end) || stat(end, &st) != 0 || strcmp(end, real) == 0)
  return 0;
 if (S_ISREG(st.st_mode) && st.st_nlink > 1)
  return 0;
 memset(&h, 0, sizeof h);
 memset(&k, 0, sizeof k);
 k.h = &h;
 k.root = real;
 k.every = 1;
 hold_way(&k, path);                         /* lists the places of the way that lie in the home, its end included */
 keeps = !h.whole && !k.memory;
 for (i = 0; keeps && i < h.held.n; i++) {
  rel = h.held.v[i] + strlen(real) + 1;
  WPE_FMT_SHOWN(name, "%.*s", (int)strcspn(rel, "/"), rel);
  keeps = (name[0] == '.' || hold_plain_name(name)) && !hold_in_repository(real, h.held.v[i]);
 }
 wpe_home_hold_free(&h);
 return keeps;
}
