/* we_endwork.c -- the work that is pending when the editor ends
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   One owner for the work the editor has in flight, the one question that
   asks what to do with it, and the note of an end nobody was asked about.
   Each part of the editor that can be busy registers its kind where it sets
   itself up; nothing here keeps a list of the editor's kinds and nothing
   here reaches the screen, the windows or the assistant.

   What the user gains: a quit asks once, says what it will do with
   everything that is going on, and does nothing of it until the answer is
   given; and an end from outside (a "kill", a logout, a closed terminal
   window, a lost display, an error exit) leaves one small note per editor
   that the next start in the same folder shows once, so work that was
   stopped is named instead of silently gone.

   How: the registry is a table of at most WPE_ENDWORK_KINDS_MAX kinds, in
   the order they registered, which is the order of the lines of the
   question.  The question is built here and shown by a hook (the box), as
   the window owner's hooks are, so this file links without the editor.  The
   note is written below the state folder by the write owner
   (wpe_write_own_bytes: the folder judged on descriptors, the file made
   with O_EXCL and O_NOFOLLOW at 0600, an old note of ours replaced whole,
   anything else at the name left alone and said) and read back by the read
   owner from a name judged to be a regular file of this user at 0600, so a
   file planted at the name is neither shown nor removed.  The note holds
   what each kind's own note function says happened, one record per file,
   never the sentence of the box.  Every line that holds a name from outside
   the editor goes through the fit owner, so a name cannot forge a line of
   the note or drive a terminal. */

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "we_endwork.h"
#include "we_fit.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_places.h"
#include "we_read.h"
#include "we_write.h"

/* The folder below the state folder that holds the notes, and the leaf's
   ending: <hash of the folder's path>-<pid>.txt. */
#define ENDWORK_NOTE_DIR "end-notes"
#define ENDWORK_NOTE_SUFFIX ".txt"

/* The line that says what a note is, and the keys of its records.  A note
   that does not hold them is not one of ours: it is removed and reported. */
#define ENDWORK_NOTE_MAGIC "xwpe end note 2"
#define ENDWORK_KEY_DATE "date "
#define ENDWORK_KEY_WHY "why "
#define ENDWORK_KEY_FOLDER "folder "
#define ENDWORK_KEY_KIND "kind "
#define ENDWORK_KEY_REC "rec "
#define ENDWORK_KEY_PATH "path "

/* The room for the date of a note ("2026-12-22 14:03"). */
#define ENDWORK_DATE_MAX 32
#define ENDWORK_DATE_UNKNOWN "unknown date"

/* The room for the shown form of one kind's sentence, and for a path in its
   shown form: a folder or a file whose shown form does not fit the room is
   not named in a note. */
#define ENDWORK_SHOWN_MAX WPE_FIT_SIZE(WPE_ENDWORK_LINE_MAX)
#define ENDWORK_PATH_CELLS 2048
#define ENDWORK_PATH_SHOWN_MAX WPE_FIT_SIZE(ENDWORK_PATH_CELLS)

/* The room for an id in a note's record: an id is a word of the editor's
   own, and a longer one is not a note of ours. */
#define ENDWORK_ID_MAX 64

/* How many records a note can hold, and how many notes of one folder one
   start reads. */
#define ENDWORK_RECS_ALL (WPE_ENDWORK_KINDS_MAX * WPE_ENDWORK_RECS_MAX)
#define ENDWORK_NOTES_MAX 8

/* The title of the one question. */
#define ENDWORK_TITLE "Quit xwpe?"

/* What the next start says of a note that cannot be shown. */
#define ENDWORK_SAYS_UNREAD "The note of the last session could not be read; it was removed."
#define ENDWORK_SAYS_TOO_BIG "The note of the last session was too big to read; it was removed."
#define ENDWORK_SAYS_REFUSED "A file at the name of the last session's note is not the editor's own; it was left alone."
#define ENDWORK_SAYS_NO_FOLDER "the note of this end was not kept: the folder's name is too long for it"

/* The reason's token in the note, and the words the next start says.  The
   token is stable, so the words may change without making an old note
   unreadable. */
static const char *const endwork_why_token[] = {
 "asked", "sigterm", "sighup", "input-gone", "display-lost", "error"
};
static const char *const endwork_why_says[] = {
 "the user asked to end",
 "the editor was asked to end",
 "the terminal was closed",
 "the terminal went away",
 "the display was lost",
 "the editor met an error"
};
#define ENDWORK_WHYS ((int)(sizeof endwork_why_token / sizeof endwork_why_token[0]))

/* The registry: the kinds in the order they registered. */
static WpeEndworkKind endwork_kinds[WPE_ENDWORK_KINDS_MAX];
static int endwork_registered;

/* The hooks: the box that shows the question, the voice that says a
   start-up failure where the editor says them, and the trace a row reads. */
static WpeEndworkBox endwork_box;
static WpeEndworkVoice endwork_voice;
static WpeEndworkTrace endwork_trace;

/* The folder the note is of, named once by the editor at its start. */
static char endwork_folder[WPE_PATH_SIZE];

/* A note that could not be written is said once per run, not once per end. */
static int endwork_unkept_told;

/** The pending kinds at one moment: which they are, how much each has, and
    each one's sentence in the form the screen shows.  Static, so a question
    costs neither stack nor an allocation at the end of a session. */
typedef struct {
 int n;
 int at[WPE_ENDWORK_KINDS_MAX];
 int counts[WPE_ENDWORK_KINDS_MAX];
 char lines[WPE_ENDWORK_KINDS_MAX][ENDWORK_SHOWN_MAX];
} EndworkSet;

static EndworkSet endwork_asked_set;
static EndworkSet endwork_now_set;
static const char *endwork_line_at[WPE_ENDWORK_KINDS_MAX];
static const char *endwork_id_at[WPE_ENDWORK_KINDS_MAX];

/** One path in its shown form, and one sentence's worth of a note's text
    being built or shown, kept static for the same reason. */
static char endwork_path_shown[ENDWORK_PATH_SHOWN_MAX];
static char endwork_rec_path[ENDWORK_PATH_SHOWN_MAX];
static char endwork_words_shown[ENDWORK_SHOWN_MAX];
static char endwork_show_line[ENDWORK_SHOWN_MAX + ENDWORK_PATH_SHOWN_MAX + 8];

