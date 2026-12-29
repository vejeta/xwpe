/* we_gitserve.c -- the editor's end of the door a session's git comes to.  See we_gitserve.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "we_ai.h"
#include "we_ai_path.h"
#include "we_contain.h"
#include "we_fdloop.h"
#include "we_fmt.h"
#include "we_gitdoor.h"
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
#define SERVE_LOCK_TAIL  ".lock"     /* git's own rule: who writes a file holds this name beside it */
#define SERVE_SAID       512
#define SERVE_SHOWN      (4 * SERVE_SAID)   /* a control byte written out takes more room */
#define SERVE_TOLD_LINES 5
#define SERVE_LINE_HEAD  3                  /* what stands before the words of an ASK */

#define SERVE_GIT        "git"
#define SERVE_GONE       "taken away: "     /* before the name, where no value can say it */

#define SERVE_NO_GIT     "git: This is no git command. Nothing was changed."
#define SERVE_NO         "git: The answer was no. Nothing was changed."
#define SERVE_NOT_KEPT   "git: The answer was no. The repository's settings are as they were."
#define SERVE_NOT_HELD   "git: This is no repository of the session. Its settings are as they were."
#define SERVE_MEANWHILE  "git: The repository's settings were changed meanwhile. Run the command again."
#define SERVE_NOT_SHOWN  "git: The change cannot be shown in a question: a section's name is too long, or memory is short. " \
                         "The repository's settings are as they were."
#define SERVE_TOO_LONG   "git: The change cannot be shown whole in a question: it is too long. " \
                         "The repository's settings are as they were."
#define SERVE_BOX_MAX    (32u * 1024u)      /* the most text of a question: some thirty pages of a small screen */
#define SERVE_LOCKED     "git: Another git writes the repository's settings now. Run the command again."

/** What a caller waits for. */
typedef enum { SERVE_IDLE, SERVE_MAY_RUN, SERVE_MAY_KEEP } ServeWait;

/** One front at the door. */
typedef struct {
 int fd, id;
 ServeWait wait;
 int put;                         /* its question is before the user */
 int shown;                       /* the user said yes to the words in @line; one text uses it up */
 WpeGitdoorMsg line;              /* the ASK: the folder, the repository and the words */
 char repo[WPE_PATH_RESOLVED_MAX]; /* the ASK's repository, where its name leads */
 WpeGitdoorMsg now;               /* the message that arrives, or waits for its answer */
 char *more;                      /* what the words did not show, a line for each, or NULL */
} ServeCaller;

static ServeCaller *serve_callers[SERVE_CALLERS];
static WpeGitserveAsker serve_asker;
static int serve_door = -1, serve_next_id = 1;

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
 c->wait = SERVE_IDLE;
 c->put = 0;
 c->shown = 0;
}

