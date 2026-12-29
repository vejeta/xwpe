/* we_places.c -- where the editor's own places are (see we_places.h).

   Plain C, no editor header: the unit tests link it with we_path.c. */
#include <grp.h>
#include <pwd.h>
#include <limits.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_path.h"
#include "we_places.h"
#include "we_read.h"
#include "we_testseam.h"

/** The folders below a home folder, and the ones below an XDG base. */
#define PLACES_STATE_BELOW_HOME  ".local/state"
#define PLACES_CONFIG_BELOW_HOME ".config"
#define PLACES_LEGACY_BELOW_HOME ".xwpe"

/** The variables the XDG Base Directory specification names. */
#define PLACES_XDG_STATE_ENV  "XDG_STATE_HOME"
#define PLACES_XDG_CONFIG_ENV "XDG_CONFIG_HOME"

/** The variable and the folder of last resort for the temporary folder. */
#define PLACES_TMPDIR_ENV     "TMPDIR"
#define PLACES_TMP_FALLBACK   "/tmp"

static char places_run_dir[WPE_PATH_SIZE];      /* "" until the main program names it */

/**
 * places_is_absolute - Is a variable's value a path from the root?
 * @s: the value, or NULL.
 *
 * A value that is not absolute names a place that depends on the folder the
 * editor was started in, which may be a repository the user only cloned.
 */
static int places_is_absolute(const char *s)
{
 return s != NULL && s[0] == '/';
}

/** wpe_places_relative_home - See we_places.h. */
int wpe_places_relative_home(const char *entry)
{
 static const char *const names[] = { "HOME=", "XDG_CONFIG_HOME=", NULL };
 const char *value;
 int i;

 for (i = 0; names[i]; i++)
 {
  if (strncmp(entry, names[i], strlen(names[i])) != 0)
   continue;
  value = entry + strlen(names[i]);
  return *value && !places_is_absolute(value);
 }
 return 0;
}

/**
 * places_password_home - The home folder the password file gives this user.
 * @buf/@n: receive it.
 * Return: 0, or -1 when the entry is missing, its folder is not absolute or
 * the test seam removed the step.
 *
 * Asked at most once per process: the editor never changes its effective user,
 * and it runs at start and from ordinary code, never from a signal handler.
 */
static int places_password_home(char *buf, size_t n)
{
 static char cached[WPE_PATH_SIZE];
 static int asked;

 if (wpe_test_fault_count(WPE_TEST_FAULT_NO_PASSWD_HOME) != 0)
  return -1;
 if (!asked)
 {
  struct passwd *pw = getpwuid(geteuid());

  asked = 1;
  cached[0] = '\0';
  if (pw != NULL && places_is_absolute(pw->pw_dir) &&
      wpe_path_copy(cached, sizeof cached, pw->pw_dir) != 0)
   cached[0] = '\0';
 }
 if (cached[0] == '\0')
  return -1;
 return wpe_path_copy(buf, n, cached);
}

/**
 * wpe_user_database_home - The home folder the user database gives, or none.
 * @buf/@n: receive it.
 * Return: 0 with an absolute path, -1 when there is none.
 *
 * What the user gets: a tool that takes its home from the user database
 * whatever $HOME says (Java does) is judged against that folder too.  Only
 * code that must compare the two asks for this one; everything else asks
 * wpe_user_home.
 */
int wpe_user_database_home(char *buf, size_t n)
{
 return places_password_home(buf, n);
}

/**
 * wpe_legacy_dir - The folder older editors kept their settings in.
 * @buf/@n: receive it.
 * Return: 0, or -1 when there is no home folder or the path does not fit.
 *
 * <home>/.xwpe.  Only the migration to the XDG folders reads it, and leaves
 * a note in it.
 */
int wpe_legacy_dir(char *buf, size_t n)
{
 char home[WPE_PATH_SIZE];

 if (wpe_user_home(home, sizeof home) != 0)
 {
  if (n > 0)
   buf[0] = '\0';
  return -1;
 }
 return wpe_path_join(buf, n, home, PLACES_LEGACY_BELOW_HOME);
}

/**
 * wpe_user_home - The user's home folder, or none.
 * @buf/@n: receive it.
 * Return: 0 with an absolute path, -1 when there is none.
 *
 * What the user gets: the editor's state, configuration and conversations
 * are kept in the same place whether or not HOME is set (a cron job, a
 * container, a service), and never in the folder the editor was started in.
 */
