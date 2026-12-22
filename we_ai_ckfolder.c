/* we_ai_ckfolder.c -- how long a checkpoint's folder lives (see we_ai_ckfolder.h). */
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

/** The words of the record's third line, and its room. */
#define CKF_STATE_TAG        "state"
#define CKF_STATE_UNREVIEWED "unreviewed"
#define CKF_STATE_SETTLED    "settled"
#define CKF_RECORD_ROOM      (WPE_JOURNAL_OWNER_MAX + 64)

/** What the read owner is told the checkpoints' folder is read for. */
#define CKF_READ_WHAT        "the checkpoints' folder"

/** The entries one start removes at most, so a start never waits long before its first paint. */
#define CKF_DROP_BOUND       20000L

static char ckf_left[WPE_CKF_LEFT_MAX][WPE_PATH_SIZE];
static int  ckf_left_n, ckf_left_next, ckf_left_skipped;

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

/** wpe_ckf_mark - See we_ai_ckfolder.h. */
int wpe_ckf_mark(const char *leaf, WpeCkfState state)
{
 char owner[WPE_JOURNAL_OWNER_MAX], text[CKF_RECORD_ROOM];
 WpeWriteOutcome o;

 wpe_journal_owner_put(owner, sizeof owner);
 if (!owner[0]) return -1;
 if (WPE_FMT_WHOLE(text, "%s %s %s\n%s\n%s %s\n", WPE_JOURNAL_MAGIC, WPE_CKF_KIND, WPE_CKF_VERSION, owner,
                   CKF_STATE_TAG, state == WPE_CKF_SETTLED ? CKF_STATE_SETTLED : CKF_STATE_UNREVIEWED) != WPE_FMT_OK)
  return -1;
 return wpe_write_own_bytes(WPE_OWN_STATE, leaf, WPE_CKF_RECORD, text, strlen(text), &o);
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

/** What a folder's record says; anything that cannot be read is UNKNOWN and the folder stays. */
typedef enum { CKF_GONE_SETTLED, CKF_GONE_UNREVIEWED, CKF_RUNNING, CKF_UNKNOWN } CkfJudge;

/**
 * ckf_state_of - What the third line of a record says.
 * @text: the record, cut in place.
 * Return: CKF_GONE_SETTLED or CKF_GONE_UNREVIEWED, CKF_UNKNOWN for any other line.
 */
static CkfJudge ckf_state_of(char *text)
{
 char *line = strchr(text, '\n'), *end;

 line = line ? strchr(line + 1, '\n') : NULL;
 if (!line) return CKF_UNKNOWN;
 line++;
 end = strchr(line, '\n');
 if (!end) return CKF_UNKNOWN;
 *end = '\0';
 if (strcmp(line, CKF_STATE_TAG " " CKF_STATE_SETTLED) == 0) return CKF_GONE_SETTLED;
 if (strcmp(line, CKF_STATE_TAG " " CKF_STATE_UNREVIEWED) == 0) return CKF_GONE_UNREVIEWED;
 return CKF_UNKNOWN;
}

/**
 * ckf_judge - Read a folder's record and say what the folder is.
 * @folder: the folder's full path; @made: receives the time the record was last written.
 * Return: CKF_RUNNING when the editor that made it still runs (by pid, start time and boot), the state of
 * the folder when that editor is gone, CKF_UNKNOWN when there is no record, it is not the user's own or it
 * is not this version's.
 */
static CkfJudge ckf_judge(const char *folder, time_t *made)
{
 char record[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *text;
 unsigned long version = 0;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 struct stat st;
 size_t len;
 CkfJudge verdict = CKF_UNKNOWN;

 if (WPE_FMT_WHOLE(record, "%s/%s", folder, WPE_CKF_RECORD) != WPE_FMT_OK) return CKF_UNKNOWN;
 if (lstat(record, &st) != 0 || !S_ISREG(st.st_mode)) return CKF_UNKNOWN;
 if (wpe_journal_read(record, &text, &len, &why) != 0) return CKF_UNKNOWN;
 *made = st.st_mtime;
 if (!wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) ||
     strcmp(kind, WPE_CKF_KIND) != 0 || version != 1UL) {
  free(text);
  return CKF_UNKNOWN;
 }
 if (wpe_journal_owner_alive(pid, &start, boot)) {
  free(text);
  return CKF_RUNNING;
 }
 verdict = ckf_state_of(text);
 free(text);
 return verdict;
}

/** ckf_remember - Keep the path of a folder with unreviewed changes, to be named once. */
static void ckf_remember(const char *folder)
{
 if (ckf_left_n < WPE_CKF_LEFT_MAX && wpe_path_copy(ckf_left[ckf_left_n], sizeof ckf_left[0], folder) == 0)
  ckf_left_n++;
 else
  ckf_left_skipped++;
}

/**
 * ckf_look_at - Decide one entry of the checkpoints' folder.
 * @name: its name; @base: the checkpoints' folder; @now: the time now.
 */
static void ckf_look_at(const char *name, const char *base, time_t now)
{
 char leaf[WPE_PATH_SIZE], folder[WPE_PATH_SIZE];
 struct stat st;
 time_t made = 0;
 CkfJudge verdict;

 if (WPE_FMT_WHOLE(folder, "%s/%s", base, name) != WPE_FMT_OK) return;
 if (lstat(folder, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return;
 verdict = ckf_judge(folder, &made);
 if (verdict == CKF_GONE_UNREVIEWED && now - made >= (time_t)WPE_CKF_KEEP_DAYS * WPE_CKF_SECONDS_PER_DAY)
  verdict = CKF_GONE_SETTLED;     /* kept its days: from here nothing waits for it */
 if (verdict == CKF_GONE_UNREVIEWED) {
  ckf_remember(folder);
  return;
 }
 if (verdict != CKF_GONE_SETTLED) return;
 if (WPE_FMT_WHOLE(leaf, "%s/%s", WPE_CKF_SUB, name) == WPE_FMT_OK) (void)wpe_ckf_drop(leaf);
}

/** wpe_ckf_sweep - See we_ai_ckfolder.h. */
void wpe_ckf_sweep(time_t now)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CKF_READ_WHAT);
 WpeReadOutcome ro;
 struct dirent *e;
 DIR *dir;

 ckf_left_n = ckf_left_next = ckf_left_skipped = 0;
 if (wpe_own_dir(WPE_OWN_STATE, WPE_CKF_SUB, WPE_OWN_LOOK, &d, &o) != 0) return;
 dir = wpe_read_folder(d.path, &ask, &ro);
 if (!dir) return;
 while ((e = readdir(dir)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
  ckf_look_at(e->d_name, d.path, now);
 }
 closedir(dir);
}

/** wpe_ckf_left_take - See we_ai_ckfolder.h. */
int wpe_ckf_left_take(char *path, size_t n, int *more)
{
 if (ckf_left_next >= ckf_left_n) return 0;
 if (wpe_path_copy(path, n, ckf_left[ckf_left_next]) != 0) path[0] = '\0';
 ckf_left_next++;
 *more = ckf_left_n - ckf_left_next + (ckf_left_next == ckf_left_n ? ckf_left_skipped : 0);
 return 1;
}
