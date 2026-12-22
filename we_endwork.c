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
   window, a lost display, an error exit) leaves one small note that the
   next start in the same folder shows once, so work that was stopped is
   named instead of silently gone.

   How: the registry is a table of at most WPE_ENDWORK_KINDS_MAX kinds, in
   the order they registered, which is the order of the lines of the
   question.  The question is built here and shown by a hook (the box), as
   the window owner's hooks are, so this file links without the editor.  The
   note is written below the state folder by the write owner
   (wpe_write_own_bytes: the folder judged on descriptors, the file made
   with O_EXCL and O_NOFOLLOW at 0600, an old note of ours replaced whole,
   anything else at the name left alone and said) and read back with a
   no-follow open of a file judged to be a regular one of this user at
   0600, so a file planted at the name is neither shown nor removed.  Every
   line that holds a name from outside the editor goes through the fit
   owner, so a name cannot forge a line of the note or drive a terminal. */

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
   ending: <hash of the folder's path>.txt. */
#define ENDWORK_NOTE_DIR "end-notes"
#define ENDWORK_NOTE_SUFFIX ".txt"

/* The line that says what a note is, and the keys of its records.  A note
   that does not hold them is not one of ours: it is removed and reported. */
#define ENDWORK_NOTE_MAGIC "xwpe end note 1"
#define ENDWORK_KEY_DATE "date "
#define ENDWORK_KEY_WHY "why "
#define ENDWORK_KEY_FOLDER "folder "
#define ENDWORK_KEY_KIND "kind "

/* The room for the date of a note ("2026-12-22 14:03"). */
#define ENDWORK_DATE_MAX 32

/* The room for the shown form of one kind's sentence. */
#define ENDWORK_SHOWN_MAX WPE_FIT_SIZE(WPE_ENDWORK_LINE_MAX)

/* The room for an id in a note's record: an id is a word of the editor's
   own, and a longer one is not a note of ours. */
#define ENDWORK_ID_MAX 64

/* The title of the one question. */
#define ENDWORK_TITLE "Quit xwpe?"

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

/* The question's lines and the ids they came from: static, so a question
   costs neither stack nor an allocation at the end of a session. */
static char endwork_lines[WPE_ENDWORK_KINDS_MAX][ENDWORK_SHOWN_MAX];
static const char *endwork_line_at[WPE_ENDWORK_KINDS_MAX];
static const char *endwork_id_at[WPE_ENDWORK_KINDS_MAX];

/* A note that could not be written is said once per run, not once per end. */
static int endwork_unkept_told;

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
 * endwork_shown - One line in the form the screen shows, whole.
 * @text: the line; @out/@n: the storage, ENDWORK_SHOWN_MAX bytes hold any
 * sentence of WPE_ENDWORK_LINE_MAX bytes.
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
  counts[n] = endwork_kinds[i].count ? endwork_kinds[i].count() : 0;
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

/**
 * endwork_grew - Did the set of pending work grow while the box was open?
 * @at/@counts/@n: the kinds the question was built from and their counts.
 * Return: 1 when a kind that had no line has work now, or a count grew.
 *
 * The loop runs under the box, so a build can end, a reply arrive or the
 * assistant start a command while the user reads.  A grown set is asked
 * again with its new lines and nothing is done; a kind that went to zero is
 * simply not settled.
 */
static int endwork_grew(const int *at, const int *counts, int n)
{
 int at_now[WPE_ENDWORK_KINDS_MAX], counts_now[WPE_ENDWORK_KINDS_MAX];
 int i, k, now = endwork_pending_at(at_now, counts_now, WPE_ENDWORK_KINDS_MAX);

 for (i = 0; i < now; i++)
 {
  for (k = 0; k < n; k++)
   if (at[k] == at_now[i])
    break;
  if (k == n)
   return(1);                 /* a kind that had no line has work now */
  if (counts_now[i] > counts[k])
   return(1);                 /* the same kind, more of it */
 }
 return(0);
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
 return(saved ? WPE_ENDWORK_ANSWER_SAVE : WPE_ENDWORK_ANSWER_DROP);
}

/**
 * endwork_trace_ids - Say in the trace which kinds the question was about.
 * @n: how many; the ids are the ones of the question.
 */
