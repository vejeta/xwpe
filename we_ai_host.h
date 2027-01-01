/* we_ai_host.h                                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey             */
/* This is free software; you can redistribute it and/or */
/* modify it under the terms of the                      */
/* GNU General Public License, see the file COPYING.     */

/* External agent host: run a coding-agent CLI (Claude Code first) as a
   persistent subprocess that speaks stream-json on stdin/stdout, driven on the
   editor's fd-loop.  The transport and stream-json event parsing live here; the
   UI (we_ai_ui.c) supplies callbacks that render events into the pane and reflect
   file edits into open buffers.  Adding another agent CLI is a new adapter, not a
   fork of this control flow. */

#ifndef WE_AI_HOST_H
#define WE_AI_HOST_H

#ifdef WPE_AI_AGENT_HOST

#include <stddef.h>

/* The most folders wpe_host_start passes to the CLI as --add-dir; the rest are
   still judged by the editor when the CLI asks. */
#define WPE_HOST_ADD_DIR_MAX 16

/* Opaque handle to one hosted agent session. */
typedef struct wpe_host wpe_host;

/* The most bytes of the reason a refused permission carries back to the engine. */
#define HOST_DENY_WHY_MAX 1200
/* The most bytes of a file the editor hands the engine in such an answer (a file its sandbox does not
   show, whose read the user allowed), and the room of the whole answer: that text and the words round it,
   which name a path three times at most. */
#define HOST_ANSWER_TEXT_MAX 65536
#define HOST_ANSWER_ROOM (HOST_ANSWER_TEXT_MAX + 3 * WPE_PATH_SIZE + HOST_DENY_WHY_MAX)
/* The bytes of that reason kept for the words that say what did not happen ("; nothing was
   written"), which the editor adds after the reader's sentence so a long place never cuts them off. */
#define HOST_DENY_OUTCOME_ROOM 32

/* What a permission request asks the engine to do, read whole before anyone is asked.
   NONE: a tool that is no file edit: Bash, WebFetch and WebSearch are read key by key (an unknown key
   refuses the request), any other tool shows all its fields.  `fields` holds every one of them.  A
   tool the reader has no table for names its places under any key (`paths`), and the editor decides
   from its class whether it is judged as a write; `path` is still filled, and `whole` is the
   request's input as JSON text.
   WRITE, EDIT, CELL: Write, Edit and MultiEdit, NotebookEdit, read key by key.
   OTHER: reserved for a tool the editor judges as a write that has no table (a classifier of the
   editor sets it; the reader never does).
   UNREADABLE: the request carries a key or a type the editor cannot show whole; `whole` is the
   sentence that says so, and the request is refused. */
enum wpe_host_act_kind { WPE_HOST_ACT_NONE, WPE_HOST_ACT_WRITE, WPE_HOST_ACT_EDIT,
                         WPE_HOST_ACT_CELL, WPE_HOST_ACT_OTHER, WPE_HOST_ACT_UNREADABLE };

/* The most places one request of a tool with no table may name, under any key; a request that names
   more is refused, since each one has to be judged. */
#define WPE_HOST_ACT_PATHS_MAX 16

/* One replacement of an Edit (MultiEdit has several). */
typedef struct { const char *old_text, *new_text; int all; } wpe_host_edit;

/* One field of a request that names no file: the key and its value as text (a string as it is,
   anything else as JSON). */
typedef struct { const char *name, *text; } wpe_host_field;

/* The act.  Every string lives until the callback returns. */
typedef struct {
 enum wpe_host_act_kind kind;
 const char *path;                 /* file_path, path or notebook_path, NULL when none */
 const char *paths[WPE_HOST_ACT_PATHS_MAX]; int npaths;   /* NONE: every place the request names, under any key */
 const wpe_host_field *fields; int nfields;    /* NONE: every field, the primary one (command, url, query) first */
 const wpe_host_edit *edits; int nedits;       /* EDIT: Edit has one, MultiEdit several */
 const char *content;              /* WRITE: the text; CELL: new_source */
 const char *cell_id, *cell_type, *cell_mode;  /* CELL; NULL when not sent */
 const char *whole;                /* NONE: the input as JSON text; UNREADABLE: the sentence */
 const char *tool_use_id;          /* the engine's name for this call, as its result will name it; NULL when it sent none */
} wpe_host_act;

/* Callbacks invoked by wpe_host_pump as stream-json events arrive.  `ud` is
   passed through opaquely.  Any callback may be NULL. */