/**
 * endwork_place - The folder the note is of.
 * Return: the folder, or NULL when it cannot be known.
 *
 * The folder the editor was started in, as it named it; with no name, the
 * folder the process is in when the owner first needs one, which is the same
 * folder unless an action of the editor left it changed (a build runs where
 * the code lives and changes back).
 */
static const char *endwork_place(void)
{
 if (endwork_folder[0])
  return(endwork_folder);
 if (!getcwd(endwork_folder, sizeof endwork_folder))
 {
  endwork_folder[0] = '\0';
  return(NULL);
 }
 return(endwork_folder);
}

/**
 * endwork_say - Say one line where the editor says its start-up failures.
 * @line: the line; nothing is said with no voice.
 */
static void endwork_say(const char *line)
{
 if (endwork_voice)
  endwork_voice(line);
}

/**
 * endwork_say_once - Say why a note was not kept, once per run.
 * @line: the line.
 */
static void endwork_say_once(const char *line)
{
 if (endwork_unkept_told)
  return;
 endwork_unkept_told = 1;
 endwork_say(line);
}

/**
 * endwork_trace_word - Trace a line made of a fixed start and one word.
 * @start: the fixed start; @word: what follows it.
 */
static void endwork_trace_word(const char *start, const char *word)
{
 char line[WPE_ENDWORK_LINE_MAX];

 if (!endwork_trace)
  return;
 WPE_FMT_SHOWN(line, "%s%s", start, word);
 endwork_trace(line);
}

/**
 * endwork_shown - One line in the form the screen shows, whole.
 * @text: the line; @out/@n: the storage, ENDWORK_SHOWN_MAX bytes hold any
 * sentence of WPE_ENDWORK_LINE_MAX cells.
 *
 * A name from outside the editor (a file, a command the assistant chose, a
 * program) never reaches the note or the box as it is: a control byte is ^X,
 * a byte that is no character is \xnn, a character that reorders or hides
 * text is \uNNNN.  So a name cannot forge a line of the note, push out the
 * lines that tell what is lost, or drive the terminal it is drawn on.
 */
static void endwork_shown(char *out, size_t n, const char *text)
{
 (void)wpe_fit_start(out, n, text, WPE_ENDWORK_LINE_MAX);
}

/**
 * endwork_path_fit - A path in its shown form, only when all of it fits.
 * @path: the path; @out/@n: the storage, ENDWORK_PATH_SHOWN_MAX bytes.
 * Return: 1 when @out holds the whole path, else 0 (nothing is cut here: a
 * folder whose name is cut cannot tell it from another).
 */
static int endwork_path_fit(const char *path, char *out, size_t n)
{
 WpeFit fit = wpe_fit_path(out, n, path, ENDWORK_PATH_CELLS, 0);

 return(!fit.cut);
}

/**
 * endwork_kind_line - One kind's sentence, in the form the screen shows.
 * @kind: the kind; @count: how much work it has; @out/@n: the storage.
 */
static void endwork_kind_line(const WpeEndworkKind *kind, int count,
                              char *out, size_t n)
{
 char line[WPE_ENDWORK_LINE_MAX];

 line[0] = '\0';
 kind->say(line, sizeof line, count);
 endwork_shown(out, n, line);
}

/* ---- the registry ---- */

/**
 * endwork_kind_complete - Does this kind hold everything its fate needs?
 * @kind: the kind to register.
 * Return: 1 when it may be registered, else 0.
 *
 * The static check (tests/check-session-end.sh, clause C10) refuses an
 * initializer that lacks one of these; this refuses the same kind reaching
 * the table another way, so a missing function is a said refusal and not a
 * jump through NULL at the end of a session.
 */
static int endwork_kind_complete(const WpeEndworkKind *kind)
{
 if (!kind || !kind->id || !kind->id[0] || !kind->count || !kind->say)
  return(0);
 if (kind->fate == WPE_ENDWORK_ENDED && (!kind->ended_by || !kind->ended_by[0]))
  return(0);
 if ((kind->fate == WPE_ENDWORK_SAVED || kind->fate == WPE_ENDWORK_CHOICE)
     && !kind->settle)
  return(0);
 if (kind->fate == WPE_ENDWORK_SAVED && kind->keep)
  return(0);                  /* its settle is its only write (11.1) */
 return(1);
}

/**
 * wpe_endwork_register - Add one kind of pending work.
 * @kind: the kind, copied; registered once, where its own owner sets up.
 * Return: 0, or -1 when the kind is incomplete or the table is full.
 *
 * What the user gains: every part of the editor that can be busy is named in
 * the one question, and a kind that could not be registered is said on the
 * terminal at the start instead of being silently missing at the end.
 */
int wpe_endwork_register(const WpeEndworkKind *kind)
{
 char line[WPE_ENDWORK_LINE_MAX];

 if (!endwork_kind_complete(kind))
 {
  WPE_FMT_SHOWN(line, "a kind of pending work was not registered: "
                "it lacks a name, a count, a sentence, or what its fate needs");
  endwork_say(line);
  return(-1);
 }
 if (endwork_registered >= WPE_ENDWORK_KINDS_MAX)
 {
  WPE_FMT_SHOWN(line, "a kind of pending work was not registered: "
                "the table holds %d", WPE_ENDWORK_KINDS_MAX);
  endwork_say(line);
  return(-1);
 }
 endwork_kinds[endwork_registered++] = *kind;
 return(0);
}

/**
 * endwork_pending_at - The kinds that have work now, in registration order.
 * @at: receives their indices; @counts: receives how much work each has;
 * @room: how many both hold.
 * Return: how many kinds are pending.
 *
 * A count only reads: it may be called from the loop at any time, so it
 * takes no lock, asks no question, starts nothing and reaps nothing.
 */
static int endwork_pending_at(int *at, int *counts, int room)
{
 int i, n = 0;

 for (i = 0; i < endwork_registered && n < room; i++)
 {
  counts[n] = endwork_kinds[i].count();
  if (counts[n] <= 0)
   continue;
  at[n] = i;
  n++;
 }
 return(n);
}

/**
 * wpe_endwork_pending - How many kinds have work pending.
 * Return: the number of items a question would be about; 0: nothing to ask.
 */
int wpe_endwork_pending(void)
{
 int at[WPE_ENDWORK_KINDS_MAX], counts[WPE_ENDWORK_KINDS_MAX];

 return(endwork_pending_at(at, counts, WPE_ENDWORK_KINDS_MAX));
}

/* ---- the one question ---- */

/**
 * endwork_set_read - Read what is pending now, with each kind's sentence.
 * @set: receives the kinds, their counts and their sentences.
 */
