/* we_gitserve.c -- the editor's end of the door a session's git comes to.  See we_gitserve.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "we_ai.h"
#include "we_ai_path.h"
#include "we_contain.h"
#include "we_far.h"
#include "we_fdloop.h"
#include "we_fmt.h"
#include "we_gitdoor.h"
#include "we_gitlock.h"
#include "we_gitscan.h"
#include "we_gitserve.h"
#include "we_gitset.h"
#include "we_gitwatch.h"
#include "we_path.h"
#include "we_read.h"
#include "we_startcmd.h"
#include "we_testseam.h"
#include "we_write.h"

#define SERVE_LEAF       "git-door"
#define SERVE_CALLERS    8
#define SERVE_SAID       512
#define SERVE_SHOWN      (4 * SERVE_SAID)   /* a control byte written out takes more room */
#define SERVE_TOLD_LINES 5

#define SERVE_GIT        "git"
#define SERVE_GONE       "taken away: "     /* before the name, where no value can say it */

#define SERVE_NO_GIT     "git: This is no git command. Nothing was changed."
#define SERVE_NO  "git: The answer was no. The repository's settings are as they were."
#define SERVE_NOT_ASKED  "git: The user was not asked about this change: the assistant's turn had two noes already, or it " \
                         "ended. The repository's settings are as they were. Tell him what you want to change; in the " \
                         "next turn he is asked."
#define SERVE_NOT_HELD  "git: This is no repository of the session. Its settings are as they were."
#define SERVE_MEANWHILE  "git: The repository's settings were changed meanwhile. Run the command again."
#define SERVE_NOT_SHOWN  "git: The change cannot be shown in a question: a section's name is too long, or memory is short. " \
                         "The repository's settings are as they were."
#define SERVE_TOO_LONG   "git: The change cannot be shown whole in a question: it is too long. " \
                         "The repository's settings are as they were."
#define SERVE_BOX_MAX    (32u * 1024u)      /* the most text of a question: some thirty pages of a small screen */
#define SERVE_LOCKED     "git: Another git writes the repository's settings now. Run the command again."
#define SERVE_SILENT     "git: The repository's folder is not answering. Its settings were not written."
#define SERVE_NO_LOCK_FMT "git: The repository's settings could not be locked: %s. They are as they were."

/** One front at the door. */
typedef struct {
 int fd, id;
 int waits;                       /* its text is to be asked about */
 int put;                         /* its question is before the user */
 WpeGitdoorMsg now;               /* the message that arrives, or waits for its answer */
 char *changes;                   /* what its text changes, a line for each, or NULL */
 char linked[WPE_PATH_SIZE];      /* the file its settings are in, when their own name is a link to it, else "" */
} ServeCaller;

static ServeCaller *serve_callers[SERVE_CALLERS];
static WpeGitserveAsker serve_asker;
static int serve_door = -1, serve_next_id = 1;
static int serve_door_events = -1;   /* what the door listened for before all places were taken; -1: it listens */

static void serve_ask_next(void);

/** serve_say - Answer the message of @c with @word and the sentence @why. */
static void serve_say(ServeCaller *c, const char *word, const char *why)
{
 const char *texts[2];

 texts[0] = word;
 texts[1] = why;
 wpe_ai_trace("git door: %s %s", word, why);
 if (wpe_gitdoor_say(c->fd, 2, texts) != 0) {
  wpe_ai_trace("git door: nobody took the answer");
  (void)shutdown(c->fd, SHUT_RDWR);  /* half an answer may be out: the loop hears the end and drops it */
 }
 wpe_gitdoor_forget(&c->now);
 c->waits = 0;
 c->put = 0;
}

/** serve_door_look - Let the door ring only while a place is free: who comes meanwhile waits before it, as one
 *  whose question waits does. */
static void serve_door_look(void)
{
 int i;

 for (i = 0; i < SERVE_CALLERS && serve_callers[i]; i++)
  ;
 if (i == SERVE_CALLERS && serve_door_events < 0) {
  serve_door_events = wpe_fd_mute(serve_door);
 } else if (i < SERVE_CALLERS && serve_door_events >= 0) {
  wpe_fd_unmute(serve_door, serve_door_events);
  serve_door_events = -1;
 }
}