typedef struct {
 void (*on_text)(const char *text, void *ud);            /* assistant answer text */
 void (*on_tool)(const char *tool, const char *arg, void *ud); /* a tool ran */
 void (*on_file_edit)(const char *path, void *ud);       /* a tool wrote this path */
 void (*on_notice)(const char *text, void *ud);          /* system/init/error line */
 void (*on_result)(const char *summary, int is_error, void *ud); /* end of a turn */
 /* The agent asks to use a tool; return 1 to allow, 0 to deny.  NULL denies.
    `act` is the request read whole (act->path is the file or folder the tool
    is about, NULL when it names none).  A refusal may leave a
    sentence in `why` (`whysz` bytes, empty on entry): the engine reads it as
    the reason of the denial instead of "Denied by the user". */
 int  (*on_permission)(const char *tool, const char *arg, const wpe_host_act *act,
                       char *why, size_t whysz, void *ud);
 /* An edit tool's result came back without an error: the file is on disk now.
    Called once per edit as its result arrives, whether or not the CLI asked
    first, so the editor learns of every edit with no limit on how many a turn
    holds.  An edit the user denied reports an error and is not announced. */
 void (*on_file_written)(const char *path, const char *sha, void *ud);
 /* The result of an edit whose request was answered no came back without an error: the engine
    reports as done an edit that was refused.  Called once for that edit, with the file its tool
    named and @by_user 1 when the user was asked and said no, 0 when the editor refused by itself. */
 void (*on_denied_written)(const char *path, int by_user, void *ud);
 /* `sha` is the digest (64 hex digits) of the whole text a Write tool carried, or of the text an
    Edit or MultiEdit the editor allowed will leave (wpe_host_edit_landing), NULL for an edit the
    editor was not asked about: the text the engine's own write left, known without reading the disk. */
 /* A tool is about to run (called right after on_tool).  `identity` names the call as the engine
    made it: its whole input, keys in a fixed order, and the id of the sub-agent that asked
    ("" for the main one), so two calls that differ only in a field on_tool's text leaves out
    (a range, a folder, a prompt) are two calls.  `path` is the file or folder the tool names, or
    NULL.  Both end with the call. */
 void (*on_call)(const char *tool, const char *identity, const char *path, void *ud);
 /* The engine reports a call: its id, right before on_tool.  A result that names the same id comes later. */
 void (*on_tool_id)(const char *id, void *ud);
 /* A tool's result came back (an error one too): the call that id names has run, and the engine holds its output.
    @words: that output as far as it is text, "" for none; it ends with the call.  @status: 0, or how a command
    that failed ended, 1 where the engine does not say it. */
 void (*on_tool_result)(const char *id, const char *words, int status, void *ud);
 /* Must this request wait before the user is asked (he is typing elsewhere)?  1 holds the
    request and every line after it: on_permission is called when wpe_host_go_on lets it go. */
 int  (*holds_request)(const char *tool, const wpe_host_act *act, void *ud);
} wpe_host_events;

/* An Edit or MultiEdit of `path` was allowed, and `text` is the whole file it will leave, as the
   editor's box computed it: the first edit of that file still held without a digest takes the
   digest of `text`, so its result tells the editor that text and not the disk's. */
void wpe_host_edit_landing(wpe_host *h, const char *path, const char *text);

/* The cell of a notebook's text that a NotebookEdit names (by id, or `cell-N` for the Nth): 1 with its
   type and source, both malloc'd, 0 with the reason in `why`. */
int wpe_host_notebook_cell(const char *json, const char *cell_id, char **type, char **source,
                           char *why, size_t whysz);

/* Spawn the agent CLI.  `model` and `resume` may be NULL or "".  `policy` is a
   WPE_AI_POLICY_* value (maps to the CLI's permission flags).  `cwd` is the
   folder the CLI starts in (the workspace), or NULL for the editor's own.
   `add_dirs` is NULL or a NULL-terminated list of folders the user already
   allowed the assistant to read; the built-in `claude` is told so (--add-dir)
   and does not ask about them again.  Returns a handle, or NULL with `err`
   filled.  `instructions` is the path of a file of the project's instructions the built-in `claude`
   is to add to its system text (--append-system-prompt-file), or "" for none. */
wpe_host   *wpe_host_start(const char *model, const char *resume, int policy,
                           const char *cwd, const char *const *add_dirs,
                           const char *instructions, char *err, size_t errsz);

/* The CLI the next spawn will host: XWPE_AI_HOST_CMD, else the persisted
   AIHostCommand, else NULL for the built-in `claude` argv.  A command of the
   user's own runs through the shell as written, so the editor adds no flags to
   it; a caller that needs to know whether it can constrain the CLI asks here
   rather than reading the setting, which the environment may be shadowing. */
const char *wpe_host_command(void);

/* How the next spawn will be held: the user's own command's profile, or the built-in engine's.
   Ask it what the engine's network reaches before the first turn. */
struct WpeContainProfile;
const struct WpeContainProfile *wpe_host_profile_now(void);

/* The child's stdout fd, to register with wpe_fd_add. */
int         wpe_host_fd(wpe_host *h);

/* One line of the engine's error words, without its line break; NULL says that more was written than a turn
   shows.  The words are the engine's own: never an event, never an answer. */
typedef void (*wpe_host_errors_fn)(const char *line, void *ud);
/* The child's error stream, to register with wpe_fd_add; -1 when there is none or it has ended (a read
   that finds the end closes it and takes it out of the loop). */
int         wpe_host_errors_fd(const wpe_host *h);
/* One read of the error stream, its whole lines given to @show; with a NULL @show they are dropped.  What is
   past the turn's bound is read and dropped too.  1 when there were words, 0 when there were none. */