static void endwork_set_read(EndworkSet *set)
{
 int i;

 set->n = endwork_pending_at(set->at, set->counts, WPE_ENDWORK_KINDS_MAX);
 for (i = 0; i < set->n; i++)
  endwork_kind_line(&endwork_kinds[set->at[i]], set->counts[i],
                    set->lines[i], sizeof set->lines[i]);
}

/**
 * endwork_set_same - Is what is pending the same as what was asked about?
 * @a/@b: two readings.
 * Return: 1 when the same kinds have the same counts and the same sentences.
 *
 * The loop runs under the box, so a build can end, a reply arrive or the
 * assistant start a command while the user reads.  A set that changed in any
 * way (a kind came, went, grew, shrank, or names another file) is asked about
 * again with its new lines and nothing is done: the user answers what they
 * saw, never what they did not.
 */
static int endwork_set_same(const EndworkSet *a, const EndworkSet *b)
{
 int i;

 if (a->n != b->n)
  return(0);
 for (i = 0; i < a->n; i++)
 {
  if (a->at[i] != b->at[i] || a->counts[i] != b->counts[i])
   return(0);
  if (strcmp(a->lines[i], b->lines[i]) != 0)
   return(0);
 }
 return(1);
}

/**
 * endwork_default_answer - The button Enter takes for this set.
 * @saved: a SAVED kind is pending; @ended: an ENDED kind is pending.
 * Return: the answer, never one that loses work.
 *
 * Enter takes the button that loses nothing: saving loses nothing, so with
 * only work that can be saved Enter saves; stopping a turn, a build or a
 * debug session loses it, so there Enter is Cancel and quitting takes the
 * letter.  A CHOICE never moves it: its box is off by default and off loses
 * nothing.
 */
static WpeEndworkAnswer endwork_default_answer(int saved, int ended)
{
 if (ended)
  return(WPE_ENDWORK_ANSWER_STAY);
 if (saved)
  return(WPE_ENDWORK_ANSWER_SAVE);
 return(WPE_ENDWORK_ANSWER_DROP);
}

/**
 * endwork_form_of - Which box a set is asked in.
 * @set: the pending kinds.
 * Return: the box a single unsaved file has always had when that is all
 * there is, else the list.
 */
static WpeEndworkForm endwork_form_of(const EndworkSet *set)
{
 if (set->n == 1 && set->counts[0] == 1
     && strcmp(endwork_kinds[set->at[0]].id, WPE_ENDWORK_UNSAVED_ID) == 0)
  return(WPE_ENDWORK_ONE_FILE);
 return(WPE_ENDWORK_LIST);
}

/**
 * endwork_question_build - Make the question a set is asked in.
 * @set: the pending kinds; @choice: the check box's state; @q: receives it.
 */
static void endwork_question_build(const EndworkSet *set, int choice,
                                   WpeEndworkQuestion *q)
{
 int i, saved = 0, ended = 0;

 for (i = 0; i < set->n; i++)
 {
  const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

  endwork_line_at[i] = set->lines[i];
  endwork_id_at[i] = kind->id;
  if (kind->fate == WPE_ENDWORK_SAVED)
   saved = 1;
  else if (kind->fate == WPE_ENDWORK_ENDED)
   ended = 1;
 }
 q->form = endwork_form_of(set);
 q->title = ENDWORK_TITLE;
 q->ids = endwork_id_at;
 q->lines = endwork_line_at;
 q->count = set->n;
 q->save_shown = saved;
 q->default_answer = endwork_default_answer(saved, ended);
 q->choice = choice;
}

/**
 * endwork_trace_ask - Say in the trace which kinds the question is about.
 * @n: how many; the ids are the ones of the question.
 */
static void endwork_trace_ask(int n)
{
 char line[WPE_ENDWORK_LINE_MAX];
 WpeFmtText text;
 int i;

 if (!endwork_trace)
  return;
 wpe_fmt_begin_shown(&text, line, sizeof line);
 wpe_fmt_add(&text, "endwork ask kinds=");
 for (i = 0; i < n; i++)
 {
  if (i)
   wpe_fmt_add(&text, ",");
  wpe_fmt_add(&text, "%s", endwork_id_at[i]);
 }
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED)
  return;                     /* nothing to say that is whole */
 endwork_trace(line);
}

/**
 * endwork_answer_word - The word the trace says of a box's answer.
 * @answer: the box's.
 * Return: "stay", "save" or "drop".
 */
static const char *endwork_answer_word(WpeEndworkAnswer answer)
{
 if (answer == WPE_ENDWORK_ANSWER_STAY)
  return("stay");
 if (answer == WPE_ENDWORK_ANSWER_SAVE)
  return("save");
 return("drop");
}

/**
 * endwork_settle_arg - What a kind's settle is told.
 * @fate: SAVED or CHOICE; @answer: the box's; @choice: the check box's state.
 * Return: for a SAVED kind 1 to write and 0 to drop; for a CHOICE kind the
 * check box's state.
 */
static int endwork_settle_arg(WpeEndworkFate fate, WpeEndworkAnswer answer,
                              int choice)
{
 if (fate == WPE_ENDWORK_CHOICE)
  return(choice);
 return(answer == WPE_ENDWORK_ANSWER_SAVE);
}

/**
 * endwork_settle - Do what the answer said, kind by kind.
 * @set: the pending kinds as the user saw them (read again at GO, so a kind
 * that went to zero is not in it); @answer: the box's; @choice: the check
 * box's state.
 * Return: 0, or 1 when a kind refused (it has said why itself) and the quit
 * is off.
 *
 * In registration order: every SAVED kind with the answer, then every CHOICE
 * kind with the check box's state.
 */
static int endwork_settle(const EndworkSet *set, WpeEndworkAnswer answer,
                          int choice)
{
 static const WpeEndworkFate order[] = { WPE_ENDWORK_SAVED, WPE_ENDWORK_CHOICE };
 int k, i;

 for (k = 0; k < 2; k++)
 {
  for (i = 0; i < set->n; i++)
  {
   const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

   if (kind->fate != order[k] || !kind->settle)
    continue;
   if (kind->settle(endwork_settle_arg(order[k], answer, choice)) != 0)
    return(1);
  }
 }
 return(0);
}

/**
 * endwork_end_now - The editor may end: keep what survives and say so.
 * Return: WPE_ENDWORK_GO.
 */
