/* we_ai_ckfolder.c -- how long a checkpoint's folder lives (see we_ai_ckfolder.h). */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_ai_ckfolder.h"
#include "we_fmt.h"
#include "we_journal.h"
#include "we_path.h"
#include "we_places.h"
#include "we_read.h"
#include "we_treedrop.h"
#include "we_write.h"

/** What the read owner is told the checkpoints' folder is read for. */
#define CKF_READ_WHAT        "the checkpoints' folder"

/** The words of the record's lines after the owner line, and its room. */
#define CKF_TAG_HOST         "host"
#define CKF_TAG_PIDNS        "pidns"
#define CKF_TAG_FOLDER       "folder"
#define CKF_TAG_STATE        "state"
#define CKF_STATE_UNREVIEWED "unreviewed"
#define CKF_STATE_SETTLED    "settled"
#define CKF_WORD_ROOM        (WPE_PATH_SIZE * 3)
#define CKF_RECORD_ROOM      (WPE_JOURNAL_OWNER_MAX + 4 * CKF_WORD_ROOM)
#define CKF_PIDNS_LINK       "/proc/self/ns/pid"
#define CKF_NO_PIDNS         "-"
#define CKF_HOST_ROOM        256
#define CKF_SUFFIX_MODES     "-modes"
#define CKF_SIZE_DEPTH       8

/** The entries one start removes at most, so a start never waits long before its first paint. */
#define CKF_DROP_BOUND       20000L

static WpeCkfSummary ckf_found;
static int           ckf_told;

/**
 * ckf_state_path - The full path of a folder below the state folder.
 * @leaf: "checkpoints/<time>-<pid>"; @path/@n: receive it.
 * Return: 0, or -1 when there is no state folder or the path does not fit.
 */
static int ckf_state_path(const char *leaf, char *path, size_t n)
{
 char state[WPE_PATH_SIZE];

 if (wpe_state_dir(state, sizeof state) != 0) return -1;
 return wpe_fmt_whole(path, n, "%s/%s", state, leaf) == WPE_FMT_OK ? 0 : -1;
}

/** ckf_base - The last component of a path. */
static const char *ckf_base(const char *path)
{
 const char *slash = strrchr(path, '/');

 return slash ? slash + 1 : path;
}

/**
 * ckf_name_is_ours - Is this the name the editor gives a checkpoint's folder?
 * @name: "<time>-<pid>" with "-modes" after it for a git checkpoint's.
 */
static int ckf_name_is_ours(const char *name)
{
 const char *p = name;
 size_t digits = 0;

 while (isdigit((unsigned char)*p)) { p++; digits++; }
 if (digits == 0 || *p != '-') return 0;
 p++;
 digits = 0;
 while (isdigit((unsigned char)*p)) { p++; digits++; }
 if (digits == 0) return 0;
 return *p == '\0' || strcmp(p, CKF_SUFFIX_MODES) == 0;
}

/** ckf_host_word - This machine's name as a record's word; "" when it cannot be told. */
static void ckf_host_word(char *word, size_t n)
{
 char host[CKF_HOST_ROOM];

 word[0] = '\0';
 if (gethostname(host, sizeof host) != 0 || host[0] == '\0') return;
 host[sizeof host - 1] = '\0';
 if (wpe_journal_word_put(word, n, host, strlen(host)) == 0) word[0] = '\0';
}

/** ckf_pidns_word - This process's pid namespace as a record's word; CKF_NO_PIDNS where the system has none. */
static void ckf_pidns_word(char *word, size_t n)
{
 char link[CKF_HOST_ROOM];
 ssize_t len = readlink(CKF_PIDNS_LINK, link, sizeof link - 1);

 if (len <= 0) {
  if (wpe_fmt_whole(word, n, "%s", CKF_NO_PIDNS) != WPE_FMT_OK) word[0] = '\0';
  return;
 }
 link[len] = '\0';
 if (wpe_journal_word_put(word, n, link, (size_t)len) == 0) word[0] = '\0';
}

/** ckf_unlink_record - Take a folder's record away (a removal needs no room on a full disk). */
static void ckf_unlink_record(const char *leaf)
{
 wpe_write_own_remove(WPE_OWN_STATE, leaf, WPE_CKF_RECORD);
}

/** wpe_ckf_mark - See we_ai_ckfolder.h. */
int wpe_ckf_mark(const char *leaf, WpeCkfState state)
{
 char owner[WPE_JOURNAL_OWNER_MAX], host[CKF_WORD_ROOM], pidns[CKF_WORD_ROOM], text[CKF_RECORD_ROOM];
 WpeWriteOutcome o;

 wpe_journal_owner_put(owner, sizeof owner);
 ckf_host_word(host, sizeof host);
 ckf_pidns_word(pidns, sizeof pidns);
 if (!owner[0] || !host[0] || !pidns[0]) return -1;
 if (wpe_fmt_whole(text, sizeof text, "%s %s %s\n%s\n%s %s\n%s %s\n%s %s\n%s %s\n", WPE_JOURNAL_MAGIC, WPE_CKF_KIND,
                   WPE_CKF_VERSION, owner, CKF_TAG_HOST, host, CKF_TAG_PIDNS, pidns, CKF_TAG_FOLDER, ckf_base(leaf),
                   CKF_TAG_STATE, state == WPE_CKF_SETTLED ? CKF_STATE_SETTLED : CKF_STATE_UNREVIEWED) != WPE_FMT_OK)
  return -1;
 if (wpe_write_own_bytes(WPE_OWN_STATE, leaf, WPE_CKF_RECORD, text, strlen(text), &o) == 0) return 0;
 if (state == WPE_CKF_UNREVIEWED) ckf_unlink_record(leaf);   /* never leave "settled" over copies the record does not know */
 return -1;
}