/** serve_drop - The caller at @i is gone: take its question back and free it. */
static void serve_drop(int i)
{
 ServeCaller *c = serve_callers[i];
 WpeGitserveQuestion over;

 memset(&over, 0, sizeof over);
 over.id = c->id;
 serve_callers[i] = NULL;
 wpe_fd_del(c->fd);
 close(c->fd);
 if (c->put && serve_asker)
  serve_asker(&over);
 wpe_gitdoor_forget(&c->now);
 free(c->changes);
 free(c);
 serve_door_look();
}

/** serve_read - The settings @path holds now.  Return: a text to free, or NULL; also for one with a zero byte,
 *  behind which git reads on and a write of the text would cut. */
static char *serve_read(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("a repository's settings");
 WpeReadOutcome outcome;
 size_t len = 0;
 char *text = wpe_read_text(path, &ask, &len, &outcome);

 if (!text || strlen(text) == len)
  return text;
 free(text);
 return NULL;
}

/** serve_still - Does the file @path still hold the text @from? */
static int serve_still(const char *path, const char *from)
{
 char *now = serve_read(path);
 const int same = now && strcmp(now, from) == 0;

 free(now);
 return same;
}

/**
 * serve_write - Under the lock @l, write @to into the file @path itself, when it still holds @from.
 *
 * The bytes go into the file that is there, whose hold stays; the whole new text is on the disk beside it
 * first, and a write that fails puts the old text back.
 * Return: NULL, or why it was not written (@said may hold the sentence).
 */
static const char *serve_write(WpeGitlock *l, const char *path, const char *from, const char *to, char *said, size_t n)
{
 WpeWriteAside *aside = wpe_gitlock_aside(l);
 WpeWriteOutcome o;
 int failed;

 if (!serve_still(path, from))
  return SERVE_MEANWHILE;
 if (wpe_write_aside_make(aside, path, WPE_WRITE_NOFOLLOW, to, &o) == 0) {
  aside->in_place = 1;
  wpe_gitlock_writing(l, 1);
  failed = wpe_write_aside_commit(aside, to, &o);
  wpe_gitlock_writing(l, 0);
  if (!failed)
   return NULL;
 }
 if (wpe_write_sentence(said, n, &o, WPE_WRITE_THEN_NOTHING_MORE) != 0)
  wpe_fmt_shown(said, n, "git: %s: %s", path, strerror(o.err));
 return said;
}

/** serve_tell_line - Hand one line to the pane, with every control byte written out: a value cannot clear
 *  the screen or start a line of its own. */
static void serve_tell_line(const char *line)
{
 char shown[SERVE_SHOWN];

 (void)wpe_startcmd_printable(line, shown, sizeof shown);
 wpe_contain_note(shown);
}

/** serve_tell_name - Say what the setting @name is now; past SERVE_TOLD_LINES names they are only counted. */
static void serve_tell_name(const char *name, const char *value, int gone, void *data)
{
 int *names = data;
 char line[SERVE_SAID];

 if (++*names > SERVE_TOLD_LINES)
  return;
 if (gone == 2)
  WPE_FMT_SHOWN(line, WPE_GITSERVE_TOLD_HEAD "%s taken away", name);
 else if (!value)
  WPE_FMT_SHOWN(line, WPE_GITSERVE_TOLD_HEAD "%s%s, with no value", gone ? SERVE_GONE : "", name);
 else
  WPE_FMT_SHOWN(line, WPE_GITSERVE_TOLD_HEAD "%s%s = %s", gone ? SERVE_GONE : "", name, value);
 serve_tell_line(line);
}

/** serve_tell - Say in the pane which settings were written, so no change is a silent one. */
static void serve_tell(const char *from, const char *to)
{
 char line[SERVE_SAID];
 int names = 0;

 if (wpe_gitset_changed_names(from, to, serve_tell_name, &names) != 0)
  wpe_ai_trace("git door: the change was not said: out of memory");
 if (names <= SERVE_TOLD_LINES)
  return;
 WPE_FMT_SHOWN(line, WPE_GITSERVE_TOLD_HEAD "%d more", names - SERVE_TOLD_LINES);
 serve_tell_line(line);
}