static int endwork_end_now(void)
{
 wpe_endwork_keep_all();
 endwork_trace_word("endwork answer=", "go");
 return(WPE_ENDWORK_GO);
}

/**
 * wpe_endwork_ask - Ask the one question and settle the answer.
 * Return: WPE_ENDWORK_GO when the editor may end, WPE_ENDWORK_STAY when it
 * must not.
 *
 * What the user gains: one question that says what the end will do with
 * everything that is going on, and nothing ended, stopped, closed or written
 * before the answer.  With nothing pending there is no box at all and the
 * editor ends as it does today.  STAY leaves the editor exactly as it was:
 * a cancelled question, a save that failed and a missing box write nothing.
 * GO means every settle the answer calls for has run, then every keep.  If
 * what is pending changed in any way while the box was open, the box is shown
 * again and nothing is done.
 */
int wpe_endwork_ask(void)
{
 WpeEndworkQuestion question;
 WpeEndworkAnswer answer;
 int choice = 0;

 for (;;)
 {
  endwork_set_read(&endwork_asked_set);
  if (endwork_asked_set.n == 0)
   return(endwork_end_now());   /* nothing to ask: the editor ends */
  endwork_question_build(&endwork_asked_set, choice, &question);
  endwork_trace_ask(endwork_asked_set.n);
  if (!endwork_box)
  {
   /* No way to ask: nothing is ended and the editor stays. */
   endwork_say("the editor cannot ask what to do with the work that is "
               "pending: nothing was ended");
   endwork_trace_word("endwork answer=", "stay");
   return(WPE_ENDWORK_STAY);
  }
  answer = endwork_box(&question);
  choice = question.choice;
  endwork_trace_word("endwork answer=", endwork_answer_word(answer));
  if (answer == WPE_ENDWORK_ANSWER_STAY)
   return(WPE_ENDWORK_STAY);
  endwork_set_read(&endwork_now_set);
  if (!endwork_set_same(&endwork_asked_set, &endwork_now_set))
   continue;                  /* the set changed under the box: ask again */
  if (endwork_settle(&endwork_now_set, answer, choice) != 0)
   return(WPE_ENDWORK_STAY);
  endwork_trace_word("endwork settled", "");
  return(endwork_end_now());
 }
}

/**
 * wpe_endwork_keep_all - Put on disk what survives the editor.
 *
 * Every kind's keep, in registration order, with no question and no wait:
 * the conversation, the options when autosave is on.  Run by an answer that
 * ends the editor, by a quit with nothing pending, and by an end nobody was
 * asked about, and never by an answer that keeps the editor.  A keep that has
 * nothing new writes nothing, so calling it twice is harmless.
 */
void wpe_endwork_keep_all(void)
{
 int i;

 for (i = 0; i < endwork_registered; i++)
  if (endwork_kinds[i].keep)
   endwork_kinds[i].keep();
}

/* ---- the note of an end nobody was asked about ---- */

/**
 * wpe_endwork_note_leaf - The name of the note of @folder written by @pid.
 * @out/@n: receive it.
 * Return: 0, or -1 when @folder is empty or the name does not fit.
 *
 * The hash is the one that names a file below one of the editor's own
 * folders by the place it belongs to, so a note and a conversation of the
 * same folder are found by the same number.  The process number is in the
 * name, so two editors that end together in one folder (a logout) leave two
 * notes and the second does not replace the first.  A hash can collide: the
 * note also holds the folder's path, and only a note of this folder is shown.
 */
int wpe_endwork_note_leaf(const char *folder, long pid, char *out, size_t n)
{
 if (!folder || !folder[0] || !out || n == 0)
  return(-1);
 if (wpe_fmt_whole(out, n, "%lu-%ld%s", wpe_place_hash(folder), pid,
                   ENDWORK_NOTE_SUFFIX) != WPE_FMT_OK)
  return(-1);
 return(0);
}

/**
 * endwork_date - The date of a note, as the next start says it.
 * @out/@n: receive "YYYY-MM-DD HH:MM" of the time now, or a word that says
 * the date is not known when the system cannot make one.
 */
static void endwork_date(char *out, size_t n)
{
 time_t now = time(NULL);
 struct tm *ttm = localtime(&now);

 if (ttm != NULL
     && wpe_fmt_whole(out, n, "%4.4u-%2.2u-%2.2u %2.2u:%2.2u",
                      ttm->tm_year + 1900, ttm->tm_mon + 1, ttm->tm_mday,
                      ttm->tm_hour, ttm->tm_min) == WPE_FMT_OK)
  return;
 wpe_fmt_shown(out, n, "%s", ENDWORK_DATE_UNKNOWN);
}

/**
 * endwork_note_add - Add one record to the note's text, whole or not at all.
 * @text/@n: the text and its room; @used: the bytes in it; @key: the
 * record's key; @value: what follows the key; @more: the bytes of a second
 * record that must fit with it (0 for none).
 * Return: the bytes in the text, unchanged when the record does not fit.
 *
 * A note is at most WPE_ENDWORK_NOTE_MAX bytes, and one that ends in the
 * middle of a record is one the next start cannot read: a record that does
 * not fit whole is left out, so what is written always parses.
 */
static size_t endwork_note_add(char *text, size_t n, size_t used,
                               const char *key, const char *value, size_t more)
{
 size_t klen = strlen(key), vlen = strlen(value);

 if (used + klen + vlen + 1 + more + 1 > n)
  return(used);
 memcpy(text + used, key, klen);
 used += klen;
 memcpy(text + used, value, vlen);
 used += vlen;
 text[used++] = '\n';
 text[used] = '\0';
 return(used);
}

/**
 * endwork_note_add_rec - Add one record of a kind, and its file, as a pair.
 * @text/@n/@used: as endwork_note_add; @rec: the record.
 * Return: the bytes in the text, unchanged when the pair does not fit.
 *
 * The words are cut and marked where they pass the room of a line, so what is
 * written always parses.  A path that does not fit whole in its shown form is
 * left out and the words stay: a path cut short names the wrong file.
 */
static size_t endwork_note_add_rec(char *text, size_t n, size_t used,
                                   const WpeEndworkNoteRec *rec)
{
 size_t room_for_path = 0, after;

 endwork_shown(endwork_words_shown, sizeof endwork_words_shown, rec->words);
 if (rec->path[0] && endwork_path_fit(rec->path, endwork_rec_path,
                                      sizeof endwork_rec_path))
  room_for_path = strlen(ENDWORK_KEY_PATH) + strlen(endwork_rec_path) + 1;
 else
  endwork_rec_path[0] = '\0';
 after = endwork_note_add(text, n, used, ENDWORK_KEY_REC,
                          endwork_words_shown, room_for_path);
 if (after == used || !endwork_rec_path[0])
  return(after);
 return(endwork_note_add(text, n, after, ENDWORK_KEY_PATH, endwork_rec_path, 0));
}