static void endwork_trace_ids(int n)
{
 char line[WPE_ENDWORK_LINE_MAX];
 WpeFmtText text;
 int i;

 if (!endwork_trace)
  return;
 wpe_fmt_begin_shown(&text, line, sizeof line);
 wpe_fmt_add(&text, "endwork pending=");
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
 * endwork_trace_answer - Say in the trace what the question answered.
 * @answer: the box's; @word: "go" for an answer that ends the editor.
 */
static void endwork_trace_answer(const char *word)
{
 char line[WPE_ENDWORK_LINE_MAX];

 if (!endwork_trace)
  return;
 WPE_FMT_SHOWN(line, "endwork answer=%s", word);
 endwork_trace(line);
}

/**
 * wpe_endwork_ask - Ask the one question and settle the answer.
 * Return: WPE_ENDWORK_GO when the editor may end, WPE_ENDWORK_STAY when it
 * must not.
 *
 * What the user gains: one question that says what the end will do with
 * everything that is going on, and nothing ended, stopped or closed before
 * the answer.  With nothing pending there is no box at all and the editor
 * ends as it does today.  GO means every settle and keep the answer calls
 * for has run; STAY means the editor is exactly as it was, apart from the
 * keeps, which only put on disk what the next start finds again.
 */
int wpe_endwork_ask(void)
{
 int at[WPE_ENDWORK_KINDS_MAX], counts[WPE_ENDWORK_KINDS_MAX];
 int n, i, k, saved, ended, answer, items;
 WpeEndworkQuestion question;

 for (;;)
 {
  n = endwork_pending_at(at, counts, WPE_ENDWORK_KINDS_MAX);
  if (n == 0)
   return(WPE_ENDWORK_GO);    /* nothing to ask: the editor ends */
  saved = ended = 0;
  for (i = 0; i < n; i++)
  {
   const WpeEndworkKind *kind = &endwork_kinds[at[i]];

   endwork_kind_line(kind, counts[i], endwork_lines[i], sizeof endwork_lines[i]);
   endwork_line_at[i] = endwork_lines[i];
   endwork_id_at[i] = kind->id;
   if (kind->fate == WPE_ENDWORK_SAVED)
    saved = 1;
   else if (kind->fate == WPE_ENDWORK_ENDED)
    ended = 1;
  }
  items = 0;
  for (i = 0; i < n; i++)
   items += counts[i];
  question.form = (items == 1 && n == 1
                   && strcmp(endwork_id_at[0], WPE_ENDWORK_UNSAVED_ID) == 0)
                  ? WPE_ENDWORK_ONE_FILE : WPE_ENDWORK_LIST;
  question.title = ENDWORK_TITLE;
  question.ids = endwork_id_at;
  question.lines = endwork_line_at;
  question.count = n;
  question.save_shown = saved;
  question.default_answer = endwork_default_answer(saved, ended);
  question.choice = 0;        /* the check box is off until the user ticks it */
  endwork_trace_ids(n);
  if (!endwork_box)
  {
   /* No way to ask: nothing is ended and the editor stays, as a refusal of
      the box it would have shown. */
   endwork_say("the editor cannot ask what to do with the work that is "
               "pending: nothing was ended");
   endwork_trace_answer("stay");
   wpe_endwork_keep_all();
   return(WPE_ENDWORK_STAY);
  }
  answer = endwork_box(&question);
  if (answer == WPE_ENDWORK_ANSWER_STAY)
  {
   endwork_trace_answer("stay");
   wpe_endwork_keep_all();
   return(WPE_ENDWORK_STAY);
  }
  endwork_trace_answer(answer == WPE_ENDWORK_ANSWER_SAVE ? "save" : "drop");
  if (endwork_grew(at, counts, n))
   continue;                /* the set changed under the box: ask again */
  /* Settle in registration order: every SAVED kind with the answer, then
     every CHOICE kind with the check box's state.  The first kind that
     answers nonzero has said why itself, and the quit is off. */
  for (k = 0; k < 2; k++)
  {
   WpeEndworkFate fate = (k == 0 ? WPE_ENDWORK_SAVED : WPE_ENDWORK_CHOICE);

   for (i = 0; i < n; i++)
   {
    const WpeEndworkKind *kind = &endwork_kinds[at[i]];

    if (kind->fate != fate || !kind->settle)
     continue;
    if (kind->settle(fate == WPE_ENDWORK_CHOICE ? question.choice
                     : (answer == WPE_ENDWORK_ANSWER_SAVE ? 1 : 0)) != 0)
    {
     wpe_endwork_keep_all();
     return(WPE_ENDWORK_STAY);
    }
   }
  }
  wpe_endwork_keep_all();
  return(WPE_ENDWORK_GO);
 }
}

/**
 * wpe_endwork_keep_all - Put on disk what survives the editor.
 *
 * Every kind's keep, in registration order, with no question and no wait:
 * the conversation, the options when autosave is on, the breakpoints of a
 * project.  Run by an answer that ends the editor, by one that does not (so
 * work an ask interrupted is offered again), and by an end nobody was asked
 * about.  A keep that has nothing new writes nothing, so calling it twice is
 * harmless.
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
 * endwork_leaf - The note's name for @folder.
 * @out/@n: receive "<hash>.txt".
 * Return: 0, or -1 when it does not fit.
 *
 * The hash is the one that names a file below one of the editor's own
 * folders by the place it belongs to, so a note and a conversation of the
 * same folder are found by the same name.  A hash can collide: the note also
 * holds the folder's path, and only a note of this folder is shown.
 */
static int endwork_leaf(const char *folder, char *out, size_t n)
{
 if (wpe_fmt_whole(out, n, "%lu%s", wpe_place_hash(folder),
                   ENDWORK_NOTE_SUFFIX) != WPE_FMT_OK)
  return(-1);
 return(0);
}

/**
 * wpe_endwork_note_leaf - The name of the note of @folder, below the notes' folder.
 * @out/@n: receive it.
 * Return: 0, or -1 when @folder is empty or the name does not fit.
 */
int wpe_endwork_note_leaf(const char *folder, char *out, size_t n)
{
 if (!folder || !folder[0] || !out || n == 0)
  return(-1);
 return(endwork_leaf(folder, out, n));
}

/**
 * endwork_date - The date of a note, as the next start says it.
 * @out/@n: receive "YYYY-MM-DD HH:MM" of the time now.
 *
 * A time the system cannot turn into a calendar date leaves the record
 * empty, which the next start reads as a note it cannot show.
 */
static void endwork_date(char *out, size_t n)
{
 time_t now = time(NULL);
 struct tm *ttm = localtime(&now);

 out[0] = '\0';
 if (ttm == NULL)
  return;
 if (wpe_fmt_whole(out, n, "%4.4u-%2.2u-%2.2u %2.2u:%2.2u",
                   ttm->tm_year + 1900, ttm->tm_mon + 1, ttm->tm_mday,
                   ttm->tm_hour, ttm->tm_min) != WPE_FMT_OK)
  out[0] = '\0';
}

/**
 * endwork_note_add - Add one record to the note's text, whole or not at all.
 * @text/@n: the text and its room; @used: the bytes in it; @fmt: the record.
 * Return: the bytes in the text, unchanged when the record does not fit.
 *
 * A note is at most WPE_ENDWORK_NOTE_MAX bytes, and one that ends in the
 * middle of a record is one the next start cannot read: a record that does
 * not fit whole is left out, so what is written always parses.
 */
static size_t endwork_note_add(char *text, size_t n, size_t used, const char *line)
{
 size_t len = strlen(line);

 if (used + len + 1 >= n)
  return(used);
 memcpy(text + used, line, len);
 used += len;
 text[used++] = '\n';
 text[used] = '\0';
 return(used);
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
 * note is written, so a clean end leaves nothing behind.
 */
void wpe_endwork_note_write(int why)
{
 char text[WPE_ENDWORK_NOTE_MAX + 1], line[WPE_WRITE_SENTENCE_MAX];
 char record[WPE_ENDWORK_LINE_MAX];
 char leaf[WPE_NAME_SIZE], shown[ENDWORK_SHOWN_MAX], date[ENDWORK_DATE_MAX];
 const char *place;
 int at[WPE_ENDWORK_KINDS_MAX], counts[WPE_ENDWORK_KINDS_MAX];
 int n, i, kinds;
 size_t used, room;
 WpeWriteOutcome o;

 if (why == WPE_ENDWORK_WHY_ASKED)
  return;
 n = endwork_pending_at(at, counts, WPE_ENDWORK_KINDS_MAX);
 if (n == 0)
  return;                     /* a clean end leaves nothing behind */
 place = endwork_place();
 if (!place)
  return;
 if (why < 0 || why >= ENDWORK_WHYS)
  why = ENDWORK_WHYS - 1;
 endwork_date(date, sizeof date);
 used = endwork_note_add(text, sizeof text, 0, ENDWORK_NOTE_MAGIC);
 WPE_FMT_SHOWN(record, ENDWORK_KEY_DATE "%s", date);
 used = endwork_note_add(text, sizeof text, used, record);
 WPE_FMT_SHOWN(record, ENDWORK_KEY_WHY "%s", endwork_why_token[why]);
 used = endwork_note_add(text, sizeof text, used, record);
 endwork_shown(shown, sizeof shown, place);
 if (WPE_FMT_WHOLE(record, ENDWORK_KEY_FOLDER "%s", shown) != WPE_FMT_OK)
  return;                     /* a folder the next start could not name: no note */
 used = endwork_note_add(text, sizeof text, used, record);
 kinds = 0;
 for (i = 0; i < n; i++)
 {
  endwork_kind_line(&endwork_kinds[at[i]], counts[i], shown, sizeof shown);
  /* A record is cut and marked where it would pass the room a record has,
     so what is written always parses. */
  WPE_FMT_SHOWN(record, ENDWORK_KEY_KIND "%s %d %s",
                endwork_kinds[at[i]].id, counts[i], shown);
  room = endwork_note_add(text, sizeof text, used, record);
  if (room == used)
   break;                     /* the note is full: what fits is written */
  used = room;
  kinds++;
 }
 if (!kinds)
  return;                     /* not even one record fits: nothing to show */
 if (endwork_leaf(place, leaf, sizeof leaf) != 0)
  return;
 if (wpe_write_own_bytes(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf, text, used, &o) != 0)
 {
  if (wpe_write_sentence(line, sizeof line, &o,
                         WPE_WRITE_THEN_NOTHING_MORE) != 0)
   WPE_FMT_SHOWN(line, "the note of this end was not kept");
  if (!endwork_unkept_told)
  {
   endwork_unkept_told = 1;
   endwork_say(line);
  }
  return;
 }
 if (endwork_trace)
  endwork_trace("endwork note=wrote");
}

/* The reader's own answers, so a note of another folder is told from one
   that is not a note. */
#define ENDWORK_PARSED 0
#define ENDWORK_PARSE_OTHER 1
#define ENDWORK_PARSE_BAD (-1)

/** One note, as the parser read it. */
typedef struct {
 char date[ENDWORK_DATE_MAX];
 int why;
 int kinds;
 /* The kinds' sentences, one per line, for the lines to show. */
 char lines[WPE_ENDWORK_KINDS_MAX][WPE_ENDWORK_LINE_MAX];
 size_t used[WPE_ENDWORK_KINDS_MAX];
} EndworkNote;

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
 * endwork_note_parse - Read a note's records.
 * @text: the note's text; @want: the folder it must be of, in shown form;
 * @note: receives the records.
 * Return: ENDWORK_PARSED, ENDWORK_PARSE_OTHER for a note of another folder,
 * or ENDWORK_PARSE_BAD for a text that is not a note of ours.
 *
 * Every line must be the magic or one of the four records, the folder must
 * be there once and be this folder's, and a kind record must name an id and
 * a count.  A line a name forged cannot appear: the writer put every name in
 * its shown form, where a control byte is spelled.
 */
static int endwork_note_parse(const char *text, const char *want, EndworkNote *note)
{
 const char *at = text;
 int folders = 0, dates = 0, whys = 0;

 memset(note, 0, sizeof *note);
 note->why = -1;
 if (strncmp(at, ENDWORK_NOTE_MAGIC "\n", strlen(ENDWORK_NOTE_MAGIC) + 1) != 0)
  return(ENDWORK_PARSE_BAD);
 at += strlen(ENDWORK_NOTE_MAGIC) + 1;
 while (*at)
 {
  const char *end = strchr(at, '\n');
  const char *value;
  size_t len = end ? (size_t)(end - at) : strlen(at);
  size_t value_len;

  /* A record is never blank, and never longer than the room a line has: a
     note of ours holds sentences of at most WPE_ENDWORK_LINE_MAX bytes. */
  if (len == 0 || len >= sizeof note->lines[0])
   return(ENDWORK_PARSE_BAD);
  if (endwork_record_value(at, len, ENDWORK_KEY_DATE, &value, &value_len))
  {
   if (dates++ || value_len >= sizeof note->date)
    return(ENDWORK_PARSE_BAD);
   memcpy(note->date, value, value_len);
   note->date[value_len] = '\0';
  }
  else if (endwork_record_value(at, len, ENDWORK_KEY_WHY, &value, &value_len))
  {
   int i, found = -1;

   for (i = 1; i < ENDWORK_WHYS; i++)   /* 0 is "asked": no note holds it */
    if (strlen(endwork_why_token[i]) == value_len
        && !strncmp(value, endwork_why_token[i], value_len))
     found = i;
   if (whys++ || found < 0)
    return(ENDWORK_PARSE_BAD);
   note->why = found;
  }
  else if (endwork_record_value(at, len, ENDWORK_KEY_FOLDER, &value, &value_len))
  {
   if (folders++)
    return(ENDWORK_PARSE_BAD);
   if (strlen(want) != value_len || strncmp(value, want, value_len) != 0)
    return(ENDWORK_PARSE_OTHER);       /* another folder's note: left alone */
  }
  else if (endwork_record_value(at, len, ENDWORK_KEY_KIND, &value, &value_len))
  {
   const char *space = memchr(value, ' ', value_len);
   const char *digits;
   size_t id_len, count_len, sentence_len;

   if (note->kinds >= WPE_ENDWORK_KINDS_MAX || !space)
    return(ENDWORK_PARSE_BAD);
   id_len = (size_t)(space - value);
   digits = space + 1;
   count_len = 0;
   while (count_len < value_len - id_len - 1
          && digits[count_len] >= '0' && digits[count_len] <= '9')
    count_len++;
   if (id_len == 0 || id_len >= ENDWORK_ID_MAX || count_len == 0)
    return(ENDWORK_PARSE_BAD);         /* no id, or no count */
   if (value_len - id_len - 1 < count_len + 1 || digits[count_len] != ' ')
    return(ENDWORK_PARSE_BAD);         /* a count with junk after it */
   sentence_len = value_len - id_len - 1 - count_len - 1;
   memcpy(note->lines[note->kinds], digits + count_len + 1, sentence_len);
   note->lines[note->kinds][sentence_len] = '\0';
   note->used[note->kinds] = sentence_len;
   note->kinds++;
  }
  else
   return(ENDWORK_PARSE_BAD);          /* a record that is none of the four */
  if (!end)
   break;
  at = end + 1;
 }
 if (!folders || !dates || !whys || note->kinds == 0)
  return(ENDWORK_PARSE_BAD);
 return(ENDWORK_PARSED);
}

/**
 * endwork_note_lines - The lines the next start shows for one note.
 * @note: the parsed note; @out/@n: the storage.
 *
 * The first line says when and why the session ended, the ones below are the
 * kinds' own sentences as the note holds them.  B5 gives them their past
 * tense form; the note's own records are what it reads them from.
 */
static void endwork_note_lines(const EndworkNote *note, char *out, size_t n)
{
 size_t used = 0;
 char line[WPE_ENDWORK_LINE_MAX];
 int i;

 out[0] = '\0';
 WPE_FMT_SHOWN(line, "The last session in this folder was ended from "
               "outside (%s, %s).", note->date,
               wpe_endwork_why_words(note->why));
 used = endwork_note_add(out, n, used, line);
 for (i = 0; i < note->kinds; i++)
 {
  if (note->used[i] + 1 >= sizeof line)
   continue;
  memcpy(line, note->lines[i], note->used[i]);
  line[note->used[i]] = '\0';
  used = endwork_note_add(out, n, used, line);
 }
}

/* What the next start says of a note that cannot be shown. */
#define ENDWORK_SAYS_UNREAD "The note of the last session could not be read; it was removed."
#define ENDWORK_SAYS_TOO_BIG "The note of the last session was too big to read; it was removed."
#define ENDWORK_SAYS_REFUSED "A file at the name of the last session's note is not the editor's own; it was left alone."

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
 * endwork_note_refused - A file at the note's name that is not ours.
 * @out/@n: receive the one line that says so.
 * Return: WPE_ENDWORK_NOTE_REFUSED; the file is neither shown nor removed.
 */
static int endwork_note_refused(char *out, size_t n)
{
 if (n)
  wpe_fmt_shown(out, n, ENDWORK_SAYS_REFUSED);
 if (endwork_trace)
  endwork_trace("endwork note=refused");
 return(WPE_ENDWORK_NOTE_REFUSED);
}

/**
 * endwork_note_unreadable - Our own file that holds no note: say so, remove it.
 * @leaf: its name; @out/@n: receive the line @says.
 * Return: WPE_ENDWORK_NOTE_UNREADABLE.
 */
static int endwork_note_unreadable(const char *leaf, char *out, size_t n,
                                   const char *says)
{
 wpe_write_own_remove(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf);
 if (n)
  wpe_fmt_shown(out, n, "%s", says);
 if (endwork_trace)
  endwork_trace("endwork note=unreadable");
 return(WPE_ENDWORK_NOTE_UNREADABLE);
}

/**
 * wpe_endwork_note_take - Read, judge and remove the note of this folder.
 * @out/@n: receive the lines to show, or the one line that says why not.
 * Return: one of the WPE_ENDWORK_NOTE_ values.
 *
 * What the user gains: the next start in the folder says once what the last
 * session left pending, and a file that is not the editor's own note is
 * neither shown nor removed, so nothing at that name is read as a note or
 * deleted behind the user's back.
 */
int wpe_endwork_note_take(char *out, size_t n)
{
 char path[WPE_PATH_SIZE], leaf[WPE_NAME_SIZE], shown[WPE_PATH_SIZE];
 const char *place = endwork_place();
 EndworkNote note;
 WpeOwnDir dir;
 WpeWriteOutcome o;
 WpeReadAsk ask;
 WpeReadOutcome look;
 char *body;
 size_t len;
 int parsed;

 if (n)
  out[0] = '\0';
 if (!place)
  return(WPE_ENDWORK_NOTE_NONE);
 if (wpe_own_dir(WPE_OWN_STATE, ENDWORK_NOTE_DIR, WPE_OWN_LOOK, &dir, &o) != 0)
  return(WPE_ENDWORK_NOTE_NONE);       /* no notes: nothing was ever kept */
 if (endwork_leaf(place, leaf, sizeof leaf) != 0
     || wpe_path_join(path, sizeof path, dir.path, leaf) != 0)
  return(WPE_ENDWORK_NOTE_NONE);
 /* The name is judged before anything is read: a link, a pipe or any file
    that is not the user's own at 0600 is refused and left where it is. */
 ask = WPE_READ_ASK_FOLDER_BOUNDED("the note of the last session",
                                   WPE_ENDWORK_NOTE_MAX);
 if (wpe_read_name_ok(path, &ask, &look) != 0)
 {
  if (look.why == WPE_READ_REFUSED_BY_SYSTEM && look.err == ENOENT)
   return(WPE_ENDWORK_NOTE_NONE);
  if (look.why == WPE_READ_TOO_LARGE && endwork_note_is_ours(&look))
   return(endwork_note_unreadable(leaf, out, n, ENDWORK_SAYS_TOO_BIG));
  return(endwork_note_refused(out, n));
 }
 if (!endwork_note_is_ours(&look))
  return(endwork_note_refused(out, n));
 body = wpe_read_text(path, &ask, &len, &look);
 if (body == NULL)
  return(endwork_note_unreadable(leaf, out, n, ENDWORK_SAYS_UNREAD));
 if (!endwork_note_is_ours(&look))
 {
  free(body);                          /* the name changed hands meanwhile */
  return(endwork_note_refused(out, n));
 }
 endwork_shown(shown, sizeof shown, place);
 parsed = endwork_note_parse(body, shown, &note);
 free(body);
 if (parsed == ENDWORK_PARSE_OTHER)
  return(WPE_ENDWORK_NOTE_NONE);       /* another folder's note: left alone */
 if (parsed != ENDWORK_PARSED)
  return(endwork_note_unreadable(leaf, out, n, ENDWORK_SAYS_UNREAD));
 if (n)
  endwork_note_lines(&note, out, n);
 wpe_write_own_remove(WPE_OWN_STATE, ENDWORK_NOTE_DIR, leaf);
 if (endwork_trace)
  endwork_trace("endwork note=shown");
 return(WPE_ENDWORK_NOTE_SHOWN);
}

/**
 * wpe_endwork_why_words - The words of one reason, as the user reads them.
 * @why: a WPE_ENDWORK_WHY_ value.
 * Return: the words, never NULL.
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