/** serve_is_silent - Does the folder of @c's repository not answer?  Then @c is told so, and the editor does not
 *  go to sleep on it. */
static int serve_is_silent(ServeCaller *c)
{
 if (wpe_far_answers(c->now.text[1], WPE_FAR_ANSWER_MS))
  return 0;
 serve_say(c, WPE_GITDOOR_NO, SERVE_SILENT);
 return 1;
}

/**
 * serve_file - The file the settings of @c's repository are in, as git finds it: a name `config` that is a link
 *  leads to it, and git writes, and locks, the file behind the link.
 * @path: receives it; @linked: receives it too when there is a link, else "".  Both hold WPE_PATH_SIZE bytes.
 * Return: 0, or -1.
 */
static int serve_file(const ServeCaller *c, char *path, char *linked)
{
 struct stat st;
 char *real;
 int bad;

 linked[0] = '\0';
 if (wpe_git_config_path(c->now.text[1], path, WPE_PATH_SIZE) != 0)
  return -1;
 if (lstat(path, &st) != 0 || !S_ISLNK(st.st_mode))
  return 0;
 real = realpath(path, NULL);
 if (!real)
  return -1;
 bad = wpe_fmt_whole(path, WPE_PATH_SIZE, "%s", real) != WPE_FMT_OK ||
       wpe_fmt_whole(linked, WPE_PATH_SIZE, "%s", real) != WPE_FMT_OK;
 free(real);
 return bad ? -1 : 0;
}

/** serve_keep - Write the text the caller @c left, under git's own lock, and answer it. */
static void serve_keep(ServeCaller *c)
{
 char path[WPE_PATH_SIZE], linked[WPE_PATH_SIZE], said[WPE_WRITE_SENTENCE_MAX];
 const char *why = SERVE_LOCKED;
 WpeGitlock *lock;
 int err = 0;

 if (serve_is_silent(c))
  return;
 if (serve_file(c, path, linked) != 0) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
  return;
 }
 if (strcmp(linked, c->linked) != 0) {      /* another file than the one he was shown */
  serve_say(c, WPE_GITDOOR_AGAIN, SERVE_MEANWHILE);
  return;
 }
 lock = wpe_gitlock_take(path, c->now.text[2], c->now.text[3], &err);
 if (lock) {
  why = serve_write(lock, path, c->now.text[2], c->now.text[3], said, sizeof said);
  wpe_gitlock_free(lock);
 } else if (err == ETIMEDOUT) {
  why = SERVE_SILENT;
 } else if (err != EEXIST) {
  WPE_FMT_SHOWN(said, SERVE_NO_LOCK_FMT, strerror(err));
  why = said;
 }
 if (!why) {
  wpe_gitwatch_own_settings(c->now.text[1], c->now.text[2], c->now.text[3]);
  serve_tell(c->now.text[2], c->now.text[3]);
 }
 if (why)
  serve_say(c, strcmp(why, SERVE_MEANWHILE) == 0 ? WPE_GITDOOR_AGAIN : WPE_GITDOOR_NO, why);
 else
  serve_say(c, WPE_GITDOOR_YES, "");
}

/** The rows of one question while they are gathered. */
typedef struct {
 FILE *f;
 int lost;                        /* a change is missing in them: the question may not be put */
} ServeRows;

/** serve_printable - @text whole, with every control byte written out, in memory of its own; or NULL. */
static char *serve_printable(const char *text)
{
 const size_t need = wpe_startcmd_printable(text, NULL, 0);
 char *shown = malloc(need + 1);

 if (shown)
  (void)wpe_startcmd_printable(text, shown, need + 1);
 return shown;
}

/** serve_change_line - Add one change to the ServeRows @data, whole. */
static void serve_change_line(const char *name, const char *value, int gone, int careful, void *data)
{
 char *key = serve_printable(name), *set = serve_printable(value ? value : "");
 ServeRows *rows = data;

 if (key && set)
  fprintf(rows->f, "| %s%s%s%s\n", gone ? SERVE_GONE : "", key, value ? " = " : ", with no value", set);
 else
  rows->lost = 1;
 if (careful && key)
  fprintf(rows->f, WPE_GITSERVE_CAREFUL_FMT "\n", key);
 free(key);
 free(set);
}