/**
 * endwork_note_add_kind - Add a pending kind and its records to the note.
 * @text/@n/@used: as endwork_note_add; @kind: the kind; @count: its count.
 * Return: the bytes in the text, unchanged when the kind's line does not fit.
 */
static size_t endwork_note_add_kind(char *text, size_t n, size_t used,
                                    const WpeEndworkKind *kind, int count)
{
 static WpeEndworkNoteRec rec;
 char line[ENDWORK_ID_MAX + 16];
 size_t after, next;
 int i;

 if (WPE_FMT_WHOLE(line, "%s %d", kind->id, count) != WPE_FMT_OK)
  return(used);
 after = endwork_note_add(text, n, used, ENDWORK_KEY_KIND, line, 0);
 if (after == used || kind->note == NULL)
  return(after);
 for (i = 0; i < WPE_ENDWORK_RECS_MAX; i++)
 {
  memset(&rec, 0, sizeof rec);
  if (!kind->note(i, &rec))
   break;
  next = endwork_note_add_rec(text, n, after, &rec);
  if (next == after)
   break;                     /* the note is full: what fits is written */
  after = next;
 }
 return(after);
}

/**
 * endwork_note_head - Add the magic, the date, the reason and the folder.
 * @text/@n: the text and its room; @why: the reason's index; @place: the
 * folder.
 * Return: the bytes in the text, or 0 when the folder's name is too long for
 * a note (said through the voice).
 */
static size_t endwork_note_head(char *text, size_t n, int why, const char *place)
{
 char date[ENDWORK_DATE_MAX];
 size_t used;

 if (!endwork_path_fit(place, endwork_path_shown, sizeof endwork_path_shown))
 {
  endwork_say_once(ENDWORK_SAYS_NO_FOLDER);
  return(0);
 }
 endwork_date(date, sizeof date);
 text[0] = '\0';
 used = endwork_note_add(text, n, 0, ENDWORK_NOTE_MAGIC, "", 0);
 used = endwork_note_add(text, n, used, ENDWORK_KEY_DATE, date, 0);
 used = endwork_note_add(text, n, used, ENDWORK_KEY_WHY, endwork_why_token[why], 0);
 return(endwork_note_add(text, n, used, ENDWORK_KEY_FOLDER, endwork_path_shown, 0));
}

/**
 * wpe_endwork_note_write - Write the note of an end nobody was asked about.
 * @why: one of the WPE_ENDWORK_WHY_ values; WPE_ENDWORK_WHY_ASKED writes
 * none, because that end was asked about and answered.
 *
 * What the user gains: after a "kill", a logout, a closed terminal window, a
 * lost display or an error exit, the next start in the same folder says what
 * was pending and what became of it, instead of leaving the user to guess
 * why a build stopped or a conversation is short.  With nothing pending no
 * note is written, so a clean end leaves nothing behind.  A note that cannot
 * be written is said through the voice.
 */
void wpe_endwork_note_write(int why)
{
 static char text[WPE_ENDWORK_NOTE_MAX + 1];
 char line[WPE_WRITE_SENTENCE_MAX], leaf[WPE_NAME_SIZE];
 EndworkSet *set = &endwork_now_set;
 const char *place;
 size_t used, grown;
 WpeWriteOutcome o;
 int i, kinds = 0;

 if (why == WPE_ENDWORK_WHY_ASKED)
  return;
 endwork_set_read(set);
 if (set->n == 0)
  return;                     /* a clean end leaves nothing behind */
 place = endwork_place();
 if (!place)
  return;
 if (why < 0 || why >= ENDWORK_WHYS)
  why = ENDWORK_WHYS - 1;
 used = endwork_note_head(text, sizeof text, why, place);
 if (used == 0)
  return;
 for (i = 0; i < set->n; i++)
 {
  grown = endwork_note_add_kind(text, sizeof text, used,
                                &endwork_kinds[set->at[i]], set->counts[i]);
  if (grown == used)
   break;                     /* the note is full: what fits is written */
  used = grown;
  kinds++;
 }
 if (!kinds || wpe_endwork_note_leaf(place, (long)getpid(), leaf, sizeof leaf) != 0)
  return;
 if (wpe_write_own_bytes(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf, text, used, &o) != 0)
 {
  if (wpe_write_sentence(line, sizeof line, &o,
                         WPE_WRITE_THEN_NOTHING_MORE) != 0)
   WPE_FMT_SHOWN(line, "the note of this end was not kept");
  endwork_say_once(line);
  return;
 }
 endwork_trace_word("endwork note written why=", endwork_why_token[why]);
}

/* ---- reading a note at the next start ---- */

/* The reader's own answers, so a note of another folder is told from one
   that is not a note. */
#define ENDWORK_PARSED 0
#define ENDWORK_PARSE_OTHER 1
#define ENDWORK_PARSE_BAD (-1)

/** One record of a note, as the parser read it: where its words and its
    path are in the text. */
typedef struct {
 const char *words;
 size_t words_len;
 const char *path;
 size_t path_len;
} EndworkRec;

/** One note, as the parser read it. */
typedef struct {
 char date[ENDWORK_DATE_MAX];
 int why;
 int kinds;
 int kind_recs[WPE_ENDWORK_KINDS_MAX];
 int recs;
 EndworkRec rec[ENDWORK_RECS_ALL];
} EndworkNote;

static EndworkNote endwork_parsed_note;

/**
 * endwork_record_value - The value of one record of a note.
 * @at/@len: the record; @key: the key it must start with; @value/@value_len:
 * receive what follows the key.
 * Return: 1 when the record is of that key, else 0.
 */
static int endwork_record_value(const char *at, size_t len, const char *key,
                                const char **value, size_t *value_len)
{
 size_t key_len = strlen(key);

 if (len < key_len || strncmp(at, key, key_len) != 0)
  return(0);
 *value = at + key_len;
 *value_len = len - key_len;
 return(1);
}

/**
 * endwork_parse_kind - Read a kind record: "<id> <count>" and nothing more.
 * @value/@len: what follows the key; @note: the note being read.
 * Return: 1 when it is whole, else 0.
 */