int wpe_user_home(char *buf, size_t n)
{
 const char *home = getenv("HOME");

 if (places_is_absolute(home))
  return wpe_path_copy(buf, n, home);
 return places_password_home(buf, n);
}

/**
 * places_below_base - One of the editor's folders: the XDG base, else below home.
 * @env: the variable naming the base; @below_home: the folder below home
 * that stands in for it; @buf/@n: receive the path.
 * Return: 0, or -1 when there is no absolute place or it does not fit.
 */
static int places_below_base(const char *env, const char *below_home, char *buf, size_t n)
{
 const char *base = getenv(env);
 char home[WPE_PATH_SIZE];

 if (places_is_absolute(base))
  return wpe_path_join(buf, n, base, WPE_PLACES_SUBDIR);
 if (wpe_user_home(home, sizeof home) != 0)
 {
  if (n > 0)
   buf[0] = '\0';
  return -1;
 }
 if (wpe_path_join(buf, n, home, below_home) != 0)
  return -1;
 return wpe_path_cat(buf, n, "/" WPE_PLACES_SUBDIR);
}

/**
 * wpe_state_dir - The folder for what the editor writes while it runs.
 * @buf: receives the path; @n: its size.
 * Return: 0, or -1 when no absolute place is known or it does not fit.
 *
 * $XDG_STATE_HOME/xwpe, else <home>/.local/state/xwpe.  A variable that is
 * not an absolute path is ignored, so a crash report or a conversation is
 * never put in a folder that depends on where the editor was started.  The
 * folder itself is not made here.
 */
int wpe_state_dir(char *buf, size_t n)
{
 return places_below_base(PLACES_XDG_STATE_ENV, PLACES_STATE_BELOW_HOME, buf, n);
}

/**
 * wpe_home_state_dir - The state folder below the home, whatever XDG_STATE_HOME says now.
 * @buf: receives the path; @n: its size.
 * Return: 0, or -1 when there is no home folder or it does not fit.
 *
 * Conversations from before the user set that variable are still there, so whoever hides them hides both places.
 */
int wpe_home_state_dir(char *buf, size_t n)
{
 return places_below_base("", PLACES_STATE_BELOW_HOME, buf, n);
}

/**
 * wpe_config_base_below - The configuration folder kept in the home itself.
 * @home: the home folder; @buf: receives the path; @n: its size.
 * Return: 0, or -1 when it does not fit.
 *
 * Programs that do not follow XDG_CONFIG_HOME keep their logins there, so whoever hides
 * credentials hides them in this folder too when the variable names another one.
 */
int wpe_config_base_below(const char *home, char *buf, size_t n)
{
 return wpe_path_join(buf, n, home, PLACES_CONFIG_BELOW_HOME);
}

/**
 * wpe_config_dir - The folder for the editor's own configuration.
 * @buf: receives the path; @n: its size.
 * Return: 0, or -1 when no absolute place is known or it does not fit.
 *
 * $XDG_CONFIG_HOME/xwpe, else <home>/.config/xwpe, with the same rule as
 * wpe_state_dir: with no home folder the editor reads no personal
 * configuration, and a ".config" in the start folder is never taken for it.
 */
int wpe_config_dir(char *buf, size_t n)
{
 return places_below_base(PLACES_XDG_CONFIG_ENV, PLACES_CONFIG_BELOW_HOME, buf, n);
}

/**
 * wpe_place_hash - The hash that names a file below one of the editor's own folders.
 * @text: the place the file belongs to (a folder's or a project file's path).
 * Return: the hash; 5381 for no text.
 *
 * djb2 (h * 33 + c), the hash the assistant's conversation files have always
 * been named by, so moving it here changes no name on disk.  One function,
 * so a conversation and a note of the same place are found by the same name
 * and no second copy of the rule can drift from the first.
 */
unsigned long wpe_place_hash(const char *text)
{
 unsigned long h = 5381;

 while (text && *text)
  h = h * 33 + (unsigned char)*text++;
 return h;
}

/* The four XDG base folders: the variable that moves each, and where it is below a home when unset. */
static const struct { const char *env; const char *below; } places_xdg_bases[WPE_XDG_BASES] = {
 { PLACES_XDG_CONFIG_ENV, PLACES_CONFIG_BELOW_HOME }, { "XDG_DATA_HOME", ".local/share" },
 { PLACES_XDG_STATE_ENV, PLACES_STATE_BELOW_HOME }, { "XDG_CACHE_HOME", ".cache" }
};