/** wpe_ckf_drop - See we_ai_ckfolder.h. */
int wpe_ckf_drop(const char *leaf)
{
 char path[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
 struct stat st;
 long used = 0;

 if (ckf_state_path(leaf, path, sizeof path) != 0) return -1;
 if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
 if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return -1;
 return wpe_tree_drop(path, st.st_dev, st.st_ino, st.st_mode & 0777, CKF_DROP_BOUND, lost, sizeof lost, &used) < 0 ? -1 : 0;
}

/** What a folder's record says; anything that cannot be judged is UNKNOWN and the folder stays. */
typedef enum { CKF_GONE_SETTLED, CKF_GONE_UNREVIEWED, CKF_UNKNOWN } CkfJudge;

/**
 * ckf_line - The value of the record's line that starts with @tag, decoded, in @out.
 * @text: the record (cut in place); @tag: the first word.
 * Return: 1 when the line is there and fits, else 0.
 */
static int ckf_line(char *text, const char *tag, char *out, size_t n)
{
 size_t tl = strlen(tag);
 char *p = text, *end;

 while (p && *p) {
  end = strchr(p, '\n');
  if (strncmp(p, tag, tl) == 0 && p[tl] == ' ') {
   size_t len = end ? (size_t)(end - p) - tl - 1 : strlen(p + tl + 1);

   if (len >= n) return 0;
   memcpy(out, p + tl + 1, len);
   out[len] = '\0';
   return 1;
  }
  p = end ? end + 1 : NULL;
 }
 return 0;
}

/** ckf_same_place - Does the record name this host and this pid namespace? */
static int ckf_same_place(char *text)
{
 char theirs[CKF_WORD_ROOM], mine[CKF_WORD_ROOM];

 ckf_host_word(mine, sizeof mine);
 if (!mine[0] || !ckf_line(text, CKF_TAG_HOST, theirs, sizeof theirs) || strcmp(theirs, mine) != 0) return 0;
 ckf_pidns_word(mine, sizeof mine);
 return mine[0] && ckf_line(text, CKF_TAG_PIDNS, theirs, sizeof theirs) && strcmp(theirs, mine) == 0;
}

/**
 * ckf_judge - Read a folder's record and say what the folder is.
 * @folder: the folder's full path; @name: its name; @made: receives the time the record was last written.
 * Return: the state of the folder when its editor is certainly gone, CKF_UNKNOWN for anything else: no record,
 * not the user's own, another version, another folder named in it, another host or pid namespace, an editor
 * that still runs, a name that is not the editor's.
 */
static CkfJudge ckf_judge(const char *folder, const char *name, time_t *made)
{
 char record[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], word[CKF_WORD_ROOM], *text;
 unsigned long version = 0;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 struct stat st;
 size_t len;
 CkfJudge verdict = CKF_UNKNOWN;

 if (!ckf_name_is_ours(name)) return CKF_UNKNOWN;
 if (wpe_fmt_whole(record, sizeof record, "%s/%s", folder, WPE_CKF_RECORD) != WPE_FMT_OK) return CKF_UNKNOWN;
 if (lstat(record, &st) != 0 || !S_ISREG(st.st_mode)) return CKF_UNKNOWN;
 if (wpe_journal_read(record, &text, &len, &why) != 0) return CKF_UNKNOWN;
 *made = st.st_mtime;
 if (!wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) ||
     strcmp(kind, WPE_CKF_KIND) != 0 || version != 2UL || !ckf_same_place(text) ||
     !ckf_line(text, CKF_TAG_FOLDER, word, sizeof word) || strcmp(word, name) != 0 ||
     wpe_journal_owner_alive(pid, &start, boot) || !ckf_line(text, CKF_TAG_STATE, word, sizeof word)) {
  free(text);
  return CKF_UNKNOWN;
 }
 if (strcmp(word, CKF_STATE_SETTLED) == 0) verdict = CKF_GONE_SETTLED;
 else if (strcmp(word, CKF_STATE_UNREVIEWED) == 0) verdict = CKF_GONE_UNREVIEWED;
 free(text);
 return verdict;
}

/**
 * ckf_bytes - What a folder and everything in it takes, never following a link.
 * @path: the folder; @depth: how many levels more it goes into.
 */
