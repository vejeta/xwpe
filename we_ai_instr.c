/* we_ai_instr.c -- see we_ai_instr.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_instr.h"
#include "we_fmt.h"
#include "we_journal.h"
#include "we_path.h"
#include "we_read.h"

#define INSTR_FNV_BASIS     14695981039346656037ULL
#define INSTR_FNV_PRIME     1099511628211ULL
#define INSTR_ABSENT        "-"
#define INSTR_HASH_CHARS    17           /* 16 hex digits and the NUL */
#define INSTR_RECORD_MAX    4096
#define INSTR_LINE_MAX      512
#define INSTR_NAME_SEP      ", "

#define INSTR_REMOVED_LEAD  "removed: "
#define INSTR_GROUP_SEP     "; "

/** instr_name_add - Append @name to the list @list of @n bytes, after ", " when it holds one, when it fits. */
static void instr_name_add(char *list, size_t n, const char *name)
{
 size_t have = strlen(list);

 if (have + strlen(name) + strlen(INSTR_NAME_SEP) >= n)
  return;
 (void)snprintf(list + have, n - have, "%s%s", have ? INSTR_NAME_SEP : "", name);
}

/** instr_fnv -The FNV-1a hash of @len bytes of @text, continuing from @h. */
static unsigned long long instr_fnv(unsigned long long h, const char *text, size_t len)
{
 size_t i;

 for (i = 0; i < len; i++) {
  h ^= (unsigned char)text[i];
  h *= INSTR_FNV_PRIME;
 }
 return h;
}

/** instr_file_word - What a file holds, as a word of hex digits, or "-" when it is not a readable file there. */
static void instr_file_word(const char *folder, const char *name, char *out, size_t n)
{
 char path[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("instructions", WPE_AI_INSTR_READ_MAX);
 WpeReadOutcome o;
 size_t len = 0;
 char *text;

 (void)snprintf(out, n, "%s", INSTR_ABSENT);
 if (wpe_path_join(path, sizeof path, folder, name) != 0)
  return;
 text = wpe_read_text(path, &ask, &len, &o);
 if (!text)
  return;
 (void)snprintf(out, n, "%016llx", instr_fnv(INSTR_FNV_BASIS, text, len));
 free(text);
}

/** instr_record_path - The record of @folder in @state_dir: "instr-<hash of the folder's name>". */
static int instr_record_path(const char *state_dir, const char *folder, char *out, size_t n)
{
 char leaf[64];

 (void)snprintf(leaf, sizeof leaf, "instr-%016llx", instr_fnv(INSTR_FNV_BASIS, folder, strlen(folder)));
 return wpe_path_join(out, n, state_dir, leaf);
}

/** instr_old_word - The word the record holds for @name, or "" when it names none. */
static void instr_old_word(const char *record, const char *name, char *out, size_t n)
{
 char want[INSTR_LINE_MAX];
 const char *at, *end;

 out[0] = '\0';
 (void)snprintf(want, sizeof want, "%s ", name);
 for (at = record; at && *at; at = *end ? end + 1 : end) {
  end = strchr(at, '\n');
  if (!end)
   end = at + strlen(at);
  if (strncmp(at, want, strlen(want)) == 0 && (size_t)(end - at) > strlen(want)) {
   size_t k = (size_t)(end - at) - strlen(want);
   if (k < n) {
    memcpy(out, at + strlen(want), k);
    out[k] = '\0';
   }
   return;
  }
 }
}

int wpe_ai_instr_changed(const char *state_dir, const char *folder, const char *const *names, size_t n,
                         char *out, size_t outn)
{
 char path[WPE_PATH_SIZE], now[INSTR_RECORD_MAX], word[INSTR_HASH_CHARS], old[INSTR_HASH_CHARS + 1];
 char *before = NULL, gone[WPE_AI_INSTR_NAMES_MAX];
 const char *why = NULL;
 size_t i, blen = 0, used = 0, changed = 0;
 int known;

 gone[0] = '\0';
 if (outn)
  out[0] = '\0';
 if (!state_dir || !state_dir[0] || instr_record_path(state_dir, folder, path, sizeof path) != 0)
  return -1;
 known = wpe_journal_read(path, &before, &blen, &why) == 0;
 now[0] = '\0';
 for (i = 0; i < n; i++) {
  instr_file_word(folder, names[i], word, sizeof word);
  used += (size_t)snprintf(now + used, sizeof now - used, "%s %s\n", names[i], word);
  if (!known)
   continue;
  instr_old_word(before, names[i], old, sizeof old);
  if (strcmp(old, word) == 0 || out == NULL)
   continue;
  if (strcmp(word, INSTR_ABSENT) == 0) {
   instr_name_add(gone, sizeof gone, names[i]);
   changed++;
   continue;
  }
  instr_name_add(out, outn, names[i]);
  changed++;
 }
 free(before);
 if (gone[0] && strlen(out) + strlen(INSTR_REMOVED_LEAD) + strlen(gone) + strlen(INSTR_GROUP_SEP) < outn)
  (void)snprintf(out + strlen(out), outn - strlen(out), "%s%s%s", out[0] ? INSTR_GROUP_SEP : "",
                 INSTR_REMOVED_LEAD, gone);
 if (used >= sizeof now || wpe_journal_write_whole(path, now, used) != 0)
  return -1;
 return changed ? 1 : 0;
}