static int endwork_parse_kind(const char *value, size_t len, EndworkNote *note)
{
 const char *space = memchr(value, ' ', len);
 size_t id_len, i;

 if (note->kinds >= WPE_ENDWORK_KINDS_MAX || !space)
  return(0);
 id_len = (size_t)(space - value);
 if (id_len == 0 || id_len >= ENDWORK_ID_MAX)
  return(0);                           /* no id, or too long a one */
 if (id_len + 2 > len)
  return(0);                           /* no count */
 for (i = id_len + 1; i < len; i++)
  if (value[i] < '0' || value[i] > '9')
   return(0);                          /* a count with junk after it */
 note->kind_recs[note->kinds++] = 0;
 return(1);
}

/**
 * endwork_parse_rec - Read a record of the last kind: its words.
 * @value/@len: what follows the key; @note: the note being read.
 * Return: 1 when it is whole, else 0.
 */
static int endwork_parse_rec(const char *value, size_t len, EndworkNote *note)
{
 EndworkRec *rec;
 int k = note->kinds - 1;

 if (k < 0 || len == 0 || note->kind_recs[k] >= WPE_ENDWORK_RECS_MAX
     || note->recs >= ENDWORK_RECS_ALL)
  return(0);
 rec = &note->rec[note->recs++];
 rec->words = value;
 rec->words_len = len;
 rec->path = NULL;
 rec->path_len = 0;
 note->kind_recs[k]++;
 return(1);
}

/**
 * endwork_parse_path - Read the file of the last record.
 * @value/@len: what follows the key; @note: the note being read.
 * Return: 1 when it is whole, else 0.
 */
static int endwork_parse_path(const char *value, size_t len, EndworkNote *note)
{
 EndworkRec *rec;

 if (note->recs == 0 || len == 0)
  return(0);
 rec = &note->rec[note->recs - 1];
 if (rec->path)
  return(0);                           /* one file per record */
 rec->path = value;
 rec->path_len = len;
 return(1);
}

/**
 * endwork_parse_head - Read the date, the reason or the folder record.
 * @at/@len: the record; @want: the folder the note must be of; @note: the
 * note being read; @seen: counts of the records met (date, why, folder).
 * Return: ENDWORK_PARSED when it was one of the three and whole, ENDWORK_PARSE_OTHER
 * for another folder's note, ENDWORK_PARSE_BAD for a bad one, and 2 when the
 * record is none of the three.
 */
#define ENDWORK_NOT_HEAD 2
static int endwork_parse_head(const char *at, size_t len, const char *want,
                              EndworkNote *note, int *seen)
{
 const char *value;
 size_t value_len;
 int i, found = -1;

 if (endwork_record_value(at, len, ENDWORK_KEY_DATE, &value, &value_len))
 {
  if (seen[0]++ || value_len == 0 || value_len >= sizeof note->date)
   return(ENDWORK_PARSE_BAD);
  memcpy(note->date, value, value_len);
  note->date[value_len] = '\0';
  return(ENDWORK_PARSED);
 }
 if (endwork_record_value(at, len, ENDWORK_KEY_WHY, &value, &value_len))
 {
  for (i = 1; i < ENDWORK_WHYS; i++)   /* 0 is "asked": no note holds it */
   if (strlen(endwork_why_token[i]) == value_len
       && !strncmp(value, endwork_why_token[i], value_len))
    found = i;
  if (seen[1]++ || found < 0)
   return(ENDWORK_PARSE_BAD);
  note->why = found;
  return(ENDWORK_PARSED);
 }
 if (endwork_record_value(at, len, ENDWORK_KEY_FOLDER, &value, &value_len))
 {
  if (seen[2]++)
   return(ENDWORK_PARSE_BAD);
  if (strlen(want) != value_len || strncmp(value, want, value_len) != 0)
   return(ENDWORK_PARSE_OTHER);        /* another folder's note: left alone */
  return(ENDWORK_PARSED);
 }
 return(ENDWORK_NOT_HEAD);
}

/**
 * endwork_parse_record - Read one record of a note after its first line.
 * @at/@len: the record; @want: the folder the note must be of; @note/@seen:
 * as endwork_parse_head.
 * Return: ENDWORK_PARSED, ENDWORK_PARSE_OTHER or ENDWORK_PARSE_BAD.
 */
static int endwork_parse_record(const char *at, size_t len, const char *want,
                                EndworkNote *note, int *seen)
{
 const char *value;
 size_t value_len;
 int head = endwork_parse_head(at, len, want, note, seen);
 int whole = 0;

 if (head != ENDWORK_NOT_HEAD)
  return(head);
 if (endwork_record_value(at, len, ENDWORK_KEY_KIND, &value, &value_len))
  whole = endwork_parse_kind(value, value_len, note);
 else if (endwork_record_value(at, len, ENDWORK_KEY_REC, &value, &value_len))
  whole = endwork_parse_rec(value, value_len, note);
 else if (endwork_record_value(at, len, ENDWORK_KEY_PATH, &value, &value_len))
  whole = endwork_parse_path(value, value_len, note);
 return(whole ? ENDWORK_PARSED : ENDWORK_PARSE_BAD);
}

/**
 * endwork_note_parse - Read a note's records.
 * @text: the note's text; @want: the folder it must be of, in shown form;
 * @note: receives the records (they point into @text).
 * Return: ENDWORK_PARSED, ENDWORK_PARSE_OTHER for a note of another folder,
 * or ENDWORK_PARSE_BAD for a text that is not a note of ours.
 *
 * Every line must be the magic or one of the six records, the date, the
 * reason and the folder must be there once and the folder be this folder's,
 * a kind record must name an id and a count and nothing after it, and a
 * record or a path must follow the kind or record it belongs to.  A line a
 * name forged cannot appear: the writer put every name in its shown form,
 * where a control byte is spelled.
 */