/** serve_drop - The caller at @i is gone: take its question back and free it. */
static void serve_drop(int i)
{
 ServeCaller *c = serve_callers[i];

 serve_callers[i] = NULL;
 wpe_fd_del(c->fd);
 close(c->fd);
 if (c->put && serve_asker)
  serve_asker(c->id, "", "", 0, NULL, NULL);
 wpe_gitdoor_forget(&c->line);
 wpe_gitdoor_forget(&c->now);
 free(c->more);
 free(c);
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
 * serve_write - Write @to into the file @path itself, when it still holds @from.
 *
 * The bytes go into the file that is there, whose hold stays; the whole new text is on the disk beside it
 * first, and a write that fails puts the old text back.
 * Return: NULL, or why it was not written (@said may hold the sentence).
 */
static const char *serve_write(const char *path, const char *from, const char *to, char *said, size_t n)
{
 WpeWriteAside aside;
 WpeWriteOutcome o;

 if (!serve_still(path, from))
  return SERVE_MEANWHILE;
 if (wpe_write_aside_make(&aside, path, WPE_WRITE_NOFOLLOW, to, &o) == 0) {
  aside.in_place = 1;
  if (wpe_write_aside_commit(&aside, to, &o) == 0)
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

/** serve_keep - Write the text the caller @c left, under git's own lock, and answer it. */
static void serve_keep(ServeCaller *c)
{
 char path[WPE_PATH_SIZE], lock[WPE_PATH_SIZE], said[WPE_WRITE_SENTENCE_MAX];
 const char *why = SERVE_LOCKED;
 int fd;

 if (wpe_git_config_path(c->now.text[1], path, sizeof path) != 0 ||
     WPE_FMT_WHOLE(lock, "%s" SERVE_LOCK_TAIL, path) != 0) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
  return;
 }
 fd = open(lock, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
 if (fd >= 0) {
  close(fd);
  why = serve_write(path, c->now.text[2], c->now.text[3], said, sizeof said);
  if (wpe_write_unlink_at(AT_FDCWD, lock) != 0)
   wpe_ai_trace("git door: the lock stays: %s", strerror(errno));
 }
 if (!why) {
  wpe_gitwatch_own_settings(c->now.text[1], c->now.text[2], c->now.text[3]);
  serve_tell(c->now.text[2], c->now.text[3]);
 }
 serve_say(c, why ? WPE_GITDOOR_NO : WPE_GITDOOR_YES, why ? why : "");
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

/** serve_more_line - Add one change nobody was shown to the ServeRows @data, whole. */
static void serve_more_line(const char *name, const char *value, int gone, int careful, void *data)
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

/** serve_line_covers - Did @c's question name the repository its text is for?  A yes for one repository
 *  is none for another. */
static int serve_line_covers(const ServeCaller *c)
{
 return c->line.count > SERVE_LINE_HEAD && strcmp(c->repo, c->now.text[1]) == 0;
}

/** serve_find_unshown - Put every change of @c's text that its words did not show in @c->more.
 *  @found: receives 1 when there is one, 0 for none.  Return: NULL, or why it cannot be shown to the user. */
static const char *serve_find_unshown(ServeCaller *c, int *found)
{
 ServeRows rows = { NULL, 0 };
 size_t len = 0;

 free(c->more);
 c->more = NULL;
 rows.f = open_memstream(&c->more, &len);
 if (!rows.f)
  return SERVE_NOT_SHOWN;
 *found = wpe_gitset_unshown(c->now.text[2], c->now.text[3],
                             c->shown && serve_line_covers(c) ? c->line.count - SERVE_LINE_HEAD : 0,
                             c->line.text + SERVE_LINE_HEAD, serve_more_line, &rows);
 rows.lost |= ferror(rows.f) != 0;
 rows.lost |= fclose(rows.f) != 0;
 if (*found < 0 || rows.lost)
  return SERVE_NOT_SHOWN;
 return len > SERVE_BOX_MAX ? SERVE_TOO_LONG : NULL;
}

/** serve_judge_keep - Is the text of @c written at once, asked with all that nobody was shown, or refused? */
static void serve_judge_keep(ServeCaller *c)
{
 const char *from = c->now.text[2], *to = c->now.text[3], *why = NULL;
 char path[WPE_PATH_SIZE];
 int unshown = 0;

 if (c->now.count != 4 || !wpe_contain_git_holds(c->now.text[1]) ||
     wpe_git_config_path(c->now.text[1], path, sizeof path) != 0) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
  return;
 }
 if (!serve_still(path, from)) {   /* the difference from another text is not what would be written */
  serve_say(c, WPE_GITDOOR_NO, SERVE_MEANWHILE);
  return;
 }
 if (!wpe_gitset_tracks(from, to))
  why = serve_find_unshown(c, &unshown);
 if (why)                         /* what cannot be shown is not asked, and not written */
  serve_say(c, WPE_GITDOOR_NO, why);
 else if (!unshown)
  serve_keep(c);
 else
  c->wait = SERVE_MAY_KEEP;
}

/** serve_words_fit - Can the words of the ASK @m be read in a question? */
static int serve_words_fit(const WpeGitdoorMsg *m)
{
 size_t bytes = 0;
 int i;

 for (i = SERVE_LINE_HEAD; i < m->count && bytes <= WPE_GITDOOR_WORDS_MAX; i++)
  bytes += strlen(m->text[i]) + 1;
 return bytes <= WPE_GITDOOR_WORDS_MAX;
}

/** serve_take_line - Keep the words of @c's ASK for the text that follows them, and ask. */
static void serve_take_line(ServeCaller *c)
{
 if (strcmp(c->now.text[SERVE_LINE_HEAD], SERVE_GIT) != 0) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NO_GIT);
  return;
 }
 if (!serve_words_fit(&c->now)) {
  serve_say(c, WPE_GITDOOR_NO, WPE_GITDOOR_WORDS_LONG);
  return;
 }
 if (wpe_path_resolve(c->now.text[2], c->repo, sizeof c->repo) != WPE_PATH_RESOLVED) {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
  return;
 }
 wpe_gitdoor_forget(&c->line);
 c->line = c->now;
 memset(&c->now, 0, sizeof c->now);
 c->shown = 0;
 free(c->more);
 c->more = NULL;
 c->wait = SERVE_MAY_RUN;
}

/** serve_hear - One whole message of @c. */
static void serve_hear(ServeCaller *c)
{
 const char *what = c->now.text[0];

 if (strcmp(what, WPE_GITDOOR_KEEP) == 0) {
  serve_judge_keep(c);
 } else if (strcmp(what, WPE_GITDOOR_ASK) == 0 && c->now.count > SERVE_LINE_HEAD) {
  serve_take_line(c);
 } else {
  serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_HELD);
 }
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
 if (heard < 0 || (heard && c->wait != SERVE_IDLE))
  serve_drop(i);                  /* gone, or it speaks while its question waits */
 else if (heard)
  serve_hear(c);
 serve_ask_next();
}