/** serve_linked_line - Say in @rows which file a yes writes, when the settings of @c are a link to it: it may be
 *  one that more than this repository reads. */
static void serve_linked_line(const ServeCaller *c, ServeRows *rows)
{
 char *file = serve_printable(c->linked);

 if (file)
  fprintf(rows->f, WPE_GITSERVE_LINKED_FMT "\n", file);
 else
  rows->lost = 1;
 free(file);
}

/** serve_find_changes - Put every change of @c's text in @c->changes.
 *  Return: NULL, or why they cannot be shown to the user. */
static const char *serve_find_changes(ServeCaller *c)
{
 ServeRows rows = { NULL, 0 };
 size_t len = 0;

 free(c->changes);
 c->changes = NULL;
 rows.f = open_memstream(&c->changes, &len);
 if (!rows.f)
  return SERVE_NOT_SHOWN;
 rows.lost = wpe_gitset_changes(c->now.text[2], c->now.text[3], serve_change_line, &rows) != 0;
 if (fflush(rows.f) == 0 && len && c->linked[0])
  serve_linked_line(c, &rows);
 rows.lost |= ferror(rows.f) != 0;
 rows.lost |= fclose(rows.f) != 0;
 if (rows.lost)
  return SERVE_NOT_SHOWN;
 return len > SERVE_BOX_MAX ? SERVE_TOO_LONG : NULL;
}

/** serve_is_stale - Has the repository of @c other settings by now than those its git started from? */
static int serve_is_stale(const ServeCaller *c)
{
 char path[WPE_PATH_SIZE], linked[WPE_PATH_SIZE];

 return serve_file(c, path, linked) != 0 || !serve_still(path, c->now.text[2]);
}

/** serve_names_git - Has the message of @c the words of a git command, or none at all? */
static int serve_names_git(const ServeCaller *c)
{
 return c->now.count == WPE_GITDOOR_BARE ||
        (c->now.count > WPE_GITDOOR_HEAD + 1 && strcmp(c->now.text[WPE_GITDOOR_HEAD], SERVE_GIT) == 0);
}

/** serve_hear - One whole message of @c: is its text written at once, asked with all it changes, or refused? */
static void serve_hear(ServeCaller *c)
{
 char path[WPE_PATH_SIZE];
 const char *why = NULL;

 if (strcmp(c->now.text[0], WPE_GITDOOR_KEEP) != 0 || c->now.count < WPE_GITDOOR_BARE ||
     !wpe_contain_git_holds(c->now.text[1])) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
  return;
 }
 if (!serve_names_git(c)) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NO_GIT);
  return;
 }
 if (serve_is_silent(c))
  return;
 if (serve_file(c, path, c->linked) != 0 || serve_is_stale(c)) {         /* the difference from another text is not what would be written */
  serve_say(c, WPE_GITDOOR_AGAIN, SERVE_MEANWHILE);
  return;
 }
 why = serve_find_changes(c);
 if (!why && !c->changes[0])      /* other blanks, or an empty section: for git the text as it is says the same */
  serve_say(c, WPE_GITDOOR_YES, "");
 else if (!c->linked[0] && wpe_gitset_tracks(c->now.text[2], c->now.text[3]))
  serve_keep(c);
 else if (why)                       /* what cannot be shown is not asked, and not written */
  serve_say(c, WPE_GITDOOR_NO, why);
 else
  c->waits = 1;
}

/** serve_on_caller - A front said something, or went away. */
static void serve_on_caller(int fd, void *data)
{
 ServeCaller *c = data;
 int i, heard;

 for (i = 0; i < SERVE_CALLERS && serve_callers[i] != c; i++)
  ;
 if (i == SERVE_CALLERS)
  return;
 heard = wpe_gitdoor_hear(fd, &c->now);
 if (heard < 0 || (heard && c->waits))
  serve_drop(i);                  /* gone, or it speaks while its question waits */
 else if (heard)
  serve_hear(c);
 serve_ask_next();
}