static int endwork_note_parse(const char *text, const char *want, EndworkNote *note)
{
 const char *at = text;
 int seen[3] = { 0, 0, 0 }, result;

 memset(note, 0, sizeof *note);
 note->why = -1;
 if (strncmp(at, ENDWORK_NOTE_MAGIC "\n", strlen(ENDWORK_NOTE_MAGIC) + 1) != 0)
  return(ENDWORK_PARSE_BAD);
 at += strlen(ENDWORK_NOTE_MAGIC) + 1;
 while (*at)
 {
  const char *end = strchr(at, '\n');
  size_t len = end ? (size_t)(end - at) : strlen(at);

  if (len == 0)
   return(ENDWORK_PARSE_BAD);          /* a record is never blank */
  result = endwork_parse_record(at, len, want, note, seen);
  if (result != ENDWORK_PARSED)
   return(result);
  if (!end)
   break;
  at = end + 1;
 }
 if (!seen[0] || !seen[1] || !seen[2] || note->kinds == 0)
  return(ENDWORK_PARSE_BAD);
 return(ENDWORK_PARSED);
}

/**
 * endwork_show_add - Add one line to the lines the next start shows.
 * @out/@n: the storage; @used: the bytes in it; @line: the line.
 * Return: the bytes in it, unchanged when the line does not fit whole.
 */
static size_t endwork_show_add(char *out, size_t n, size_t used, const char *line)
{
 size_t len = strlen(line);

 if (used + len + 2 > n)
  return(used);
 memcpy(out + used, line, len);
 used += len;
 out[used++] = '\n';
 out[used] = '\0';
 return(used);
}

/**
 * endwork_note_lines - Add the lines the next start shows for one note.
 * @note: the parsed note; @out/@n/@used: the storage and what is in it.
 * Return: the bytes in it.
 *
 * The first line says when and why the session ended; each record follows
 * with its words, and the file it is about in brackets.
 */
static size_t endwork_note_lines(const EndworkNote *note, char *out, size_t n,
                                 size_t used)
{
 int i;

 WPE_FMT_SHOWN(endwork_show_line, "The last session in this folder was ended "
               "from outside (%s, %s).", note->date,
               wpe_endwork_why_words(note->why));
 used = endwork_show_add(out, n, used, endwork_show_line);
 for (i = 0; i < note->recs; i++)
 {
  const EndworkRec *rec = &note->rec[i];

  if (rec->path)
   WPE_FMT_SHOWN(endwork_show_line, "%.*s (%.*s)", (int)rec->words_len,
                 rec->words, (int)rec->path_len, rec->path);
  else
   WPE_FMT_SHOWN(endwork_show_line, "%.*s", (int)rec->words_len, rec->words);
  used = endwork_show_add(out, n, used, endwork_show_line);
 }
 return(used);
}

/**
 * endwork_note_is_ours - Is what was looked at the editor's own note file?
 * @look: the judgement of the read owner.
 * Return: 1 for a regular file of this user at 0600, else 0.
 */
static int endwork_note_is_ours(const WpeReadOutcome *look)
{
 return(S_ISREG(look->mode) && look->uid == geteuid()
        && (look->mode & 0777) == 0600);
}

/**
 * endwork_note_said - Add one sentence to what the next start says.
 * @out/@n/@used: the storage and what is in it; @says: the sentence.
 * Return: the bytes in it.
 */
static size_t endwork_note_said(char *out, size_t n, size_t used, const char *says)
{
 return(endwork_show_add(out, n, used, says));
}

/**
 * endwork_note_refused - A file at a note's name that is not ours: say so, leave it.
 * @out/@n/@used: what the next start says so far, which this adds to.
 * Return: WPE_ENDWORK_NOTE_REFUSED.
 */
static int endwork_note_refused(char *out, size_t n, size_t *used)
{
 *used = endwork_note_said(out, n, *used, ENDWORK_SAYS_REFUSED);
 if (endwork_trace)
  endwork_trace("endwork note refused");
 return(WPE_ENDWORK_NOTE_REFUSED);
}

/**
 * endwork_note_unreadable - Our own file that holds no note: say so, remove it.
 * @leaf: its name.
 * Return: WPE_ENDWORK_NOTE_UNREADABLE.
 */
static int endwork_note_unreadable(const char *leaf)
{
 wpe_write_own_remove(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf);
 if (endwork_trace)
  endwork_trace("endwork note unreadable");
 return(WPE_ENDWORK_NOTE_UNREADABLE);
}

/**
 * endwork_take_one - Read, judge and remove one note file of this folder.
 * @dir: the notes' folder; @leaf: the file; @want: this folder in shown
 * form; @out/@n/@used: what the next start says so far, which this adds to.
 * Return: one of the WPE_ENDWORK_NOTE_ values.
 */
static int endwork_take_one(const char *dir, const char *leaf, const char *want,
                            char *out, size_t n, size_t *used)
{
 char path[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED("the note of the last session",
                                              WPE_ENDWORK_NOTE_MAX);
 WpeReadOutcome look;
 char *body;
 size_t len;
 int parsed;

 if (wpe_path_join(path, sizeof path, dir, leaf) != 0)
  return(WPE_ENDWORK_NOTE_NONE);
 if (wpe_read_name_ok(path, &ask, &look) != 0)
 {
  if (look.why == WPE_READ_REFUSED_BY_SYSTEM && look.err == ENOENT)
   return(WPE_ENDWORK_NOTE_NONE);
  if (look.why == WPE_READ_TOO_LARGE && endwork_note_is_ours(&look))
  {
   *used = endwork_note_said(out, n, *used, ENDWORK_SAYS_TOO_BIG);
   return(endwork_note_unreadable(leaf));
  }
  return(endwork_note_refused(out, n, used));
 }
 if (!endwork_note_is_ours(&look))
  return(endwork_note_refused(out, n, used));
 body = wpe_read_text(path, &ask, &len, &look);
 if (body == NULL || !endwork_note_is_ours(&look))
 {
  free(body);                          /* unread, or the name changed hands */
  *used = endwork_note_said(out, n, *used, ENDWORK_SAYS_UNREAD);
  return(endwork_note_unreadable(leaf));
 }
 parsed = endwork_note_parse(body, want, &endwork_parsed_note);
 if (parsed == ENDWORK_PARSE_OTHER)
 {
  free(body);
  return(WPE_ENDWORK_NOTE_NONE);       /* another folder's note: left alone */
 }
 if (parsed != ENDWORK_PARSED)
 {
  free(body);
  *used = endwork_note_said(out, n, *used, ENDWORK_SAYS_UNREAD);
  return(endwork_note_unreadable(leaf));
 }
 *used = endwork_note_lines(&endwork_parsed_note, out, n, *used);
 free(body);
 wpe_write_own_remove(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf);
 if (endwork_trace)
  endwork_trace("endwork note shown");
 return(WPE_ENDWORK_NOTE_SHOWN);
}

/**
 * endwork_note_names - The names of the note files of this folder.
 * @dir: the notes' folder; @prefix: "<hash>-"; @names: receives them, sorted;
 * @room: how many it holds.
 * Return: how many.  Folders that cannot be listed have none.
 */
static int endwork_note_names(const char *dir, const char *prefix,
                              char names[][WPE_NAME_SIZE], int room)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("the folder of the notes");
 WpeReadOutcome look;
 DIR *d = wpe_read_folder(dir, &ask, &look);
 struct dirent *e;
 size_t plen = strlen(prefix), slen = strlen(ENDWORK_NOTE_SUFFIX), len;
 int n = 0, i, k;

 if (d == NULL)
  return(0);
 while ((e = readdir(d)) != NULL && n < room)
 {
  len = strlen(e->d_name);
  if (len <= plen + slen || strncmp(e->d_name, prefix, plen) != 0
      || strcmp(e->d_name + len - slen, ENDWORK_NOTE_SUFFIX) != 0)
   continue;
  if (len >= WPE_NAME_SIZE)
   continue;
  memcpy(names[n++], e->d_name, len + 1);
 }
 closedir(d);
 for (i = 1; i < n; i++)                /* a few names: an insertion sort */
 {
  char held[WPE_NAME_SIZE];

  memcpy(held, names[i], sizeof held);
  for (k = i - 1; k >= 0 && strcmp(names[k], held) > 0; k--)
   memcpy(names[k + 1], names[k], sizeof held);
  memcpy(names[k + 1], held, sizeof held);
 }
 return(n);
}