/**
 * wpe_xdg_base - One of the four XDG base folders a home keeps its programs' data in.
 * @which: WPE_XDG_CONFIG, WPE_XDG_DATA, WPE_XDG_STATE or WPE_XDG_CACHE;
 * @home: the home to look below, or NULL for none; @use_env: take the base
 * from its variable first when that is absolute (the process's own home);
 * @buf/@n: receive it.
 * Return: 0, or -1 when there is none or it does not fit.
 *
 * The sandbox refuses to show a folder that holds one of these, so that a
 * shell's history, an application's tokens or a keyring stay out of a command's
 * view whether or not their folder is named in a list.
 */
int wpe_xdg_base(int which, const char *home, int use_env, char *buf, size_t n)
{
 const char *base;

 if (which < 0 || which >= WPE_XDG_BASES)
  return -1;
 base = use_env ? getenv(places_xdg_bases[which].env) : NULL;
 if (places_is_absolute(base))
  return wpe_path_copy(buf, n, base);
 if (!places_is_absolute(home))
  return -1;
 return wpe_path_join(buf, n, home, places_xdg_bases[which].below);
}

/**
 * places_group_is_private - Is this group the user's own, with nobody else in it?
 * @gid: the group of a folder.
 *
 * True for the user's primary group when no other account is a member of it
 * and no other account has it as its primary group (the "one group per user"
 * layout of most distributions).  Letting such a group write a folder lets
 * nobody but the user in, so a machine whose umask is 0002 keeps using the
 * folder the user made for their temporary files.
 */
static int places_group_is_private(gid_t gid)
{
 struct passwd *pw;
 struct group *gr;
 uid_t me = geteuid();
 int others = 0;

 if (gid != getegid() || (gr = getgrgid(gid)) == NULL)
  return 0;
 if (gr->gr_mem != NULL && gr->gr_mem[0] != NULL)
  return 0;
 setpwent();
 while (!others && (pw = getpwent()) != NULL)
  others = pw->pw_gid == gid && pw->pw_uid != me;
 endpwent();
 return !others;
}

#define PLACES_OVERFLOW_UID_FILE "/proc/sys/kernel/overflowuid"
#define PLACES_UID_MAP_FILE      "/proc/self/uid_map"
#define PLACES_PROC_FILE_MAX     4096
#define PLACES_NUMBER_BASE       10
#define PLACES_MAP_FIELDS        3
#define PLACES_EVERY_UID         4294967295ULL   /* how many accounts there are: what the first namespace maps */

/**
 * places_read_overflow_uid - The uid the kernel shows for an owner this process cannot name.
 * @out: receives it.  Return: 0, or -1 when this system gives none.
 */
static int places_read_overflow_uid(unsigned long long *out)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("overflow uid", PLACES_PROC_FILE_MAX);
 WpeReadOutcome o;
 size_t len = 0;
 char *text = wpe_read_text(PLACES_OVERFLOW_UID_FILE, &ask, &len, &o);
 char *end;

 if (!text)
  return -1;
 *out = strtoull(text, &end, PLACES_NUMBER_BASE);
 len = (size_t)(end - text);
 free(text);
 return len > 0 ? 0 : -1;
}

/** places_line_end - Where the line that starts at @at ends: its line break, or the end of the text. */
static const char *places_line_end(const char *at)
{
 while (*at && *at != '\n')
  at++;
 return at;
}

/**
 * places_map_line_length - How many accounts one line of a map names.
 * @at: the line; @stop: where it ends (places_line_end).
 * Return: its third number, or 0 for a line that does not hold three.
 */
static unsigned long long places_map_line_length(const char *at, const char *stop)
{
 unsigned long long field = 0;
 char *end;
 int k;

 for (k = 0; k < PLACES_MAP_FIELDS; k++) {
  field = strtoull(at, &end, PLACES_NUMBER_BASE);
  if (end == at || end > stop)
   return 0;
  at = end;
 }
 return field;
}