/** serve_question - Put the question of @c. */
static void serve_question(ServeCaller *c)
{
 static char *const nameless[] = { SERVE_GIT, NULL };
 const int has_line = c->now.count > WPE_GITDOOR_BARE;
 WpeGitserveQuestion q;

 q.id = c->id;
 q.repo = c->now.text[1];
 q.cwd = has_line ? c->now.text[WPE_GITDOOR_HEAD - 1] : q.repo;
 q.argc = has_line ? c->now.count - WPE_GITDOOR_HEAD : 1;
 q.argv = has_line ? c->now.text + WPE_GITDOOR_HEAD : nameless;
 q.changes = c->changes;
 q.said = !c->linked[0] && wpe_gitset_is_said(c->now.text[2], c->now.text[3], q.argc, q.argv);
 c->put = 1;
 serve_asker(&q);
}

/** serve_ask_next - One question at a time: put the oldest that waits, or answer no where nobody asks. */
static void serve_ask_next(void)
{
 ServeCaller *oldest = NULL;
 int i;

 for (i = 0; i < SERVE_CALLERS; i++) {
  ServeCaller *c = serve_callers[i];

  if (!c || !c->waits)
   continue;
  if (c->put)
   return;
  if (!oldest || c->id < oldest->id)
   oldest = c;
 }
 if (!oldest)
  return;
 if (serve_is_silent(oldest)) {
  serve_ask_next();
 } else if (serve_is_stale(oldest)) {    /* the answer before this one wrote them: git starts again from that text */
  serve_say(oldest, WPE_GITDOOR_AGAIN, SERVE_MEANWHILE);
  serve_ask_next();
 } else if (wpe_test_fault_count(WPE_TEST_FAULT_GIT_ASKED_YES) != 0)
  wpe_gitserve_answer(oldest->id, WPE_GITSERVE_YES);
 else if (serve_asker)
  serve_question(oldest);
 else
  wpe_gitserve_answer(oldest->id, WPE_GITSERVE_NOT_ASKED);
}

void wpe_gitserve_answer(int id, WpeGitserveAnswer answer)
{
 int i;

 for (i = 0; i < SERVE_CALLERS; i++) {
  ServeCaller *c = serve_callers[i];

  if (!c || c->id != id || !c->waits)
   continue;
  if (answer == WPE_GITSERVE_YES)
   serve_keep(c);
  else
   serve_say(c, WPE_GITDOOR_NO, answer == WPE_GITSERVE_NO ? SERVE_NO : SERVE_NOT_ASKED);
  serve_ask_next();
  return;
 }
}

/** serve_on_door - Somebody is at the door, and a place is free (serve_door_look). */
static void serve_on_door(int listener, void *data)
{
 const int fd = wpe_gitdoor_accept(listener);
 ServeCaller *c;
 int i;

 (void)data;
 if (fd < 0)
  return;
 for (i = 0; i < SERVE_CALLERS && serve_callers[i]; i++)
  ;
 c = i < SERVE_CALLERS ? calloc(1, sizeof *c) : NULL;
 if (c && wpe_fd_add(fd, POLLIN,serve_on_caller, c) != 0) {
  free(c);
  c = NULL;
 }
 if (!c) {
  close(fd);
  return;
 }
 c->fd = fd;
 c->id = serve_next_id++;
 serve_callers[i] = c;
 serve_door_look();
}

void wpe_gitserve_asker_set(WpeGitserveAsker ask)
{
 serve_asker = ask;
}

void wpe_gitserve_begin(void)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 char path[WPE_PATH_SIZE];

 if (serve_door >= 0)
  return;
 if (wpe_own_dir(WPE_OWN_RUN, NULL, WPE_OWN_LOOK, &d, &o) != 0 ||
     wpe_path_join(path, sizeof path, d.path, SERVE_LEAF) != 0 || (serve_door = wpe_gitdoor_listen(path)) < 0) {
  wpe_ai_trace("git door: not opened: %s", strerror(errno));
  return;
 }
 if (wpe_fd_add(serve_door, POLLIN,serve_on_door, NULL) != 0) {
  close(serve_door);
  serve_door = -1;
  return;
 }
 wpe_contain_git_door_set(path);
}