/**
 * endwork_take_result - The one answer for the notes of a folder.
 * @shown/@unreadable/@refused: how many of each kind were met.
 * Return: SHOWN when any was shown, else UNREADABLE, else REFUSED, else NONE.
 */
static int endwork_take_result(int shown, int unreadable, int refused)
{
 if (shown)
  return(WPE_ENDWORK_NOTE_SHOWN);
 if (unreadable)
  return(WPE_ENDWORK_NOTE_UNREADABLE);
 if (refused)
  return(WPE_ENDWORK_NOTE_REFUSED);
 return(WPE_ENDWORK_NOTE_NONE);
}

/**
 * wpe_endwork_note_take - Read, judge and remove the notes of this folder.
 * @out/@n: receive the lines to show, or the lines that say why not.
 * Return: one of the WPE_ENDWORK_NOTE_ values.
 *
 * What the user gains: the next start in the folder says once what each last
 * session left pending, however many editors ended there together, and a file
 * that is not the editor's own note is neither shown nor removed, so nothing
 * at that name is read as a note or deleted behind the user's back.
 */
int wpe_endwork_note_take(char *out, size_t n)
{
 static char names[ENDWORK_NOTES_MAX][WPE_NAME_SIZE];
 char prefix[WPE_NAME_SIZE];
 const char *place = endwork_place();
 WpeOwnDir dir;
 WpeWriteOutcome o;
 size_t used = 0;
 int count, i, counted[4] = { 0, 0, 0, 0 };

 if (n)
  out[0] = '\0';
 if (!place || n == 0)
  return(WPE_ENDWORK_NOTE_NONE);
 if (wpe_own_dir(WPE_OWN_STATE, ENDWORK_NOTE_DIR, WPE_OWN_LOOK, &dir, &o) != 0)
  return(WPE_ENDWORK_NOTE_NONE);       /* no notes: nothing was ever kept */
 if (!endwork_path_fit(place, endwork_path_shown, sizeof endwork_path_shown)
     || WPE_FMT_WHOLE(prefix, "%lu-", wpe_place_hash(place)) != WPE_FMT_OK)
  return(WPE_ENDWORK_NOTE_NONE);
 count = endwork_note_names(dir.path, prefix, names, ENDWORK_NOTES_MAX);
 for (i = 0; i < count; i++)
  counted[endwork_take_one(dir.path, names[i], endwork_path_shown, out, n,
                           &used)]++;
 return(endwork_take_result(counted[WPE_ENDWORK_NOTE_SHOWN],
                            counted[WPE_ENDWORK_NOTE_UNREADABLE],
                            counted[WPE_ENDWORK_NOTE_REFUSED]));
}

/**
 * wpe_endwork_why_words - The words of one reason, as the user reads them.
 * @why: a WPE_ENDWORK_WHY_ value.
 * Return: the words, never NULL; a value nothing names reads as an error.
 */
const char *wpe_endwork_why_words(int why)
{
 if (why < 0 || why >= ENDWORK_WHYS)
  return(endwork_why_says[ENDWORK_WHYS - 1]);
 return(endwork_why_says[why]);
}

/* ---- the hooks and the folder ---- */

/**
 * wpe_endwork_box_set - Tell the owner what shows the one question.
 * @box: shows the question and returns the answer; NULL takes it back.
 */
void wpe_endwork_box_set(WpeEndworkBox box)
{
 endwork_box = box;
}

/**
 * wpe_endwork_voice_set - Tell the owner where a start-up failure is said.
 * @voice: says one line; NULL takes it back.
 */
void wpe_endwork_voice_set(WpeEndworkVoice voice)
{
 endwork_voice = voice;
}

/**
 * wpe_endwork_trace_set - Tell the owner where its lines are traced.
 * @trace: takes one finished line; NULL takes it back.
 */
void wpe_endwork_trace_set(WpeEndworkTrace trace)
{
 endwork_trace = trace;
}

/**
 * wpe_endwork_folder_set - Name the folder the note is of.
 * @path: the folder the editor was started in; NULL or "" takes the name
 * back, so the owner asks the process for its folder when it needs one.
 */
void wpe_endwork_folder_set(const char *path)
{
 if (!path || !path[0])
 {
  endwork_folder[0] = '\0';
  return;
 }
 if (wpe_path_copy(endwork_folder, sizeof endwork_folder, path) != 0)
  endwork_folder[0] = '\0';   /* a folder too long: ask the process for one */
}

/**
 * wpe_endwork_test_forget - Forget everything the owner holds.
 *
 * For the unit test only: a row must find the registry, the hooks, the folder
 * and the note's "said once" as a start of the editor finds them.
 */
void wpe_endwork_test_forget(void)
{
 memset(endwork_kinds, 0, sizeof endwork_kinds);
 endwork_registered = 0;
 endwork_box = NULL;
 endwork_voice = NULL;
 endwork_trace = NULL;
 endwork_folder[0] = '\0';
 endwork_unkept_told = 0;
}