/** wpe_places_map_names_everybody - See we_places.h. */
int wpe_places_map_names_everybody(const char *map)
{
 unsigned long long left = PLACES_EVERY_UID, length;
 const char *at, *stop;

 for (at = map; *at; at = *stop ? stop + 1 : stop) {
  stop = places_line_end(at);
  length = places_map_line_length(at, stop);
  if (length >= left)
   return 1;
  left -= length;
 }
 return 0;
}

/**
 * places_every_uid_is_mapped - Can this process name every owner there is?
 * Return: 1 outside a user namespace, in one that maps every account, and when the map cannot be read (nothing
 * is judged from it then); 0 in a namespace that maps only some accounts.
 */
static int places_every_uid_is_mapped(void)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("uid map", PLACES_PROC_FILE_MAX);
 WpeReadOutcome o;
 size_t len = 0;
 char *text = wpe_read_text(PLACES_UID_MAP_FILE, &ask, &len, &o);
 int whole;

 if (!text)
  return 1;
 whole = wpe_places_map_names_everybody(text);
 free(text);
 return whole;
}

/**
 * places_owner_is_the_system - Is this owner the one a user namespace shows for every account outside it?
 * @uid: the owner of a folder.
 * Return: 1 when @uid is the kernel's overflow uid and this process lives in a user namespace: the folder can
 * belong to an account outside it, such as the root of a distribution seen from distrobox, toolbox or a rootless
 * container.  A namespace that maps 65536 accounts has one of its own under that number too, so the caller asks
 * this only at the system's own folders.  0 outside a user namespace, and for any other owner.
 */
static int places_owner_is_the_system(uid_t uid)
{
 unsigned long long overflow;

 return places_read_overflow_uid(&overflow) == 0 && (unsigned long long)uid == overflow &&
        !places_every_uid_is_mapped();
}

/* The folders of the system that a user namespace shows as owned by nobody.  Every account outside the
   namespace shows as the same uid there, so another user's folder cannot be told from the system's by its
   owner: only these places, by their real path, are taken as the system's. */
static const char *const places_system_folders[] = {
 "/", "/tmp", "/var", "/var/tmp", "/home", "/run", "/run/user", NULL
};

/**
 * places_path_is_system_folder - Is the real path of @path one of the system's own folders?
 * @path: the folder; links are resolved before the comparison.
 */
static int places_path_is_system_folder(const char *path)
{
 char real[WPE_PATH_SIZE];
 size_t k;

 if (!realpath(path, real))
  return 0;
 for (k = 0; places_system_folders[k]; k++)
  if (strcmp(real, places_system_folders[k]) == 0)
   return 1;
 return 0;
}

/**
 * places_owner_is_the_system_at - Is the owner of the folder at @path the system's, by the namespace's overflow uid and the place?
 */
static int places_owner_is_the_system_at(uid_t uid, const char *path)
{
 return places_path_is_system_folder(path) && places_owner_is_the_system(uid);
}

/**
 * places_folder_refusal - Why may somebody else rename inside this folder?
 * @st: the folder's status; @path: where it is (an owner the namespace cannot name is the system's only at
 * the system's own folders).
 * Return: NULL when nobody but the user (and root) can, else the reason word
 * (WPE_TMP_WHY_*) of the first check that failed.
 *
 * Owned by this user or by root.  When others, or a group that is not the
 * user's private one, can write it, only with the sticky bit set, which is
 * what keeps another user from renaming the editor's 0700 folder and
 * planting one of their own where the editor runs and opens files.  The
 * reason is one fixed word, so the trace tells the user which check refused
 * their $TMPDIR without naming anybody else's folder.
 */
static const char *places_folder_refusal(const struct stat *st, const char *path)
{
 if (!S_ISDIR(st->st_mode))
  return WPE_TMP_WHY_NOT_FOLDER;
 if (st->st_uid != geteuid() && st->st_uid != 0 && !places_owner_is_the_system_at(st->st_uid, path))
  return WPE_TMP_WHY_OWNER;
 if ((st->st_mode & S_ISVTX) != 0)
  return NULL;
 if ((st->st_mode & S_IWOTH) != 0)
  return WPE_TMP_WHY_OTHERS_WRITE;
 if ((st->st_mode & S_IWGRP) != 0 && !places_group_is_private(st->st_gid))
  return WPE_TMP_WHY_GROUP_WRITE;
 return NULL;
}

/**
 * places_path_refusal - Why is the folder at this path not safe to share?
 * @path: a folder without a link in its path.
 * Return: NULL when it is safe, else the reason word.
 */