int         wpe_host_errors_read(wpe_host *h, wpe_host_errors_fn show, void *ud);
/* A word with no line break ("Password:") waits: how long the stream must be silent before the user is shown it
   with wpe_host_errors_part, or 0 when nothing waits. */
long        wpe_host_errors_part_wait_ms(const wpe_host *h);
/* Show that word now.  What follows on its line is a line of its own, so nothing is shown twice. */
void        wpe_host_errors_part(wpe_host *h, wpe_host_errors_fn show, void *ud);
/* Has this turn said that more was left out?  Then nothing of the stream is shown until the next turn. */
int         wpe_host_errors_left_out(const wpe_host *h);
/* Everything that is there now, and a last word that has no line break: at a turn's and a session's end. */
void        wpe_host_errors_drain(wpe_host *h, wpe_host_errors_fn show, void *ud);
/* A turn begins: its bound on the error words starts again. */
void        wpe_host_errors_turn(wpe_host *h);

/* The engine's pid, 0 when none runs. */
long        wpe_host_pid(const wpe_host *h);

/* The wpe_http_now_ms() clock at the engine's last byte this turn (the
   turn's start before the first one); 0 for no session. */
long        wpe_host_last_output_ms(wpe_host *h);
/* Count the engine's quiet from now (a permission box was answered). */
void        wpe_host_restart_silence(wpe_host *h);

/* Feed one user turn to the live session (written as a stream-json user
   message).  Returns 0 on success, -1 on write error. */
int         wpe_host_send(wpe_host *h, const char *user_text);

/* Drain readable stdout, parse the complete stream-json lines available, and
   invoke `ev`'s callbacks.  Sets *turn_done non-zero when a result event ended a
   turn; sets *hup non-zero when the child closed stdout / exited. */
void        wpe_host_pump(wpe_host *h, const wpe_host_events *ev, void *ud,
                          int *turn_done, int *hup);

/* For a callback of wpe_host_pump: at most how many milliseconds ago the engine wrote what is told now.  0 for a line
   that waited behind a held request. */
long        wpe_host_said_ago_ms(const wpe_host *h);

/* Is a request of the engine held (holds_request said so)?  Its stream is not to be
   read until wpe_host_go_on. */
int         wpe_host_holds(const wpe_host *h);

/* Let the held request go, then the lines kept behind it: @asks 1 puts it to
   on_permission, 0 answers it no without asking (the user stopped the turn).
   Another request behind it may be held in its turn. */
void        wpe_host_go_on(wpe_host *h, const wpe_host_events *ev, void *ud,
                           int asks, int *turn_done);

/* Ask the CLI to stop the turn it is in (the protocol's interrupt control
   request).  The turn ends with the CLI's usual result and the session stays
   alive.  Returns 0 when the request was written, -1 when stdin is closed or
   the write failed. */
int         wpe_host_interrupt(wpe_host *h);

/* Did the engine end without ever writing, because its command could not be run (the shell's 126 or 127)?
   Said in the same words whichever the editor learns first, the hang-up or the failed send.  Return: 1 with
   the reason in @why (a phrase that follows "could not run <engine>:"), else 0; never waits. */
int         wpe_host_run_failure(wpe_host *h, char *why, size_t n);

/* Did the engine end without ever writing because a folder it was to be shown was replaced while its sandbox
   was built (the first process refused, or bubblewrap would not bind a link)?  Return: 1 with the folder in
   @folder, else 0; never waits.  Checked before wpe_host_run_failure: 126 can also be the engine's own. */
int         wpe_host_replaced_folder(wpe_host *h, char *folder, size_t n);

/* Is it certain that not one instruction of the engine ran: its sandbox was refused, or the built-in engine's
   program is not there or cannot be run?  A command of the user's own is a line of a shell, which may have done
   something before the program it did not find: that is not certain.  Return: 1 when it is; never waits. */
int         wpe_host_never_ran(wpe_host *h);

/* Has the engine said nothing so far and its end not been reported yet?  Then a hang-up or a failed send
   cannot tell yet why it ended: the owner asks again when the end is reported (wpe_host_on_end). */
int         wpe_host_end_awaited(wpe_host *h);
/* Did the engine end before it said anything at all, with an exit that is not 0?  That is how a resume it refuses
   looks, whatever its words (a program the engine starts can write anything to its error stream). */
int         wpe_host_failed_unheard(const wpe_host *h);

/* Called, from the loop, when the children's owner reports the engine's end.  The hook may end the session
   (and so free @h): nothing of @h is touched after it returns. */
typedef void (*wpe_host_end_fn)(void *ud);
void        wpe_host_on_end(wpe_host *h, wpe_host_end_fn fn, void *ud);

/* The session id the CLI reported (for --resume), or "" if none yet. */
const char *wpe_host_session_id(wpe_host *h);

/* End the child (if alive), reap it without blocking the editor, and free the
   handle.  @at_rest: no turn is going, so it gets the end of its input and a
   moment to write what it keeps; else it is ended at once. */
void        wpe_host_free(wpe_host *h, int at_rest);

#endif /* WPE_AI_AGENT_HOST */
#endif /* WE_AI_HOST_H */