/** serve_question - Put the question of @c. */
static void serve_question(ServeCaller *c)
{
 static char *const nameless[] = { SERVE_GIT, NULL };
 const int has_line = c->wait == SERVE_MAY_RUN || serve_line_covers(c);

 c->put = 1;
 serve_asker(c->id, has_line ? c->line.text[1] : c->now.text[1], has_line ? c->repo : c->now.text[1],
             has_line ? c->line.count - SERVE_LINE_HEAD : 1, has_line ? c->line.text + SERVE_LINE_HEAD : nameless,
             c->wait == SERVE_MAY_KEEP ? c->more : NULL);
}

/** serve_ask_next - One question at a time: put the oldest that waits, or answer no where nobody asks. */
static void serve_ask_next(void)
{
 ServeCaller *oldest = NULL;
 int i;

 for (i = 0; i < SERVE_CALLERS; i++) {
  ServeCaller *c = serve_callers[i];

  if (!c || c->wait == SERVE_IDLE)
   continue;
  if (c->put)
   return;
  if (!oldest || c->id < oldest->id)
   oldest = c;
 }
 if (!oldest)
  return;
 if (wpe_test_fault_count(WPE_TEST_FAULT_GIT_ASKED_YES) != 0)
  wpe_gitserve_answer(oldest->id, 1);
 else if (serve_asker)
  serve_question(oldest);
 else
  wpe_gitserve_answer(oldest->id, 0);
}

void wpe_gitserve_answer(int id, int yes)
{
 int i;

 for (i = 0; i < SERVE_CALLERS; i++) {
  ServeCaller *c = serve_callers[i];

  if (!c || c->id != id || c->wait == SERVE_IDLE)
   continue;
  if (c->wait == SERVE_MAY_KEEP && yes) {
   serve_keep(c);
  } else if (c->wait == SERVE_MAY_KEEP) {
   serve_say(c, WPE_GITDOOR_NO, SERVE_NOT_KEPT);
  } else {
   serve_say(c, yes ? WPE_GITDOOR_YES : WPE_GITDOOR_NO, yes ? "" : SERVE_NO);
   c->shown = yes;
  }
  serve_ask_next();
  return;
 }
}

/** serve_on_door - Somebody is at the door; with all places taken they are sent away. */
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