static const char *places_path_refusal(const char *path)
{
 struct stat st;

 if (stat(path, &st) != 0)
  return strerror(errno);
 return places_folder_refusal(&st, path);
}

/**
 * places_chain_refusal - Why is a folder from the root down to this one not safe?
 * @real: an absolute path with no link in it (the answer of realpath).
 * Return: NULL when every folder is safe, else the reason word of the first
 * one that is not.
 *
 * A safe folder below one that another user can rename in is not safe: they
 * move it aside and put their own under the same name.  So the root, each
 * folder on the way and the last one are all judged.
 */
static const char *places_chain_refusal(const char *real)
{
 char walk[WPE_PATH_SIZE];
 size_t i, len = strlen(real);
 const char *why = places_path_refusal("/");

 if (wpe_path_copy(walk, sizeof walk, real) != 0)
  return WPE_TMP_WHY_TOO_LONG;
 for (i = 1; why == NULL && i <= len; i++)
 {
  char kept = walk[i];

  if (kept != '/' && kept != '\0')
   continue;
  walk[i] = '\0';
  why = places_path_refusal(walk);
  walk[i] = kept;
 }
 return why;
}

/** places_others_write - Can others, or a group that is not the user's private one, write what this mode is of? */
static int places_others_write(const struct stat *st)
{
 if ((st->st_mode & S_IWOTH) != 0)
  return 1;
 return (st->st_mode & S_IWGRP) != 0 && !places_group_is_private(st->st_gid);
}

/** wpe_places_planting_refusal - See we_places.h. */
const char *wpe_places_planting_refusal(const char *real)
{
 char folder[WPE_PATH_SIZE];
 struct stat st;

 if (stat(real, &st) != 0 || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)))
  return "it is neither a folder nor a file";
 if (st.st_uid != geteuid() && st.st_uid != 0 && !places_owner_is_the_system_at(st.st_uid, real))
  return "its owner is neither you nor root";
 if (places_others_write(&st))
  return "others can write it";
 if (S_ISDIR(st.st_mode))
  return places_chain_refusal(real) ? "others can write a folder above it" : NULL;
 if (wpe_path_folder(folder, sizeof folder, real) != 0 || places_chain_refusal(folder))
  return "others can write a folder above it";
 return NULL;
}

/**
 * places_user_cannot_write - Can the user of the editor change what is at @path, or make something there?
 * @path: an existing path with no link in it.  Return: 1 when it is not theirs and they have no right to write it.
 *
 * Not theirs: a file or folder the user owns can be changed (a mode is the owner's to change), whatever its mode says.
 */
static int places_user_cannot_write(const char *path)
{
 struct stat st;

 if (stat(path, &st) != 0 || st.st_uid == geteuid())
  return 0;
 return faccessat(AT_FDCWD, path, W_OK, AT_EACCESS) != 0;
}

/** wpe_places_user_cannot_write - See we_places.h. */
int wpe_places_user_cannot_write(const char *path)
{
 char cut[WPE_PATH_SIZE], real[WPE_PATH_SIZE], walk[WPE_PATH_SIZE];
 char *slash;
 size_t i, len;

 if (path[0] != '/' || wpe_path_copy(cut, sizeof cut, path) != 0)
  return 0;
 while (!realpath(cut, real)) {      /* the deepest part that exists: nothing can be made below it but by who writes there */
  if (errno != ENOENT && errno != ENOTDIR)
   return 0;
  slash = strrchr(cut, '/');
  if (slash == cut)
   cut[1] = '\0';
  else
   *slash = '\0';
 }
 len = strlen(real);
 if (wpe_path_copy(walk, sizeof walk, real) != 0 || !places_user_cannot_write("/"))
  return 0;
 for (i = 1; i <= len; i++) {
  char kept = walk[i];
  int ok;

  if (kept != '/' && kept != '\0')
   continue;
  walk[i] = '\0';
  ok = places_user_cannot_write(walk);
  walk[i] = kept;
  if (!ok)
   return 0;
 }
 return 1;
}

/**
 * places_tmp_refusal - Why may the editor not make its folder inside this one?
 * @path: the folder $TMPDIR names.
 * @real/@n: receive the folder with every link resolved.
 * Return: NULL when it may, else the reason word.
 *
 * Judged on the resolved path, folder by folder (see places_chain_refusal),
 * and the caller makes its folder on the resolved path too, so a link that
 * is swapped afterwards leads nowhere.  The last folder must also be one the
 * user can write.
 */