static long long ckf_bytes(const char *path, int depth)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CKF_READ_WHAT);
 WpeReadOutcome ro;
 DIR *d = wpe_read_folder(path, &ask, &ro);
 struct dirent *e;
 long long total = 0;

 if (!d) return 0;
 while ((e = readdir(d)) != NULL) {
  char sub[WPE_PATH_SIZE];
  struct stat st;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
  if (wpe_fmt_whole(sub, sizeof sub, "%s/%s", path, e->d_name) != WPE_FMT_OK || lstat(sub, &st) != 0) continue;
  if (S_ISREG(st.st_mode)) total += st.st_size;
  else if (S_ISDIR(st.st_mode) && depth > 0) total += ckf_bytes(sub, depth - 1);
 }
 closedir(d);
 return total;
}

/** One folder the walk found: its name and path, its judgement and when its record was written. */
typedef void (*CkfVisit)(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data);

/**
 * ckf_each - Judge every folder below the checkpoints' folder and hand each to @visit.
 * @visit/@data: the caller's.  A name that is not a folder of the user's own is not visited.
 */
static void ckf_each(CkfVisit visit, void *data)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CKF_READ_WHAT);
 WpeReadOutcome ro;
 struct dirent *e;
 DIR *dir;

 if (wpe_own_dir(WPE_OWN_STATE, WPE_CKF_SUB, WPE_OWN_LOOK, &d, &o) != 0) return;
 dir = wpe_read_folder(d.path, &ask, &ro);
 if (!dir) return;
 while ((e = readdir(dir)) != NULL) {
  char folder[WPE_PATH_SIZE];
  struct stat st;
  time_t made = 0;
  CkfJudge verdict;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
  if (wpe_fmt_whole(folder, sizeof folder, "%s/%s", d.path, e->d_name) != WPE_FMT_OK) continue;
  if (lstat(folder, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) continue;
  verdict = ckf_judge(folder, e->d_name, &made);
  visit(e->d_name, folder, verdict, made, data);
 }
 closedir(dir);
}

/** ckf_sweep_one - A start's look at one folder: settled goes, unreviewed is counted. */
static void ckf_sweep_one(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data)
{
 char leaf[WPE_PATH_SIZE];

 (void)data;
 if (verdict == CKF_GONE_UNREVIEWED) {
  ckf_found.count++;
  ckf_found.bytes += ckf_bytes(folder, CKF_SIZE_DEPTH);
  if (ckf_found.oldest == 0 || made < ckf_found.oldest) ckf_found.oldest = made;
  return;
 }
 if (verdict != CKF_GONE_SETTLED) return;
 if (wpe_fmt_whole(leaf, sizeof leaf, "%s/%s", WPE_CKF_SUB, name) == WPE_FMT_OK) (void)wpe_ckf_drop(leaf);
}

/** wpe_ckf_sweep - See we_ai_ckfolder.h. */
void wpe_ckf_sweep(time_t now)
{
 (void)now;
 memset(&ckf_found, 0, sizeof ckf_found);
 ckf_told = 0;
 ckf_each(ckf_sweep_one, NULL);
}

/** wpe_ckf_summary_take - See we_ai_ckfolder.h. */
int wpe_ckf_summary_take(WpeCkfSummary *s)
{
 if (ckf_told || ckf_found.count == 0) return 0;
 ckf_told = 1;
 *s = ckf_found;
 return 1;
}

/** The list wpe_ckf_runs builds. */
typedef struct { WpeCkfRun *run; int n, cap; } CkfList;

/** ckf_list_one - Add an unreviewed folder to the list. */
static void ckf_list_one(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data)
{
 CkfList *l = data;
 WpeCkfRun *r;

 if (verdict != CKF_GONE_UNREVIEWED) return;
 if (l->n == l->cap) {
  int cap = l->cap ? l->cap * 2 : 16;
  WpeCkfRun *grown = realloc(l->run, (size_t)cap * sizeof *grown);

  if (!grown) return;
  l->run = grown;
  l->cap = cap;
 }
 r = &l->run[l->n];
 memset(r, 0, sizeof *r);
 if (wpe_fmt_whole(r->leaf, sizeof r->leaf, "%s/%s", WPE_CKF_SUB, name) != WPE_FMT_OK) return;
 if (wpe_path_copy(r->path, sizeof r->path, folder) != 0) return;
 r->made = made;
 r->bytes = ckf_bytes(folder, CKF_SIZE_DEPTH);
 l->n++;
}

/** ckf_older - qsort order: the oldest first. */
static int ckf_older(const void *a, const void *b)
{
 time_t x = ((const WpeCkfRun *)a)->made, y = ((const WpeCkfRun *)b)->made;

 return x < y ? -1 : x > y;
}

/** wpe_ckf_runs - See we_ai_ckfolder.h. */
int wpe_ckf_runs(WpeCkfRun *out, int max)
{
 CkfList l = { NULL, 0, 0 };
 int n, i;

 ckf_each(ckf_list_one, &l);
 if (l.n > 1) qsort(l.run, (size_t)l.n, sizeof *l.run, ckf_older);
 for (i = 0; i < l.n && i < max; i++) out[i] = l.run[i];
 n = l.n;
 free(l.run);
 return n;
}