static const char *places_tmp_refusal(const char *path, char *real, size_t n)
{
 char resolved[WPE_PATH_SIZE];
 const char *why;

 if (realpath(path, resolved) == NULL)
  return strerror(errno);
 why = places_chain_refusal(resolved);
 if (why != NULL)
  return why;
 if (access(resolved, W_OK | X_OK) != 0)
  return WPE_TMP_WHY_NOT_WRITABLE;
 return wpe_path_copy(real, n, resolved) == 0 ? NULL : WPE_TMP_WHY_TOO_LONG;
}

/**
 * wpe_tmp_base_why - wpe_tmp_base, and the reason when $TMPDIR is given up.
 * @buf/@n: receive the folder.
 * @why: receives NULL, or the reason word (WPE_TMP_WHY_*) when the answer is
 *   WPE_TMP_BASE_REFUSED.  May be NULL.
 * Return: as wpe_tmp_base.
 *
 * Lets the trace tell a user why their $TMPDIR was not used (for example a
 * sandbox whose system folders belong to an unknown user) in one fixed word,
 * never the name of a folder that is somebody else's.
 */
int wpe_tmp_base_why(char *buf, size_t n, const char **why)
{
 const char *env = getenv(PLACES_TMPDIR_ENV);
 const char *refusal;

 if (why != NULL)
  *why = NULL;
 if (env == NULL || env[0] == '\0')
  return wpe_tmp_fallback(buf, n);
 refusal = places_is_absolute(env) ? places_tmp_refusal(env, buf, n) : WPE_TMP_WHY_RELATIVE;
 if (refusal == NULL)
  return WPE_TMP_BASE_TAKEN;
 if (wpe_tmp_fallback(buf, n) != 0)
  return -1;
 if (why != NULL)
  *why = refusal;
 return WPE_TMP_BASE_REFUSED;
}

/**
 * wpe_tmp_named - What $TMPDIR says, as the user wrote it.
 * Return: its words, "" when it is not set.
 *
 * What the user gets: the line that says why his TMPDIR was not taken quotes
 * what he set.  It is never a folder to use: wpe_tmp_base judges that.
 */
const char *wpe_tmp_named(void)
{
 const char *env = getenv(PLACES_TMPDIR_ENV);

 return env != NULL ? env : "";
}

/**
 * wpe_tmp_base - The folder the editor makes its temporary folder in.
 * @buf/@n: receive it.
 * Return: WPE_TMP_BASE_TAKEN (0) with $TMPDIR (links resolved) in @buf, or the fallback when
 * none is set; WPE_TMP_BASE_REFUSED (1) with the fallback in @buf when $TMPDIR is set but
 * is relative, too long, missing, not writable or not safe to share (see
 * places_tmp_refusal); -1 when even the fallback does not fit.
 *
 * A user who sets $TMPDIR gets the editor's scratch files there, as with vim
 * and nano, and a stale value never stops the editor from starting.
 */
int wpe_tmp_base(char *buf, size_t n)
{
 return wpe_tmp_base_why(buf, n, NULL);
}

/**
 * wpe_tmp_fallback - The folder of last resort for the temporary folder.
 * @buf/@n: receive it.
 * Return: 0, or -1 when it does not fit.
 *
 * What the editor falls back to when $TMPDIR cannot hold its folder, so that
 * no other file names the system's temporary folder itself.
 */
int wpe_tmp_fallback(char *buf, size_t n)
{
 return wpe_path_copy(buf, n, PLACES_TMP_FALLBACK);
}

/** wpe_run_dir_set - Name the private folder this run made at its start. */
void wpe_run_dir_set(const char *path)
{
 if (path == NULL || wpe_path_copy(places_run_dir, sizeof places_run_dir, path) != 0)
  places_run_dir[0] = '\0';
}

/**
 * wpe_run_dir - The private folder of this run.
 * @buf/@n: receive it.
 * Return: 0, or -1 when none was named (a test that never made one).
 */
int wpe_run_dir(char *buf, size_t n)
{
 if (places_run_dir[0] == '\0')
  return -1;
 return wpe_path_copy(buf, n, places_run_dir);
}
