/* we_ai_host.c                                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey             */
/* This is free software; you can redistribute it and/or */
/* modify it under the terms of the                      */
/* GNU General Public License, see the file COPYING.     */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef WPE_AI_AGENT_HOST

#include "we_ai.h"
#include "we_ai_http.h"
#include "we_ai_host.h"
#include "we_ai_hostinit.h"
#include "we_child.h"
#include "we_contain.h"
#include "we_fdloop.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_runhash.h"
#include "we_startplan.h"
#include "we_testseam.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <sys/wait.h>
#include <json-c/json.h>

#define HOST_MAX_EDITS 32
/* Room for the hosted CLI's argument vector.  The longest build today is 41
   words (the fixed flags, the settings source, the instructions file, a model and a resume id, the web deny list, and
   --add-dir with WPE_HOST_ADD_DIR_MAX folders), and the NULL; the isolation
   flags a later pass adds bring six more, which still fit. */
#define HOST_ARGV_WORDS_LONGEST 43      /* with the two words that leave out the engine's MCP servers and slash commands */
#define HOST_ARGV_ISOLATION_WORDS 4
#define HOST_ARGV_MAX  48
_Static_assert(HOST_ARGV_MAX > HOST_ARGV_WORDS_LONGEST + HOST_ARGV_ISOLATION_WORDS,
               "the hosted CLI's argument vector must hold the longest build, the isolation flags and the NULL");

/* The CLI's permission mode, at every dial.  The CLI asks about every gated
   tool and its prompts are routed to the editor, which answers by its own dial
   (auto and edits pass a write inside the workspace at once, ask asks the
   user).  A mode that lets the CLI edit without asking would let a file be
   written before the editor could copy it, and a bypass is the one setting the
   editor cannot hold to the workspace, so there is only this one. */
#define HOST_MODE_ASK   "manual"
/* The flag that gives the CLI a file of text to add to its system prompt. */
#define HOST_INSTRUCTIONS_FLAG "--append-system-prompt-file"
/* How the hosted engine is named in the owner's and the writer's lines, and
   what ends it when it stops reading. */
#define HOST_WHAT      "the agent"
#define HOST_ENDS      "Esc at the prompt ends the session"

/* The engine's error words: one line of them at most this long, and in a turn at most so many lines and bytes are
   shown.  What is past the bound is read and dropped, so the engine never stands still on a full pipe. */
#define HOST_ERRORS_LINE_MAX    1024
#define HOST_ERRORS_TURN_LINES  20
#define HOST_ERRORS_TURN_BYTES  4096
#define HOST_ERRORS_READ        4096
/* How many reads empty the stream at a turn's or the session's end: more than a pipe holds, and still an end when
   a program left behind writes on. */
#define HOST_ERRORS_DRAIN_READS 64
/* A word with no line break is shown after this much silence.  Each part of one line that was shown doubles the
   next wait (at most so often), so a slow row of dots is not a pane row for each dot. */
#define HOST_ERRORS_QUIET_MS     500L
#define HOST_ERRORS_QUIET_DOUBLE 10
/* What a session that is over still reads of each stream, so that an engine can save and quit.  A program left
   behind that writes without end is let go there. */
#define HOST_FAREWELL_BYTES     (1024L * 1024L)

/* Who speaks, at the head of a pane line of the editor's own. */
#define HOST_SPEAKER   "[agent] "

/* The control-request subtype that asks the CLI to stop the turn it is in, and
   the prefix of the request ids the editor mints for it (each id is fresh so a
   reply can be told from an earlier one). */
#define HOST_CONTROL_INTERRUPT      "interrupt"
#define HOST_INTERRUPT_ID_PREFIX    "xwpe-interrupt-"

/* The pane line for a turn in which an edit could not be held for want of memory:
   the user is told the review may miss a file the engine wrote. */
#define HOST_EDIT_LOST_LINE  "[agent] an edit could not be tracked (out of memory): the review may not list it"

/* Who answered no to a request for a held edit: nobody yet, the user at a question, or the editor
   by itself (a file over the size limit, an old text that is not there, a place it cannot judge). */
#define HOST_DENIED_NOT        0
#define HOST_DENIED_BY_USER    1
#define HOST_DENIED_BY_EDITOR  2

/* What is known of a file an edit tool named this turn: every edit of it was refused or failed, one was
   announced and has no end yet, one came back done. */
#define HOST_EDITED_NOT        0
#define HOST_EDITED_ANNOUNCED  1
#define HOST_EDITED_DONE       2

struct wpe_host {
 WpeChild       child;                 /* the CLI, on the children's owner   */
 int             in_fd;                 /* child stdin  (we write user turns) */
 int             out_fd;                /* child stdout (stream-json events)  */
 wpe_http_stream hs;                    /* incremental line framer            */
 char            session_id[128];
 /* Files an edit tool touched this turn; reloaded into open buffers at the
    turn boundary, once the writes are surely on disk. */
 struct host_edited {
  char path[WPE_PATH_SIZE];
  int state;       /* HOST_EDITED_*: what is known of the edits of that file */
 } edited[HOST_MAX_EDITS];
 int             nedited;
 /* Edit tools announced and not yet answered: the tool_use id (NULL when the
    tool gave none) and the file, until the CLI's tool_result for that id says
    how it ended.  The list grows with the turn, so no edit is left out. */
 struct host_announced {
  char *id; char *path; char sha[WPE_RUNHASH_HEX];
  int denied;      /* HOST_DENIED_*: a request for this edit was answered no */
  int answered;    /* a request for this edit was answered, yes or no; the last answer stands */
  int seen;        /* the engine's tool_use was read; 0 for an entry a denial made first */
 } *announced;
 int             nannounced;
 int             announced_cap;
 int             announce_calls;        /* edits announced so far, for the test seam */
 int             announce_lost;        /* an edit could not be held this turn (no memory) */
 int             heard;                 /* the engine wrote anything at all on stdout */
 int             exit_known;            /* the children's owner reported its end ... */
 int             exit_status;           /* ... with this wait status */
 wpe_host_end_fn on_end;                /* told when that report comes, or NULL */
 void           *on_end_ud;
 int             text_seen;             /* assistant text streamed this turn */
 int             init_refused;          /* the init event named something wider than asked: the session is over */
 int             own_command;           /* the engine is a command the user wrote, asked for nothing */
 int             started_with_web;      /* the web switch as the engine was started: what its tools are judged by */
 char            start_dir[WPE_PATH_SIZE];        /* the folder it was started in, "" when it was the editor's */
 char            start_told[WPE_HOST_INIT_WHY_MAX];  /* what the pane was last told of a start record */
 int             adapter;               /* WPE_AI_HOST_ADAPTER_* : how to read stdout */
 int             interrupts;            /* interrupt requests sent, for fresh ids */
 long            last_output_ms;        /* wpe_http_now_ms() at the last byte of the engine, or the turn's start */
 int64_t         said_from_ms;          /* while its stream is read: the lines read were written no earlier (wpe_clock_ms); else 0 */
 char           *held;                  /* the line of a request that waits for the user, or NULL */
 int             letting_go;            /* HOST_GO_*: the held line is being handled now */
 char            errors_line[HOST_ERRORS_LINE_MAX];  /* the error words read so far of a line not yet ended */
 size_t          errors_len;
 int             errors_parts;          /* parts of that line shown already, after a silence each */
 int             errors_lines;          /* shown this turn ... */
 size_t          errors_bytes;          /* ... and their bytes */
 int             errors_left_out;       /* this turn's "more was left out" is said */
 int             errors_shown;          /* the engine's error words were shown in this session */
};

/* What becomes of a request that was held. */
#define HOST_GO_NONE  0                 /* no held request is being handled */
#define HOST_GO_ASK   1                 /* it is put to the user */
#define HOST_GO_DENY  2                 /* it is answered no, unasked */

/* ------------------------------------------------------------------ helpers */

/** host_edited_find - The entry of @path among the files of this turn's edits, or NULL. */
static struct host_edited *host_edited_find(wpe_host *h, const char *path)
{
 int i;
 for (i = 0; path && i < h->nedited; i++)
  if (!strcmp(h->edited[i].path, path)) return &h->edited[i];
 return NULL;
}

/* Remember a path an edit tool wrote, de-duplicated, for reload at turn end. */
static void host_note_edit(wpe_host *h, const char *path)
{
 struct host_edited *e = host_edited_find(h, path);
 if (!e) {
  if (!path || !path[0] || h->nedited >= HOST_MAX_EDITS) return;
  e = &h->edited[h->nedited];
  if (wpe_path_copy(e->path, sizeof e->path, path))
   return;                 /* a path the system cannot hold names no file to reload */
  e->state = HOST_EDITED_NOT;
  h->nedited++;
 }
 if (e->state == HOST_EDITED_NOT) e->state = HOST_EDITED_ANNOUNCED;
}

/**
 * host_edit_ended - An announced edit of @path ended: @done 1 when it was written, 0 when it was refused or failed.
 *
 * What the user gets: "edited" at the turn's end only for a file that was written.  An edit the engine
 * never gave an end for stays as it was announced, and a later no takes nothing from an earlier write.
 */
static void host_edit_ended(wpe_host *h, const char *path, int done)
{
 struct host_edited *e = host_edited_find(h, path);
 if (!e) return;
 if (done) e->state = HOST_EDITED_DONE;
 else if (e->state != HOST_EDITED_DONE) e->state = HOST_EDITED_NOT;
}

/* The keys under which a tool's input names its file, in the order they are looked up. */
static const char *const host_path_keys[] = { "file_path", "path", "notebook_path" };
#define HOST_PATH_KEYS_N (sizeof host_path_keys / sizeof host_path_keys[0])

/**
 * host_tool_path - The file path a tool's input names under one of the three path keys.
 * @input: the tool's input object.
 *
 * Only a JSON string is a path.  A value of another type (an array, an object) is not read as its
 * JSON text and judged as a file of that name: the request names no place under that key, and the
 * reader of the unknown tool's places (host_act_collect_paths) judges what is inside it.
 * Return: the path, or NULL when the first path key present is not a string or there is none.
 */
static const char *host_tool_path(struct json_object *input)
{
 struct json_object *p;
 size_t i;
 if (!input) return NULL;
 for (i = 0; i < HOST_PATH_KEYS_N; i++) {
  if (!json_object_object_get_ex(input, host_path_keys[i], &p)) continue;
  if (!json_object_is_type(p, json_type_string)) return NULL;
  return json_object_get_string(p);
 }
 return NULL;
}

/* A short, human argument for the "[host] <tool> <arg>" status line. */
static const char *host_tool_arg(const char *tool, struct json_object *input)
{
 struct json_object *p;
 if (!input) return "";
 if (!strcmp(tool, "Bash")) {
  if (json_object_object_get_ex(input, "command", &p)) return json_object_get_string(p);
 }
 if (!strcmp(tool, "Grep") || !strcmp(tool, "Glob")) {
  if (json_object_object_get_ex(input, "pattern", &p)) return json_object_get_string(p);
 }
 /* The web tools carry what would leave the machine, and the approval box is
    where the user decides: without the URL or the query it reads "APPROVE?
    WebFetch" and there is nothing to judge. */
 if (!strcmp(tool, "WebFetch")) {
  if (json_object_object_get_ex(input, "url", &p)) return json_object_get_string(p);
 }
 if (!strcmp(tool, "WebSearch")) {
  if (json_object_object_get_ex(input, "query", &p)) return json_object_get_string(p);
 }
 { const char *fp = host_tool_path(input); if (fp) return fp; }
 return "";
}

/**
 * host_write_digest - The digest of the whole text a Write tool is about to put in its file.
 * @act: the request, read whole (host_act_read); @sha: receives 64 hex digits; the caller
 * starts it as "" and it is left so when the act is not a Write that fits its table.
 *
 * What the user gets: the editor knows what the engine's own write left without reading the disk
 * when the result arrives, so a change of yours made in between is told from the engine's text.
 * Edit and MultiEdit carry pieces, not the file: their digest is given when the editor allows them,
 * from the text its box computed (wpe_host_edit_landing); one the engine never asks about stays as
 * read from the disk.  The text is the one the reader held, which has no NUL inside.
 */
static void host_write_digest(const wpe_host_act *act, char *sha)
{
 if (act->kind != WPE_HOST_ACT_WRITE || !act->content) return;
 wpe_runhash_sha256_hex(act->content, strlen(act->content), sha);
}

/* ---------------------------------------------------------------- the act */

/* One key of a tool's input: its name, the JSON type it must have and whether it must be there. */
typedef struct { const char *name; enum json_type type; int required; int what; } host_act_key;
/* What a key of a table holds, when it is more than a value: a web address (WebFetch's url). */
#define HOST_KEY_WEB_ADDRESS 1

/* The act being read: the result, what it owns, and the sentence of a refusal. */
typedef struct {
 wpe_host_act act;
 const char *tool;
 wpe_host_edit *edits;
 wpe_host_field *fields;
 char *cuts[WPE_HOST_ACT_PATHS_MAX];  /* the places cut out of a file: URL's path, each one of act.paths */
 int ncuts;
 char said[HOST_DENY_WHY_MAX - HOST_DENY_OUTCOME_ROOM];  /* the refusal's reason, without what did not happen */
} host_act_cx;

typedef void (*host_act_reader)(struct json_object *in, host_act_cx *cx);

/**
 * host_act_refuse - Make the act one the editor refuses, and keep the first sentence that says why.
 * @cx: the act being read; @fmt: the sentence.
 *
 * What the user gets: a request the editor cannot show whole is not asked about; the pane and the
 * engine both read the sentence.  It says why only: what did not happen (nothing was written, read
 * or run) is added by the one owner of those words, host_outcome_of in we_ai_ui.c, which knows the
 * class of the tool.
 */
static void host_act_refuse(host_act_cx *cx, const char *fmt, ...) WPE_FMT_PRINTF(2, 3);
static void host_act_refuse(host_act_cx *cx, const char *fmt, ...)
{
 va_list ap;
 if (cx->act.kind == WPE_HOST_ACT_UNREADABLE) return;
 va_start(ap, fmt);
 (void)wpe_fmt_vshown(cx->said, sizeof cx->said, fmt, ap);
 va_end(ap);
 cx->act.kind = WPE_HOST_ACT_UNREADABLE;
 cx->act.whole = cx->said;
}

/** host_act_refuse_shape - Refuse a request with a key missing, of a wrong type or with a NUL in a text. */
static void host_act_refuse_shape(host_act_cx *cx, const char *key)
{
 host_act_refuse(cx, "%s's request is not one the editor can show whole (%s)", cx->tool, key);
}

/**
 * host_act_value_fits - Is this value of the type the table says, and a text with no NUL inside?
 * @v: the value (NULL is JSON null); @key: its table line.
 *
 * Only the type is tested, never a coercion: an array is not read as its JSON text and "true" is not
 * a boolean.  A text must be as long as its C string, so the editor shows every byte of it.
 * Return: 1 when it fits.
 */
static int host_act_value_fits(struct json_object *v, const host_act_key *key)
{
 if (!json_object_is_type(v, key->type)) return 0;
 if (key->type != json_type_string) return 1;
 return (size_t)json_object_get_string_len(v) == strlen(json_object_get_string(v));
}

/**
 * host_act_keys_known - Does the input hold exactly the keys of the table, each of its type?
 * @in: the input; @keys/@n: the table; @cx: receives the refusal.
 *
 * What the user gets: a key the editor does not know is never sent along unseen.  The engine's own
 * request is what goes back on a yes, so everything in it has to be something the box showed.
 * Return: 1 when it does, else 0 with the act refused.
 */
static int host_act_keys_known(struct json_object *in, const host_act_key *keys, size_t n,
                               host_act_cx *cx)
{
 size_t i;
 struct json_object *v;
 if (!json_object_is_type(in, json_type_object)) { host_act_refuse_shape(cx, "input"); return 0; }
 json_object_object_foreach(in, name, val) {
  const host_act_key *k = NULL;
  for (i = 0; i < n; i++) if (!strcmp(keys[i].name, name)) k = &keys[i];
  if (!k) {
   host_act_refuse(cx, "%s carries \"%s\", which the editor cannot show", cx->tool, name);
   return 0;
  }
  if (!host_act_value_fits(val, k)) { host_act_refuse_shape(cx, name); return 0; }
 }
 for (i = 0; i < n; i++)
  if (keys[i].required && !json_object_object_get_ex(in, keys[i].name, &v)) {
   host_act_refuse_shape(cx, keys[i].name);
   return 0;
  }
 return 1;
}

/** host_act_text - The text of a key already checked by host_act_keys_known, or NULL when it is not there. */
static const char *host_act_text(struct json_object *in, const char *key)
{
 struct json_object *v;
 if (!json_object_object_get_ex(in, key, &v)) return NULL;
 return json_object_get_string(v);
}

/** host_act_flag - The boolean of a key already checked, 0 when it is not sent. */
static int host_act_flag(struct json_object *in, const char *key)
{
 struct json_object *v;
 if (!json_object_object_get_ex(in, key, &v)) return 0;
 return json_object_get_boolean(v);
}

static size_t host_blank_len_at(const char *s);
static size_t host_blank_len_before(const char *s, size_t len);

/**
 * host_path_has_blank_edge - Does this file name start or end with a blank a trim would cut?
 * @path: the file a write names.
 * Return: 1 when it starts or ends with a blank, a control byte or a wide blank (host_wide_blanks).
 */
static int host_path_has_blank_edge(const char *path)
{
 return host_blank_len_at(path) > 0 || host_blank_len_before(path, strlen(path)) > 0;
}

/**
 * host_act_path_named - Does the request name a file?  An empty name is refused.
 * @cx: the act, its path read; @key: the key the path is under, for the sentence.
 *
 * What the user gets: a write is judged on one file, so a name with blanks around it (` /etc/x`,
 * `../x `), which a tool that trims writes as another file than the one judged, is refused with the
 * reason at every dial instead of being passed as a name inside the workspace.
 * Return: 1 when the request names a file that can be judged.
 */
static int host_act_path_named(host_act_cx *cx, const char *key)
{
 if (!cx->act.path || !cx->act.path[0]) {
  host_act_refuse_shape(cx, key);
  return 0;
 }
 if (!host_path_has_blank_edge(cx->act.path)) return 1;
 host_act_refuse(cx, "%s names \"%s\" under %s, with blanks around the name that a tool may cut, so the file it writes cannot be judged",
                 cx->tool, cx->act.path, key);
 return 0;
}

/**
 * host_act_edit_fill - Read one replacement from an object whose keys are already checked.
 * @in: the object holding old_string, new_string and maybe replace_all; @one: receives it;
 * @cx: receives the refusal.
 *
 * A new text that holds `$&`, "$`", `$'` or `$$` is refused: an engine that replaces by pattern
 * would write other text than the box showed.
 * Return: 1 when read.
 */
static int host_act_edit_fill(struct json_object *in, wpe_host_edit *one, host_act_cx *cx)
{
 one->old_text = host_act_text(in, "old_string");
 one->new_text = host_act_text(in, "new_string");
 one->all = host_act_flag(in, "replace_all");
 if (wpe_ai_replacement_expands(one->new_text)) {
  host_act_refuse(cx, "%s's new text holds $&, $`, $' or $$, which the engine may expand", cx->tool);
  return 0;
 }
 return 1;
}

/** host_act_edit_element - Read one element of a MultiEdit's list: its keys, then the replacement. */
static int host_act_edit_element(struct json_object *in, wpe_host_edit *one, host_act_cx *cx)
{
 static const host_act_key keys[] = {
  { "old_string", json_type_string, 1 }, { "new_string", json_type_string, 1 },
  { "replace_all", json_type_boolean, 0 }
 };
 if (!host_act_keys_known(in, keys, sizeof keys / sizeof keys[0], cx)) return 0;
 return host_act_edit_fill(in, one, cx);
}

/** host_act_read_write - Write: file_path and content, whole. */
static void host_act_read_write(struct json_object *in, host_act_cx *cx)
{
 static const host_act_key keys[] = {
  { "file_path", json_type_string, 1 }, { "content", json_type_string, 1 }
 };
 if (!host_act_keys_known(in, keys, sizeof keys / sizeof keys[0], cx)) return;
 cx->act.path = host_act_text(in, "file_path");
 if (!host_act_path_named(cx, "file_path")) return;
 cx->act.kind = WPE_HOST_ACT_WRITE;
 cx->act.content = host_act_text(in, "content");
}

/** host_act_read_edit - Edit: file_path, old_string, new_string and maybe replace_all. */
static void host_act_read_edit(struct json_object *in, host_act_cx *cx)
{
 static const host_act_key keys[] = {
  { "file_path", json_type_string, 1 }, { "old_string", json_type_string, 1 },
  { "new_string", json_type_string, 1 }, { "replace_all", json_type_boolean, 0 }
 };
 if (!host_act_keys_known(in, keys, sizeof keys / sizeof keys[0], cx)) return;
 cx->act.path = host_act_text(in, "file_path");
 if (!host_act_path_named(cx, "file_path")) return;
 cx->edits = calloc(1, sizeof *cx->edits);
 if (!cx->edits) { host_act_refuse_shape(cx, "input"); return; }
 if (!host_act_edit_fill(in, &cx->edits[0], cx)) return;
 cx->act.kind = WPE_HOST_ACT_EDIT;
 cx->act.edits = cx->edits;
 cx->act.nedits = 1;
}

/** host_act_read_multiedit - MultiEdit: file_path and one or more replacements, each read like an Edit's. */
static void host_act_read_multiedit(struct json_object *in, host_act_cx *cx)
{
 static const host_act_key keys[] = {
  { "file_path", json_type_string, 1 }, { "edits", json_type_array, 1 }
 };
 struct json_object *list;
 size_t i, n;
 if (!host_act_keys_known(in, keys, sizeof keys / sizeof keys[0], cx)) return;
 cx->act.path = host_act_text(in, "file_path");
 if (!host_act_path_named(cx, "file_path")) return;
 json_object_object_get_ex(in, "edits", &list);
 n = json_object_array_length(list);
 if (n == 0) { host_act_refuse_shape(cx, "edits"); return; }
 cx->edits = calloc(n, sizeof *cx->edits);
 if (!cx->edits) { host_act_refuse_shape(cx, "edits"); return; }
 for (i = 0; i < n; i++)
  if (!host_act_edit_element(json_object_array_get_idx(list, i), &cx->edits[i], cx)) return;
 cx->act.kind = WPE_HOST_ACT_EDIT;
 cx->act.edits = cx->edits;
 cx->act.nedits = (int)n;
}

/** host_act_read_notebookedit - NotebookEdit: notebook_path and new_source, with maybe cell_id, cell_type, edit_mode. */
static void host_act_read_notebookedit(struct json_object *in, host_act_cx *cx)
{
 static const host_act_key keys[] = {
  { "notebook_path", json_type_string, 1 }, { "new_source", json_type_string, 1 },
  { "cell_id", json_type_string, 0 }, { "cell_type", json_type_string, 0 },
  { "edit_mode", json_type_string, 0 }
 };
 if (!host_act_keys_known(in, keys, sizeof keys / sizeof keys[0], cx)) return;
 cx->act.path = host_act_text(in, "notebook_path");
 if (!host_act_path_named(cx, "notebook_path")) return;
 cx->act.kind = WPE_HOST_ACT_CELL;
 cx->act.content = host_act_text(in, "new_source");
 cx->act.cell_id = host_act_text(in, "cell_id");
 cx->act.cell_type = host_act_text(in, "cell_type");
 cx->act.cell_mode = host_act_text(in, "edit_mode");
}

/**
 * host_cell_source - The text of a notebook cell's "source", whole.
 * @cell: one element of the notebook's "cells".
 *
 * A notebook file holds a cell's source as one string or as a list of strings (the lines).
 * Return: the malloc'd text ("" for a cell with none), or NULL when memory is short.
 */
static char *host_cell_source(struct json_object *cell, int *has_nul)
{
 struct json_object *src, *line;
 size_t i, n, total = 0;
 char *text, *at;
 *has_nul = 0;
 if (!json_object_object_get_ex(cell, "source", &src)) return strdup("");
 if (json_object_is_type(src, json_type_string)) {
  *has_nul = (size_t)json_object_get_string_len(src) != strlen(json_object_get_string(src));
  return strdup(json_object_get_string(src));
 }
 if (!json_object_is_type(src, json_type_array)) return strdup("");
 n = json_object_array_length(src);
 for (i = 0; i < n; i++) {
  line = json_object_array_get_idx(src, i);
  if (!line || !json_object_is_type(line, json_type_string)) continue;
  total += strlen(json_object_get_string(line));
  if ((size_t)json_object_get_string_len(line) != strlen(json_object_get_string(line))) *has_nul = 1;
 }
 text = malloc(total + 1);
 if (!text) return NULL;
 at = text;
 for (i = 0; i < n; i++) {
  line = json_object_array_get_idx(src, i);
  if (!line || !json_object_is_type(line, json_type_string)) continue;
  total = strlen(json_object_get_string(line));
  memcpy(at, json_object_get_string(line), total);
  at += total;
 }
 *at = '\0';
 return text;
}

/**
 * host_cell_find - The cell a NotebookEdit names: by its id, else as `cell-N` for the Nth (from 0).
 * @cells: the notebook's list of cells; @id: what the request named.
 * Return: the cell, or NULL when none has that id.
 */
static struct json_object *host_cell_find(struct json_object *cells, const char *id)
{
 size_t i, n = json_object_array_length(cells);
 struct json_object *cell, *cid;
 char *end;
 unsigned long at;
 for (i = 0; i < n; i++) {
  cell = json_object_array_get_idx(cells, i);
  if (cell && json_object_object_get_ex(cell, "id", &cid) && json_object_is_type(cid, json_type_string) &&
      !strcmp(json_object_get_string(cid), id))
   return cell;
 }
 if (strncmp(id, "cell-", 5) != 0 || !id[5]) return NULL;
 at = strtoul(id + 5, &end, 10);
 if (*end || at >= n) return NULL;
 return json_object_array_get_idx(cells, at);
}

/**
 * wpe_host_notebook_cell - What the cell a NotebookEdit names holds now, from the notebook's text.
 * @json: the notebook file's text; @cell_id: the cell the request names, or NULL;
 * @type: receives the cell's type (malloc'd, "code" or "markdown" as the file says);
 * @source: receives the cell's source (malloc'd); @why/@whysz: receive the sentence of a failure.
 *
 * What the user gets: the approval of a NotebookEdit can show the text the cell holds now beside the
 * text that replaces it, as a file's old and new text are shown.
 * Return: 1 with @type and @source, 0 with the reason in @why (not a notebook, no such cell).
 */
int wpe_host_notebook_cell(const char *json, const char *cell_id, char **type, char **source,
                           char *why, size_t whysz)
{
 struct json_tokener *tok = json_tokener_new();
 struct json_object *root, *cells, *cell, *ty;
 int found = 0, has_nul = 0;
 *type = NULL;
 *source = NULL;
 root = tok ? json_tokener_parse_ex(tok, json, (int)strlen(json)) : NULL;
 if (tok && (!root || json_tokener_get_error(tok) != json_tokener_success)) {
  if (root) json_object_put(root);
  root = NULL;
 }
 if (tok) json_tokener_free(tok);
 if (!root || !json_object_object_get_ex(root, "cells", &cells) ||
     !json_object_is_type(cells, json_type_array)) {
  (void)wpe_fmt_shown(why, whysz, "the file is not a notebook the editor can read");
 } else if (!cell_id || !cell_id[0]) {
  (void)wpe_fmt_shown(why, whysz, "the request names no cell");
 } else if (!(cell = host_cell_find(cells, cell_id))) {
  (void)wpe_fmt_shown(why, whysz, "no cell of the notebook has that id");
 } else {
  *source = host_cell_source(cell, &has_nul);
  *type = strdup(json_object_object_get_ex(cell, "cell_type", &ty) &&
                 json_object_is_type(ty, json_type_string) ? json_object_get_string(ty) : "");
  found = *source && *type && !has_nul;
  if (has_nul)
   (void)wpe_fmt_shown(why, whysz, "the cell holds a NUL byte, so the change cannot be shown whole");
  else if (!found)
   (void)wpe_fmt_shown(why, whysz, "the editor is short of memory");
  if (!found) { free(*source); free(*type); *source = NULL; *type = NULL; }
 }
 if (root) json_object_put(root);
 return found;
}

/** The tools of a write the editor reads key by key: the engine's name and its reader. */
static const struct { const char *tool; host_act_reader reader; } host_act_readers[] = {
 { "Write", host_act_read_write },
 { "Edit", host_act_read_edit },
 { "MultiEdit", host_act_read_multiedit },
 { "NotebookEdit", host_act_read_notebookedit }
};

/** host_act_reader_of - The reader of a tool's input, NULL for a tool that has none. */
static host_act_reader host_act_reader_of(const char *tool)
{
 size_t i;
 for (i = 0; i < sizeof host_act_readers / sizeof host_act_readers[0]; i++)
  if (!strcmp(tool, host_act_readers[i].tool)) return host_act_readers[i].reader;
 return NULL;
}

/** host_act_whole_of - The input of a tool with no reader as JSON text, NULL when it is not an object. */
static const char *host_act_whole_of(struct json_object *in)
{
 int flags = JSON_C_TO_STRING_PRETTY;
#ifdef JSON_C_TO_STRING_NOSLASHESCAPE
 flags |= JSON_C_TO_STRING_NOSLASHESCAPE;
#endif
 if (!json_object_is_type(in, json_type_object)) return NULL;
 return json_object_to_json_string_ext(in, flags);
}

/* How deep a request of a tool with no table is searched for the places it names; a request nested
   deeper is refused, since what lies below cannot be judged. */
#define HOST_ACT_PLACE_DEPTH_MAX 6

/* The scheme of a URL that names a file, in lower case, and its colon. */
#define HOST_FILE_SCHEME "file"
#define HOST_FILE_MARK "file:"
/* The only host a file: URL may name, and how many slashes open a host (`file://host/path`) or leave it
   empty (`file:///path`; more slashes only repeat the root). */
#define HOST_FILE_LOCAL_HOST "localhost"
#define HOST_URL_SLASHES_HOST 2
#define HOST_URL_SLASHES_EMPTY_HOST 3
/* Where the bytes a URL parser drops or turns into something else end: a byte up to a space is a
   control byte or a blank, and DEL is one too. */
#define HOST_BYTE_BLANK_MAX 0x20
#define HOST_BYTE_DEL 0x7f
/* The bytes a tool reads in different ways inside a file: URL's path: an escape, a backslash (a
   slash to some parsers), the start of a query or of a fragment. */
#define HOST_URL_UNPLAIN_MARKS "%\\?#"
/* The punctuation that can be part of a file name or a path; every byte from here up is a byte of a
   UTF-8 character, which is a part of a name too. */
#define HOST_NAME_PUNCT "._+-~/\\"
#define HOST_BYTE_NON_ASCII 0x80
/* The bytes a pattern of a tool that expands one (a Glob, a shell) reads as a wildcard, a set, a choice
   or a group, and the component that climbs to the folder above. */
#define HOST_PATTERN_MAGIC "*?[{("
#define HOST_DOTDOT ".."

/** host_ascii_lower - The lower case of an ASCII letter, any other byte as it is (the locale plays no part). */
static int host_ascii_lower(int c)
{
 if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
 return c;
}

/** host_starts_with_ci - Does the text start with @word (given in lower case), whatever its letter case? */
static int host_starts_with_ci(const char *s, const char *word)
{
 for (; *word; s++, word++)
  if (host_ascii_lower((unsigned char)*s) != (unsigned char)*word) return 0;
 return 1;
}

/** host_equals_ci - Is the first @n bytes of the text exactly @word (in lower case), whatever its letter case? */
static int host_equals_ci(const char *s, size_t n, const char *word)
{
 return strlen(word) == n && host_starts_with_ci(s, word);
}

/** host_is_scheme_byte - Can this byte be inside a URL scheme (a letter, a digit, `+`, `-`, `.`)? */
static int host_is_scheme_byte(int c)
{
 int lower = host_ascii_lower(c);
 if (lower >= 'a' && lower <= 'z') return 1;
 if (c >= '0' && c <= '9') return 1;
 return c == '+' || c == '-' || c == '.';
}

/** host_scheme_len - How many bytes of the text are a URL scheme (a letter, then scheme bytes), 0 for none. */
static size_t host_scheme_len(const char *s)
{
 size_t n = 0;
 int lower = host_ascii_lower((unsigned char)s[0]);
 if (lower < 'a' || lower > 'z') return 0;
 while (host_is_scheme_byte((unsigned char)s[n])) n++;
 return n;
}

/** host_is_url_deleted_byte - Is this a byte a URL parser deletes wherever it lies (a tab, a line feed, a carriage return)? */
static int host_is_url_deleted_byte(int c)
{
 return c == '\t' || c == '\n' || c == '\r';
}

/**
 * host_file_mark_end - Does a `file:` start here, as a URL parser reads it, and where does it end?
 * @p: a byte of a string of the request.
 *
 * What the user gets: `fi<tab>le:///etc/x` is the same URL as `file:///etc/x` to Node and to every
 * parser that follows the WHATWG URL standard, which deletes tabs and line breaks before it reads the
 * scheme, so it is judged as the file it opens and not let through as a plain name inside the
 * workspace.  Any letter case.
 * Return: the byte after the colon, or NULL when no `file:` starts at @p.
 */
static const char *host_file_mark_end(const char *p)
{
 const char *word = HOST_FILE_MARK;
 if (host_ascii_lower((unsigned char)*p) != (unsigned char)*word) return NULL;
 for (; *word; p++) {
  if (host_is_url_deleted_byte((unsigned char)*p)) continue;
  if (host_ascii_lower((unsigned char)*p) != (unsigned char)*word) return NULL;
  word++;
 }
 return p;
}

/**
 * host_holds_file_mark - Does the text hold `file:` anywhere, in any letter case?
 * @s: a string of the request.
 */
static int host_holds_file_mark(const char *s)
{
 for (; *s; s++)
  if (host_file_mark_end(s)) return 1;
 return 0;
}

/**
 * host_text_is_web_address - Is this text a web address, which names no place of this machine?
 * @s: a string of the request.
 *
 * A web address starts with a scheme and `://` (`https://example.org/a/b`), the scheme is not `file`,
 * and the text holds no `..` and no `file:` inside, so a path written with a `://` in it
 * (`/etc/cron.d/a://b`, `x://../../out/y`) or a URL that carries a file URL (`jar:file:///etc/x`) is
 * still read as a place.
 * Return: 1 for a web address.
 */
static int host_text_is_web_address(const char *s)
{
 size_t n = host_scheme_len(s);
 if (n == 0 || strncmp(s + n, "://", 3) != 0) return 0;
 if (host_equals_ci(s, n, HOST_FILE_SCHEME)) return 0;
 if (strstr(s, "..")) return 0;
 return !host_holds_file_mark(s);
}

/**
 * host_text_is_place - Does this text of a request read as a place in the file system?
 * @s: a string of the request.
 *
 * A text is a place when it is not empty, is not a web address (host_text_is_web_address), and starts
 * with `/` or `~`, is `..`, or has a `/` inside; a blank or a control byte in it does not change that.
 * The test errs toward judging: a sentence that only looks like a place is judged inside the workspace
 * and passes where a file inside would, so the price of a false hit is a box, while a place that is
 * missed would be written unjudged.  A text that starts with `~` names a home folder, which cannot be
 * judged, so a request holding one is refused, never passed.  This is the literal reading of a text;
 * the readings of the `file:` URLs inside it are host_act_add_file_urls's.
 * Return: 1 for a place.
 */
static int host_text_is_place(const char *s)
{
 /* A space or a control byte does not make a text less of a place ("../my dir/x" is one):
    judging a sentence that holds a slash costs a question, missing a place costs a write. */
 if (!s[0] || host_text_is_web_address(s)) return 0;
 return s[0] == '/' || s[0] == '~' || !strcmp(s, "..") || strchr(s, '/') != NULL;
}

/**
 * host_is_name_byte - Can this byte be part of a file name or a path, so that a `file:` after it is inside a word?
 * @c: a byte of a string of the request.
 *
 * A letter, a digit, a byte of a UTF-8 character, `.`, `_`, `+`, `-`, `~`, `/` or `\`.  Any other byte
 * (a blank, a bracket, a quote, `=`, `,`, ...) ends a word, so a tool that splits a text into words
 * or picks the URLs out of it may start a URL right after it.
 * Return: 1 for a byte of a name.
 */
static int host_is_name_byte(unsigned char c)
{
 int lower = host_ascii_lower(c);
 if (c >= HOST_BYTE_NON_ASCII) return 1;
 if (lower >= 'a' && lower <= 'z') return 1;
 if (c >= '0' && c <= '9') return 1;
 return c != 0 && strchr(HOST_NAME_PUNCT, c) != NULL;
}

/**
 * host_file_url_opens - Does the `file:` at @p, which ends at @end, open a URL?
 * @text: the whole string; @start: its first byte after leading blanks and control bytes.
 *
 * A URL opens at the start of the text, right after a `:` (`jar:file:...`, whatever the body), before
 * a `/` (`see file:///etc/x`), or at the start of a word: after a byte that is no part of a name and
 * before one that is no blank, so `file://ws/a file:etc/x` holds two URLs, while `main_file:12`,
 * `dir/file:3` and the prose `the file: notes` hold none.
 * Return: 1 when a URL opens there.
 */
static int host_file_url_opens(const char *text, const char *start, const char *p, const char *end)
{
 if (p == start || *end == '/') return 1;
 if (p == text) return 0;
 if (p[-1] == ':') return 1;
 if (host_is_name_byte((unsigned char)p[-1])) return 0;
 return (unsigned char)*end > HOST_BYTE_BLANK_MAX;
}

/**
 * host_file_url_body - Find the next `file:` URL in a text, and give what follows its colon.
 * @text: the whole string; @from: where to look, the text itself or the bytes after an opening.
 *
 * The one place that decides where a file: URL opens, for the places a tool reads and for the three
 * path keys: at `file:` in any letter case where host_file_url_opens says so.  A tab or line break
 * inside `file:` does not hide it (host_file_mark_end).
 * Return: the bytes after the colon, which run to the end of the text, or NULL when there is no more.
 */
static const char *host_file_url_body(const char *text, const char *from)
{
 const char *start = text;
 const char *p;
 while (*start && (unsigned char)*start <= HOST_BYTE_BLANK_MAX) start++;
 for (p = from; *p; p++) {
  const char *end = host_file_mark_end(p);
  if (end && host_file_url_opens(text, start, p, end)) return end;
 }
 return NULL;
}

/** What a file: URL's body is: a place to judge, no place at all, a file on another host, or no plain path. */
enum host_url_verdict { HOST_URL_PLACE, HOST_URL_EMPTY, HOST_URL_OTHER_HOST, HOST_URL_NOT_PLAIN };

/** host_is_unplain_byte - Is this byte one a URL parser reads in a way other than a file name's own? */
static int host_is_unplain_byte(unsigned char c)
{
 if (c < HOST_BYTE_BLANK_MAX || c == HOST_BYTE_DEL) return 1;
 return c != 0 && strchr(HOST_URL_UNPLAIN_MARKS, c) != NULL;
}

/**
 * host_ends_with_blank - Does the path end in a blank, which a URL parser cuts off?
 * @p: the path.
 *
 * What the user gets: `file:///ws/.. ` is the folder above the workspace to Node, which drops the
 * blanks at the end of a URL, while the bytes as written name a file `.. ` inside it; such a URL is
 * refused instead of passed as the wrong place.
 * Return: 1 when the last byte is a blank or a control byte.
 */
static int host_ends_with_blank(const char *p)
{
 size_t n = strlen(p);
 return n > 0 && (unsigned char)p[n - 1] <= HOST_BYTE_BLANK_MAX;
}

/** host_starts_dotdot_component - Is the component at @p exactly `..`? */
static int host_starts_dotdot_component(const char *p)
{
 return p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0');
}

/**
 * host_url_path_is_plain - Is this absolute path one every URL parser opens as the same file?
 * @p: the path, starting at its first `/`.
 *
 * It holds no `..` component and none of the bytes a parser reads in its own way (an escape, a
 * backslash, a query or fragment mark, a control byte), and it does not end in a blank, so the file
 * the editor judges is the file Node, Python, Java or the kernel open.
 * Return: 1 when plain.
 */
static int host_url_path_is_plain(const char *p)
{
 if (host_ends_with_blank(p)) return 0;
 for (; *p; p++) {
  if (host_is_unplain_byte((unsigned char)*p)) return 0;
  if (*p == '/' && host_starts_dotdot_component(p + 1)) return 0;
 }
 return 1;
}

/**
 * host_file_url_local_path - The path of a URL written `file://<host>...`, when the host is this machine.
 * @rest: what follows the two slashes; @path: receives the path, a suffix of @rest.
 * Return: HOST_URL_PLACE, HOST_URL_OTHER_HOST for any host but `localhost` (in any letter case, whole),
 * or HOST_URL_NOT_PLAIN when no path follows the host.
 */
static enum host_url_verdict host_file_url_local_path(const char *rest, const char **path)
{
 size_t host_len = strcspn(rest, "/");
 if (!rest[0]) return HOST_URL_NOT_PLAIN;
 if (!host_equals_ci(rest, host_len, HOST_FILE_LOCAL_HOST)) return HOST_URL_OTHER_HOST;
 if (!rest[host_len]) return HOST_URL_NOT_PLAIN;
 *path = rest + host_len;
 return HOST_URL_PLACE;
}

/**
 * host_file_url_path - Which file a file: URL opens, when it can be said without doubt.
 * @body: what follows `file:`; @path: receives the place, a suffix of @body, so nothing is allocated.
 *
 * Only a plain absolute path is judged: `file:/P`, `file:///P` (and more slashes) and
 * `file://localhost/P`.  Any other spelling is refused, because tools read it in different ways
 * (`file:etc/x` is `/etc/x` to Node and a file of the working folder to Python): another host, no path,
 * a relative body, a `..` component, a `%` escape, a backslash, a `?` or `#`, a control byte.
 * Return: HOST_URL_PLACE, HOST_URL_EMPTY for `file:` alone (no place), HOST_URL_OTHER_HOST or
 * HOST_URL_NOT_PLAIN.
 */
static enum host_url_verdict host_file_url_path(const char *body, const char **path)
{
 size_t slashes = strspn(body, "/");
 enum host_url_verdict verdict = HOST_URL_PLACE;
 if (!body[0]) return HOST_URL_EMPTY;
 if (slashes == 0) return HOST_URL_NOT_PLAIN;
 *path = body;
 if (slashes == HOST_URL_SLASHES_HOST) verdict = host_file_url_local_path(body + slashes, path);
 else if (slashes >= HOST_URL_SLASHES_EMPTY_HOST) *path = body + HOST_URL_SLASHES_HOST;
 if (verdict != HOST_URL_PLACE) return verdict;
 if (!host_url_path_is_plain(*path)) return HOST_URL_NOT_PLAIN;
 return HOST_URL_PLACE;
}

/**
 * host_place_climbs_after_magic - Does this place climb with `..` after a wildcard, a set or a choice?
 * @place: a place of the request.
 *
 * What the user gets: a tool that expands a pattern reaches the folder above the workspace from
 * `**`/`..`/x (`**` matching no folder), `{..,a}/x` or `*`/`..` through a link, while the text as
 * written folds to a name inside it; the editor cannot say which folder such a pattern ends in, so it
 * is refused, never judged as the name it folds to.
 * Return: 1 when `..` follows the first pattern byte.
 */
static int host_place_climbs_after_magic(const char *place)
{
 size_t magic = strcspn(place, HOST_PATTERN_MAGIC);
 if (!place[magic]) return 0;
 return strstr(place + magic, HOST_DOTDOT) != NULL;
}

/** host_act_add_place - Keep one more place the request names, or refuse it when it names too many. */
static void host_act_add_place(host_act_cx *cx, const char *place)
{
 if (host_place_climbs_after_magic(place)) {
  host_act_refuse(cx, "%s names %s, a pattern that climbs out of the folders it matches, which the editor cannot judge",
                  cx->tool, place);
  return;
 }
 if (cx->act.npaths >= WPE_HOST_ACT_PATHS_MAX) {
  host_act_refuse(cx, "%s names more than %d places, more than the editor can judge",
                  cx->tool, WPE_HOST_ACT_PATHS_MAX);
  return;
 }
 cx->act.paths[cx->act.npaths++] = place;
}

/**
 * host_act_refuse_file_url - Refuse a request for a file: URL the editor cannot judge, and say which.
 * @text: the string that holds it; @verdict: HOST_URL_OTHER_HOST or HOST_URL_NOT_PLAIN.
 *
 * What the user gets: the reason in a sentence, not a box about a file the editor could not name.
 */
static void host_act_refuse_file_url(host_act_cx *cx, const char *text, enum host_url_verdict verdict)
{
 if (verdict == HOST_URL_OTHER_HOST)
  host_act_refuse(cx, "%s names %s, a file on another host", cx->tool, text);
 else
  host_act_refuse(cx, "%s names %s, a file: URL that is not a plain absolute path, which tools read in different ways",
                  cx->tool, text);
}

/**
 * host_act_add_cut - Keep the first @len bytes of a URL's path as one more place to judge.
 * @path: the path of a file: URL; @len: where a tool may cut it.
 *
 * The copy belongs to the act and is given back by host_act_free.  Past the limit of places, or when
 * no copy can be made, the request is refused, never passed with a place left out.
 */
static void host_act_add_cut(host_act_cx *cx, const char *path, size_t len)
{
 char *cut;
 if (cx->act.npaths >= WPE_HOST_ACT_PATHS_MAX) {
  host_act_add_place(cx, path);
  return;
 }
 cut = strndup(path, len);
 if (!cut) {
  host_act_refuse(cx, "%s names a place the editor could not hold to judge", cx->tool);
  return;
 }
 cx->cuts[cx->ncuts++] = cut;
 host_act_add_place(cx, cut);
}

/**
 * host_span_is_place - Do these @len bytes, as a text of their own, read as a place (host_text_is_place)?
 * Return: 1 for a place, 0 for none, -1 when no copy could be made to tell.
 */
static int host_span_is_place(const char *s, size_t len)
{
 char *copy = strndup(s, len);
 int place;
 if (!copy) return -1;
 place = host_text_is_place(copy);
 free(copy);
 return place;
}

/* The UTF-8 spellings of the blanks a trim cuts beyond the ASCII ones, the union of what JavaScript's
   trim() and Python's strip() cut: next line, no-break space, ogham space mark, Mongolian vowel
   separator, en quad to hair space, line and paragraph separators, narrow no-break space, medium
   mathematical space, ideographic space and the byte order mark. */
static const char *const host_wide_blanks[] = {
 "\xc2\x85", "\xc2\xa0", "\xe1\x9a\x80", "\xe1\xa0\x8e",
 "\xe2\x80\x80", "\xe2\x80\x81", "\xe2\x80\x82", "\xe2\x80\x83", "\xe2\x80\x84", "\xe2\x80\x85",
 "\xe2\x80\x86", "\xe2\x80\x87", "\xe2\x80\x88", "\xe2\x80\x89", "\xe2\x80\x8a",
 "\xe2\x80\xa8", "\xe2\x80\xa9", "\xe2\x80\xaf", "\xe2\x81\x9f", "\xe3\x80\x80", "\xef\xbb\xbf"
};
#define HOST_WIDE_BLANKS_N (sizeof host_wide_blanks / sizeof host_wide_blanks[0])

/**
 * host_blank_len_at - How many bytes the blank at the start of @s takes, for a trim.
 * @s: a text.
 * Return: 1 for a blank or a control byte, the length of a wide blank's UTF-8 spelling
 * (host_wide_blanks), 0 for anything else and at the end of the text.
 */
static size_t host_blank_len_at(const char *s)
{
 size_t i, n;
 if (!*s) return 0;
 if ((unsigned char)*s <= HOST_BYTE_BLANK_MAX) return 1;
 for (i = 0; i < HOST_WIDE_BLANKS_N; i++) {
  n = strlen(host_wide_blanks[i]);
  if (!strncmp(s, host_wide_blanks[i], n)) return n;
 }
 return 0;
}

/**
 * host_blank_len_before - How many bytes the blank that ends the first @len bytes of @s takes.
 * @s: a text; @len: how much of it is looked at.
 * Return: as host_blank_len_at, for the blank that ends at @s[@len].
 */
static size_t host_blank_len_before(const char *s, size_t len)
{
 size_t i, n;
 if (len == 0) return 0;
 if ((unsigned char)s[len - 1] <= HOST_BYTE_BLANK_MAX) return 1;
 for (i = 0; i < HOST_WIDE_BLANKS_N; i++) {
  n = strlen(host_wide_blanks[i]);
  if (n <= len && !memcmp(s + len - n, host_wide_blanks[i], n)) return n;
 }
 return 0;
}

/**
 * host_act_add_trimmed - Keep the place a text names once the blanks around it are cut off.
 * @text: a string of the request, its literal reading kept already.
 *
 * What the user gets: a tool that trims its fields reaches `/etc/x` from ` /etc/x` and the folder
 * above from `..  `, while the text as written is a name inside the workspace; that reading is judged
 * too, so it is asked about at auto.  Blanks, control bytes and the wide blanks a JavaScript or Python
 * trim also cuts (a no-break space, an ideographic space) are cut, as a trim does.
 */
static void host_act_add_trimmed(host_act_cx *cx, const char *text)
{
 const char *start = text;
 size_t len, cut;
 int place;
 if (cx->act.kind == WPE_HOST_ACT_UNREADABLE) return;
 while ((cut = host_blank_len_at(start)) > 0) start += cut;
 len = strlen(start);
 while ((cut = host_blank_len_before(start, len)) > 0) len -= cut;
 if (len == 0 || (start == text && !start[len])) return;
 if (!start[len]) {
  if (host_text_is_place(start)) host_act_add_place(cx, start);
  return;
 }
 place = host_span_is_place(start, len);
 if (place < 0) host_act_refuse(cx, "%s names a place the editor could not hold to judge", cx->tool);
 else if (place) host_act_add_cut(cx, start, len);
}

/**
 * host_act_add_url_cuts - Keep every place a tool that cuts a file: URL's path short may open.
 * @path: the path of a file: URL, judged whole already.
 *
 * What the user gets: a tool that takes a URL as a word, or a jar entry up to its `!`, opens the path
 * up to the first byte that is no part of a name (`file:///ws/link and more` opens `/ws/link`,
 * `jar:file:///ws/link!/a` opens `/ws/link`).  Each such cut is judged too, so a link in the
 * workspace to a folder beyond, or a `..` cut short (`file:///ws/.. x`), is asked about at auto.
 */
static void host_act_add_url_cuts(host_act_cx *cx, const char *path)
{
 size_t i;
 for (i = 1; path[i] && cx->act.kind != WPE_HOST_ACT_UNREADABLE; i++) {
  if (host_is_name_byte((unsigned char)path[i])) continue;
  if (!host_is_name_byte((unsigned char)path[i - 1])) continue;
  host_act_add_cut(cx, path, i);
 }
}

/**
 * host_act_add_url_place - Keep the path of one file: URL: whole, as a URL parser opens it, and every cut of it.
 * @path: the plain absolute path host_file_url_path gave.
 */
static void host_act_add_url_place(host_act_cx *cx, const char *path)
{
 host_act_add_place(cx, path);
 host_act_add_url_cuts(cx, path);
}

/**
 * host_act_add_file_urls - Keep the file every `file:` URL inside a text opens, or refuse the request.
 * @text: a string of the request.
 *
 * What the user gets: a tool that opens `file:///etc/x` is judged as the file it will open, so the
 * place beyond the workspace is asked about at every dial, and a URL the editor cannot place is
 * refused with its reason, never passed unjudged.
 */
static void host_act_add_file_urls(host_act_cx *cx, const char *text)
{
 const char *body = host_file_url_body(text, text);
 while (body && cx->act.kind != WPE_HOST_ACT_UNREADABLE) {
  const char *path = NULL;
  enum host_url_verdict verdict = host_file_url_path(body, &path);
  if (verdict == HOST_URL_PLACE) host_act_add_url_place(cx, path);
  else if (verdict != HOST_URL_EMPTY) host_act_refuse_file_url(cx, text, verdict);
  body = host_file_url_body(text, body);
 }
}

/**
 * host_act_add_text - Keep every place a text of the request names: the one it spells and the files its URLs open.
 * @v: a JSON string of the request.
 *
 * The one place that reads the places of a string.  A `file:` text has two readings, the path it is
 * literally (a tool that takes a path) and the file its URL opens (a tool that takes a URL); the
 * editor does not know which one the tool takes, so it judges both, and the text without the blanks
 * around it (host_act_add_trimmed) for a tool that trims.  A text with a NUL inside is
 * refused: the place judged would be cut where the engine's is not.
 */
static void host_act_add_text(host_act_cx *cx, struct json_object *v)
{
 const char *text = json_object_get_string(v);
 if ((size_t)json_object_get_string_len(v) != strlen(text)) {
  host_act_refuse_shape(cx, "input");
  return;
 }
 if (host_text_is_place(text)) host_act_add_place(cx, text);
 host_act_add_trimmed(cx, text);
 host_act_add_file_urls(cx, text);
}

/**
 * host_act_collect_value - Keep every place a value of the request holds, whatever its key.
 * @v: the value; @depth: how far down it lies.
 *
 * A string is read by host_act_add_text, an array and an object are searched element by element.
 */
static void host_act_collect_value(host_act_cx *cx, struct json_object *v, int depth)
{
 if (cx->act.kind == WPE_HOST_ACT_UNREADABLE) return;
 if (depth > HOST_ACT_PLACE_DEPTH_MAX) {
  host_act_refuse(cx, "%s nests its fields deeper than the editor can judge", cx->tool);
  return;
 }
 if (json_object_is_type(v, json_type_string)) {
  host_act_add_text(cx, v);
 } else if (json_object_is_type(v, json_type_array)) {
  size_t i, n = json_object_array_length(v);
  for (i = 0; i < n; i++) host_act_collect_value(cx, json_object_array_get_idx(v, i), depth + 1);
 } else if (json_object_is_type(v, json_type_object)) {
  json_object_object_foreach(v, name, member) {
   (void)name;
   host_act_collect_value(cx, member, depth + 1);
  }
 }
}

/** host_act_is_path_key - Is this one of the three keys a file is named under (file_path, path, notebook_path)? */
static int host_act_is_path_key(const char *name)
{
 size_t i;
 for (i = 0; i < HOST_PATH_KEYS_N; i++)
  if (!strcmp(name, host_path_keys[i])) return 1;
 return 0;
}

/**
 * host_act_path_keys_plain - Refuse a request that names a file: URL where a path belongs.
 * @in: the input object of any tool; @cx: receives the refusal.
 *
 * What the user gets: under `file_path`, `path` or `notebook_path` a tool takes a plain path, never a
 * URL, so a `file:` text there is not read as a file it might open: the request is refused with the
 * key named, for a write, a read and a tool the editor does not know alike.  All three keys are
 * tested, not the first one present.  A real folder called `file:` under one of them is refused too.
 * Return: 1 when no path key holds one, else 0 with the act refused.
 */
static int host_act_path_keys_plain(struct json_object *in, host_act_cx *cx)
{
 struct json_object *p;
 size_t i;
 if (!json_object_is_type(in, json_type_object)) return 1;
 for (i = 0; i < HOST_PATH_KEYS_N; i++) {
  if (!json_object_object_get_ex(in, host_path_keys[i], &p) || !json_object_is_type(p, json_type_string)) continue;
  if (!host_file_url_body(json_object_get_string(p), json_object_get_string(p))) continue;
  host_act_refuse(cx, "%s names %s under %s, a file: URL where a path belongs",
                  cx->tool, json_object_get_string(p), host_path_keys[i]);
  return 0;
 }
 return 1;
}

/* The keys of the engine's read tools that hold what a search looks for, not a place: a Grep pattern
   and its file filter, the names LS leaves out.  A Glob pattern is a place and is judged. */
static const struct { const char *tool, *key; } host_search_keys[] = {
 { "Grep", "pattern" }, { "Grep", "glob" }, { "LS", "ignore" }
};

/**
 * host_key_holds_no_place - Does this key of this tool hold what a search looks for, never a place?
 * @tool: the engine's tool; @key: a key of its input.
 *
 * What the user gets: a search inside the workspace is not asked about because its pattern is
 * spelled like a path (`/api/`, `~`), while every other key of a read is judged as a place.
 * Return: 1 for a key that is no place.
 */
static int host_key_holds_no_place(const char *tool, const char *key)
{
 size_t i;
 for (i = 0; i < sizeof host_search_keys / sizeof host_search_keys[0]; i++)
  if (!strcmp(tool, host_search_keys[i].tool) && !strcmp(key, host_search_keys[i].key)) return 1;
 return 0;
}

/* The keys of the engine's read tools whose relative pattern is matched below the tool's `path`, not
   below the folder the engine runs in: a Glob's pattern. */
static const struct { const char *tool, *key; } host_rooted_patterns[] = {
 { "Glob", "pattern" }
};

/** host_pattern_key_of - The key of @tool whose pattern is matched below its path, or NULL. */
static const char *host_pattern_key_of(const char *tool)
{
 size_t i;
 for (i = 0; i < sizeof host_rooted_patterns / sizeof host_rooted_patterns[0]; i++)
  if (!strcmp(tool, host_rooted_patterns[i].tool)) return host_rooted_patterns[i].key;
 return NULL;
}

/**
 * host_act_add_pattern_under_path - Keep the place a relative pattern names below the tool's own path.
 * @in: the input object; @cx: receives the place, or the refusal.
 *
 * What the user gets: a Glob of `link/*` under `path` `sub` reads `sub/link/*`, and when `sub/link` is a
 * link to a folder beyond the workspace that place is asked about at auto, while the pattern alone
 * names `link/*` below the workspace, which may not exist.  The joined place belongs to the act and is
 * given back by host_act_free; when no copy can be made the request is refused.
 */
static void host_act_add_pattern_under_path(struct json_object *in, host_act_cx *cx)
{
 const char *key = host_pattern_key_of(cx->tool);
 struct json_object *p, *q;
 const char *path, *pattern;
 char *joined;
 if (!key || cx->act.kind == WPE_HOST_ACT_UNREADABLE) return;
 if (!json_object_object_get_ex(in, "path", &p) || !json_object_is_type(p, json_type_string)) return;
 if (!json_object_object_get_ex(in, key, &q) || !json_object_is_type(q, json_type_string)) return;
 path = json_object_get_string(p);
 pattern = json_object_get_string(q);
 if (!path[0] || !host_text_is_place(pattern) || pattern[0] == '/' || pattern[0] == '~') return;
 if (cx->act.npaths >= WPE_HOST_ACT_PATHS_MAX) {
  host_act_add_place(cx, pattern);      /* past the limit: refused with the reason */
  return;
 }
 joined = wpe_fmt_dup("%s/%s", path, pattern);
 if (!joined) {
  host_act_refuse(cx, "%s names a place the editor could not hold to judge", cx->tool);
  return;
 }
 cx->cuts[cx->ncuts++] = joined;
 host_act_add_place(cx, joined);
}

/**
 * host_act_add_path_key - Keep the place a path key names: as written, and without blanks around it.
 * @path: the text of `file_path`, `path` or `notebook_path` of a tool with no table.
 */
static void host_act_add_path_key(host_act_cx *cx, const char *path)
{
 host_act_add_place(cx, path);
 host_act_add_trimmed(cx, path);
}

/**
 * host_act_collect_paths - Keep every place the input of a tool with no table names, under any key.
 * @in: the input object; @cx: receives the places (npaths of them), or the refusal.
 *
 * What the user gets: a request that names a file in one key and another file in a second key is
 * judged on both, so the one beyond the workspace is not hidden behind the one inside it.  The same
 * for a place under a key the editor has no name for (`destination`, `target`), an array of places
 * (`path: ["../out/x"]`) and a place inside a nested object: each is judged like a path, so a tool
 * the editor does not know cannot reach beyond the workspace at `auto` unjudged.  A request that names
 * more places than can be judged, or nests them deeper than can be searched, is refused.  The three
 * path keys come first, in their order, whatever they hold, so the place that decided a request before
 * still decides it.  What a search looks for (host_key_holds_no_place) is not collected, and a Glob's
 * relative pattern is judged below its path too (host_act_add_pattern_under_path).
 */
static void host_act_collect_paths(struct json_object *in, host_act_cx *cx)
{
 struct json_object *p;
 size_t i;
 cx->act.npaths = 0;
 if (!json_object_is_type(in, json_type_object)) return;
 for (i = 0; i < HOST_PATH_KEYS_N; i++)
  if (json_object_object_get_ex(in, host_path_keys[i], &p) && json_object_is_type(p, json_type_string))
   host_act_add_path_key(cx, json_object_get_string(p));
 json_object_object_foreach(in, name, value) {
  if (host_act_is_path_key(name) && json_object_is_type(value, json_type_string)) continue;
  if (host_key_holds_no_place(cx->tool, name)) continue;
  host_act_collect_value(cx, value, 1);
 }
 host_act_add_pattern_under_path(in, cx);
}

/**
 * host_act_field_text - A field's value as the text its row shows.
 * @v: the value; a string is shown as it is, anything else as JSON (a number, a flag, a list).
 */
static const char *host_act_field_text(struct json_object *v)
{
 int flags = JSON_C_TO_STRING_PLAIN;
#ifdef JSON_C_TO_STRING_NOSLASHESCAPE
 flags |= JSON_C_TO_STRING_NOSLASHESCAPE;
#endif
 if (json_object_is_type(v, json_type_string)) return json_object_get_string(v);
 return json_object_to_json_string_ext(v, flags);
}

/** host_act_fields_make - Room for @n fields of the act, or the act refused when memory is short. */
static int host_act_fields_make(host_act_cx *cx, size_t n)
{
 cx->fields = calloc(n ? n : 1, sizeof *cx->fields);
 if (!cx->fields) {
  host_act_refuse_shape(cx, "input");
  return 0;
 }
 cx->act.fields = cx->fields;
 return 1;
}

/**
 * host_act_fields_of_table - Take the fields of a request whose keys are checked, in the table's order.
 *
 * The first key of the table is the tool's main one (command, url, query), so it is the first row.
 */
static void host_act_fields_of_table(struct json_object *in, host_act_cx *cx, const host_act_key *keys, size_t n)
{
 size_t i;
 struct json_object *v;
 if (!host_act_fields_make(cx, n)) return;
 for (i = 0; i < n; i++) {
  if (!json_object_object_get_ex(in, keys[i].name, &v)) continue;
  cx->fields[cx->act.nfields].name = keys[i].name;
  cx->fields[cx->act.nfields].text = host_act_field_text(v);
  cx->act.nfields++;
 }
}

/**
 * host_act_fields_of_input - Take every field of a request the editor has no table for, in the engine's order.
 *
 * A text with a NUL inside is refused: its row would end where the engine's text goes on.
 */
static void host_act_fields_of_input(struct json_object *in, host_act_cx *cx)
{
 if (!host_act_fields_make(cx, json_object_object_length(in))) return;
 json_object_object_foreach(in, name, value) {
  if (json_object_is_type(value, json_type_string) &&
      (size_t)json_object_get_string_len(value) != strlen(json_object_get_string(value))) {
   host_act_refuse_shape(cx, name);
   return;
  }
  cx->fields[cx->act.nfields].name = name;
  cx->fields[cx->act.nfields].text = host_act_field_text(value);
  cx->act.nfields++;
 }
}

/** The keys of the engine's Bash: the command first, then what else it may carry.  Any other key is refused. */
static const host_act_key host_bash_keys[] = {
 { "command", json_type_string, 1 }, { "description", json_type_string, 0 },
 { "run_in_background", json_type_boolean, 0 }, { "timeout", json_type_int, 0 },
 { "dangerouslyDisableSandbox", json_type_boolean, 0 }
};
/** The keys of the engine's WebFetch. */
static const host_act_key host_webfetch_keys[] = {
 { "url", json_type_string, 1, HOST_KEY_WEB_ADDRESS }, { "prompt", json_type_string, 0 }
};
/** The keys of the engine's WebSearch. */
static const host_act_key host_websearch_keys[] = {
 { "query", json_type_string, 1 }, { "allowed_domains", json_type_array, 0 },
 { "blocked_domains", json_type_array, 0 }
};

/** The tools that name no file and are read key by key: the engine's name and the table of its keys. */
static const struct { const char *tool; const host_act_key *keys; size_t n; } host_command_tables[] = {
 { "Bash", host_bash_keys, sizeof host_bash_keys / sizeof host_bash_keys[0] },
 { "WebFetch", host_webfetch_keys, sizeof host_webfetch_keys / sizeof host_webfetch_keys[0] },
 { "WebSearch", host_websearch_keys, sizeof host_websearch_keys / sizeof host_websearch_keys[0] }
};

/**
 * host_act_web_keys_plain - Refuse a request that names a file: URL where a web address belongs.
 * @in: the input, its keys already checked against @keys; @cx: receives the refusal.
 *
 * What the user gets: WebFetch fetches web addresses, and the editor judges no place for it, so a
 * `file:///etc/x` given as its url would read a file nobody judged.  It is refused with the key named,
 * at every dial, by the same test that finds a file: URL anywhere else (host_file_url_body).
 * Return: 1 when no web key holds one, else 0 with the act refused.
 */
static int host_act_web_keys_plain(struct json_object *in, host_act_cx *cx, const host_act_key *keys, size_t n)
{
 struct json_object *v;
 const char *text;
 size_t i;
 for (i = 0; i < n; i++) {
  if (keys[i].what != HOST_KEY_WEB_ADDRESS || !json_object_object_get_ex(in, keys[i].name, &v)) continue;
  text = json_object_get_string(v);
  if (!host_file_url_body(text, text)) continue;
  host_act_refuse(cx, "%s names %s under %s, a file: URL where a web address belongs", cx->tool, text, keys[i].name);
  return 0;
 }
 return 1;
}

/** host_act_read_command - A tool with no path and a table (Bash, WebFetch, WebSearch): every key, or a refusal. */
static void host_act_read_command(struct json_object *in, host_act_cx *cx, const host_act_key *keys, size_t n)
{
 if (!host_act_keys_known(in, keys, n, cx)) return;
 if (!host_act_web_keys_plain(in, cx, keys, n)) return;
 host_act_fields_of_table(in, cx, keys, n);
}

/**
 * host_act_read_other - A tool the editor has no table for: all its fields and every place it names.
 *
 * The request must be an object.  Its fields are all shown (a tool is never asked with an empty
 * argument), and a place under any key is judged like a path (host_act_collect_paths).
 */
static void host_act_read_other(struct json_object *in, host_act_cx *cx)
{
 if (!json_object_is_type(in, json_type_object)) {
  host_act_refuse_shape(cx, "input");
  return;
 }
 cx->act.whole = host_act_whole_of(in);
 host_act_fields_of_input(in, cx);
 host_act_collect_paths(in, cx);
}

/**
 * host_act_read - Read a permission request's input whole, before anyone is asked.
 * @tool: the engine's tool; @in: its input object; @cx: receives the act (the caller starts it empty and
 * ends it with host_act_free).
 *
 * What the user gets: what the engine asks about is known by every key it carries, so what the user
 * approves is the request itself and not a field of it.  A file edit, Bash, WebFetch and WebSearch are
 * read against a table: a key or a type the editor did not expect refuses the request, with the reason.
 * Any other tool shows all its fields and is judged on every place it names.
 */
static void host_act_read(const char *tool, struct json_object *in, host_act_cx *cx)
{
 host_act_reader reader = host_act_reader_of(tool);
 size_t i;
 cx->tool = tool;
 cx->act.kind = WPE_HOST_ACT_NONE;
 cx->act.path = host_tool_path(in);
 if (!host_act_path_keys_plain(in, cx)) return;
 if (reader) {
  reader(in, cx);
  return;
 }
 for (i = 0; i < sizeof host_command_tables / sizeof host_command_tables[0]; i++) {
  if (strcmp(tool, host_command_tables[i].tool)) continue;
  host_act_read_command(in, cx, host_command_tables[i].keys, host_command_tables[i].n);
  return;
 }
 host_act_read_other(in, cx);
}

/** host_act_free - Give back what reading an act took. */
static void host_act_free(host_act_cx *cx)
{
 int i;
 for (i = 0; i < cx->ncuts; i++) free(cx->cuts[i]);
 cx->ncuts = 0;
 free(cx->edits);
 cx->edits = NULL;
 free(cx->fields);
 cx->fields = NULL;
}

/** host_is_edit_tool - Is this one of the engine's tools that writes a file the editor reads key by key? */
static int host_is_edit_tool(const char *tool)
{
 return host_act_reader_of(tool) != NULL;
}

/**
 * host_announce_refused - Does a test stand in for "no memory" at this edit?
 * @h: the session.
 *
 * Only a test run that armed host-announce:N gets a 1: from the Nth announced edit on, so a test
 * can reach the failure of the list's growth (N=1) or of a copy of the text (N=2).
 */
static int host_announce_refused(wpe_host *h)
{
 int from = wpe_test_fault_count(WPE_TEST_FAULT_HOST_ANNOUNCE);
 if (from <= 0) return 0;
 h->announce_calls++;
 return h->announce_calls >= from;
}

static int host_meet_denial(wpe_host *h, const char *id, const char *path);
static void host_hold(wpe_host *h, const char *id, const char *path, const char *sha, int denied, int seen);

/**
 * host_announce_edit - Hold an edit tool until its result says the file was written.
 * @h: the session; @id: the tool_use id; @path: the file the tool names; @sha: the digest of the
 * whole text a Write tool carries, or NULL for a tool whose input is not the file's text.
 *
 * An edit that cannot be held (no memory) sets announce_lost, which the turn's end says in the pane.
 * The editor learns of a write when it has happened, not when the engine says it will
 * happen: the engine may ask first (the editor then copies the file) or may not.  Every
 * edit is held, however many a turn has and whatever its id: the list grows.  One that never
 * gets a result for its id (no id was given) is told when the turn's result line arrives,
 * after every permission of the turn has been answered, never at the tool_use.
 */
static void host_announce_edit(wpe_host *h, const char *id, const char *path, const char *sha)
{
 if (!path || !path[0]) return;
 if (host_meet_denial(h, id, path)) return;
 host_note_edit(h, path);
 host_hold(h, id, path, sha, HOST_DENIED_NOT, 1);
}

/**
 * host_unseen_denial - The held denial of tool id @id whose tool_use has not been read, or -1.
 * @path: the file it must also name, or NULL to match by the id alone.
 */
static int host_unseen_denial(wpe_host *h, const char *id, const char *path)
{
 int i;
 if (!id || !id[0]) return -1;
 for (i = 0; i < h->nannounced; i++) {
  struct host_announced *e = &h->announced[i];
  if (e->seen || !e->denied || !e->id || strcmp(e->id, id)) continue;
  if (path && e->path[0] && strcmp(e->path, path)) continue;
  return i;
 }
 return -1;
}

/**
 * host_meet_denial - Does a denial that came before this edit's announcement already answer it?
 * @h: the session; @id/@path: the edit the engine announces.
 * Return: 1 when it did (the held entry now counts as announced), 0 when not.
 *
 * What the user gets: an engine that sends its request before its tool_use still has the edit it
 * was refused ended, not told as written, whatever way the two spell the file: the tool id is the
 * engine's own name for the edit, so it decides, and the spelling only picks among denials that
 * share one id.
 */
static int host_meet_denial(wpe_host *h, const char *id, const char *path)
{
 int i = host_unseen_denial(h, id, path);
 if (i < 0) i = host_unseen_denial(h, id, NULL);
 if (i < 0) return 0;
 h->announced[i].seen = 1;
 return 1;
}

/**
 * host_hold - Add one entry to the held edits: copies of its id and file, the list grown as needed.
 * @h: the session; @id: the tool id or NULL; @path: the file (may be empty for an entry a denial
 * made); @sha: the digest or NULL; @denied: HOST_DENIED_*; @seen: whether the tool_use was read.
 *
 * An entry that cannot be held (no memory) sets announce_lost, which the turn's end says in the pane.
 */
static void host_hold(wpe_host *h, const char *id, const char *path, const char *sha, int denied, int seen)
{
 struct host_announced *grown;
 char *idcopy = NULL, *pathcopy;
 int refused;
 refused = host_announce_refused(h);
 if (h->nannounced >= h->announced_cap) {
  int cap = h->announced_cap ? h->announced_cap * 2 : 8;
  grown = refused ? NULL : realloc(h->announced, (size_t)cap * sizeof *grown);
  if (!grown) { h->announce_lost = 1; return; }
  h->announced = grown;
  h->announced_cap = cap;
 }
 pathcopy = refused ? NULL : strdup(path);
 if (id && id[0]) idcopy = refused ? NULL : strdup(id);
 if (!pathcopy || (id && id[0] && !idcopy)) {
  free(pathcopy); free(idcopy);
  h->announce_lost = 1;
  return;
 }
 h->announced[h->nannounced].id = idcopy;
 h->announced[h->nannounced].path = pathcopy;
 WPE_FMT_SHOWN(h->announced[h->nannounced].sha, "%s", sha ? sha : "");
 h->announced[h->nannounced].denied = denied;
 h->announced[h->nannounced].answered = denied != HOST_DENIED_NOT;
 h->announced[h->nannounced].seen = seen;
 h->nannounced++;
}

/**
 * wpe_host_edit_landing - Give the held edit of @path the digest of the text the allowed edit leaves.
 * @h: the session; @path: the file the request names; @text: the whole file as the edit leaves it.
 *
 * What the user gets: an Edit or MultiEdit the editor allowed is known by the text its box computed,
 * as a Write is by its own text, so a change of yours that lands between the engine's edit and the
 * moment its result is read is not taken for the engine's text and is kept at the next write.  The
 * first edit of that file held without a digest takes it.
 */
void wpe_host_edit_landing(wpe_host *h, const char *path, const char *text)
{
 int i;
 if (!h || !path || !text) return;
 for (i = 0; i < h->nannounced; i++) {
  if (h->announced[i].denied || h->announced[i].sha[0] || strcmp(h->announced[i].path, path)) continue;
  wpe_runhash_sha256_hex(text, strlen(text), h->announced[i].sha);
  return;
 }
}

/** host_announced_drop - Forget the held edit at @i: its text is freed and the last one takes its place. */
static void host_announced_drop(wpe_host *h, int i)
{
 free(h->announced[i].id);
 free(h->announced[i].path);
 h->announced[i] = h->announced[--h->nannounced];
}

/** host_announced_discard - Forget every held edit, telling the editor of none, and clear the lost mark. */
static void host_announced_discard(wpe_host *h)
{
 while (h->nannounced > 0) host_announced_drop(h, h->nannounced - 1);
 h->announce_lost = 0;
}

/**
 * host_announced_by_id - The edit the engine's tool id @id names, or -1.
 * @path: the file the request names, or NULL to match by the id alone.
 *
 * The first one no request has answered wins, else the first answered one: a tool asked about
 * again (refused, then allowed) is the same edit, and its last answer is the one that counts.
 */
static int host_announced_by_id(wpe_host *h, const char *id, const char *path)
{
 int i, answered = -1;
 if (!id || !id[0]) return -1;
 for (i = 0; i < h->nannounced; i++) {
  struct host_announced *e = &h->announced[i];
  if (!e->id || strcmp(e->id, id) || (path && strcmp(e->path, path))) continue;
  if (!e->answered) return i;
  if (answered < 0) answered = i;
 }
 return answered;
}

/** host_announced_by_path - The first edit no request has answered yet that names @path, with an id or without, or -1. */
static int host_announced_by_path(wpe_host *h, const char *path)
{
 int i;
 if (!path || !path[0]) return -1;
 for (i = 0; i < h->nannounced; i++)
  if (!h->announced[i].answered && !strcmp(h->announced[i].path, path)) return i;
 return -1;
}

/**
 * host_announced_find - The held edit a permission request asks about, or -1.
 * @id: the tool id the request carried, NULL when it carried none; @path: the file it names, or NULL.
 *
 * The edit with that id and that file, else the one with that id however the request spelled the
 * file.  Only a request with no id is matched by its file, and then only to an edit no earlier
 * request has answered, so two edits of one file are told apart by the order of the requests.
 */
static int host_announced_find(wpe_host *h, const char *id, const char *path)
{
 int at = path ? host_announced_by_id(h, id, path) : -1;
 if (at < 0) at = host_announced_by_id(h, id, NULL);
 if (at < 0 && !(id && id[0])) at = host_announced_by_path(h, path);
 return at;
}

/**
 * host_announced_allowed - An edit's request was answered yes: keep that on the held edit.
 * @h: the session; @id/@path: as for host_announced_denied.
 *
 * What the user gets: an edit that was refused and then allowed is told as an ordinary write, and
 * an edit that was allowed is never taken for the one a later no refers to.
 */
static void host_announced_allowed(wpe_host *h, const char *id, const char *path)
{
 int at = host_announced_find(h, id, path);
 if (at < 0) return;
 h->announced[at].denied = HOST_DENIED_NOT;
 h->announced[at].answered = 1;
}

/**
 * host_announced_denied - An edit's request was answered no: end the held edit it asked about.
 * @h: the session; @id: the tool id the permission request carried, NULL when it carried none;
 * @path: the file the request names, NULL when it names none; @by: HOST_DENIED_BY_USER when the
 * user was asked and said no, HOST_DENIED_BY_EDITOR when the editor refused by itself.
 *
 * An edit that gave no tool id is told at the turn's end as written, and one with an id when its
 * result arrives.  One whose permission was denied wrote nothing, so neither may say "written with
 * no copy" for it.  The id is the engine's own name for the tool it asked about: the edit is the
 * one with that id and that file, else the one with that id however the request spelled the file.
 * Only a request with no id is matched by its file, whether the held edit has an id or not, and
 * then only an edit no earlier request answered (host_announced_allowed keeps a yes).  An
 * edit with an id stays held and marked until its result: if that says done, the editor is told a
 * refused edit was reported as done.  One without an id is dropped.  A request that finds nothing
 * (it came before the engine's announcement, or names an id nothing holds) leaves a marked entry,
 * so its announcement is met and no other edit of the same file is touched.
 * One entry goes per denial, so an unasked edit of the same file in the same turn is still told.
 */
static void host_announced_denied(wpe_host *h, const char *id, const char *path, int by)
{
 int at = host_announced_find(h, id, path);
 if (at < 0) {
  if (id && id[0]) host_hold(h, id, path ? path : "", NULL, by, 0);
  return;
 }
 host_edit_ended(h, h->announced[at].path, 0);
 if (!h->announced[at].id) {
  host_announced_drop(h, at);
  return;
 }
 h->announced[at].denied = by;
 h->announced[at].answered = 1;
}

/**
 * host_announced_end_turn - The turn ended: tell the editor of the held edits that have no id, forget the rest.
 * @h: the session; @ev/@ud: the editor's callbacks.
 *
 * An edit with an id is told when its own result arrives (or never, if it was denied).  One with
 * no id cannot be matched to a result, so it is told here, once every permission request of the
 * turn has been answered (a denied one is already gone) and the copy, if any, is already taken.
 * When an edit could not be held for want of memory the pane says so, so the user knows the
 * review may miss a file.
 */
static void host_announced_end_turn(wpe_host *h, const wpe_host_events *ev, void *ud)
{
 while (h->nannounced > 0) {
  struct host_announced *last = &h->announced[h->nannounced - 1];
  if (!last->id && !last->denied && ev->on_file_written) ev->on_file_written(last->path, last->sha[0] ? last->sha : NULL, ud);
  host_announced_drop(h, h->nannounced - 1);
 }
 if (h->announce_lost && ev->on_notice) ev->on_notice(HOST_EDIT_LOST_LINE, ud);
 h->announce_lost = 0;
}

/**
 * host_resolve_edit - An edit tool's result came back: tell the editor if the file was written.
 * @h: the session; @id: the tool_use id the result answers; @is_error: the result's error flag.
 * @ev/@ud: the editor's callbacks.
 *
 * An edit the user denied, or one that failed, comes back as an error and writes nothing, so
 * the editor is not told of it and no file is listed as changed that was not.  A denied edit
 * whose result says it was done is never an ordinary written edit: the editor is told, through
 * on_denied_written, that an edit the user (or the editor) refused was reported as done.
 */
static void host_resolve_edit(wpe_host *h, const char *id, int is_error,
                              const wpe_host_events *ev, void *ud)
{
 int i;
 for (i = 0; id && i < h->nannounced; i++) {
  struct host_announced *e = &h->announced[i];
  if (!e->id || strcmp(e->id, id)) continue;
  host_edit_ended(h, e->path, !is_error);      /* a refused one reported as done may be on the disk: the window looks */
  if (e->denied) {
   if (!is_error && ev->on_denied_written) ev->on_denied_written(e->path, e->denied == HOST_DENIED_BY_USER, ud);
  } else if (!is_error && ev->on_file_written) {
   ev->on_file_written(e->path, e->sha[0] ? e->sha : NULL, ud);
  }
  host_announced_drop(h, i);
  return;
 }
}

/* The first line of a failed command's result, before its output. */
#define HOST_RESULT_STATUS_HEAD "Exit code "
#define HOST_RESULT_STATUS_MOST 255

/** host_result_words - The text of the tool result @blk: a string, or its first piece of text; "" for none. */
static const char *host_result_words(struct json_object *blk)
{
 struct json_object *content, *text;
 size_t i;

 if (!json_object_object_get_ex(blk, "content", &content)) return "";
 if (json_object_is_type(content, json_type_string)) return json_object_get_string(content);
 if (!json_object_is_type(content, json_type_array)) return "";
 for (i = 0; i < (size_t)json_object_array_length(content); i++)
  if (json_object_object_get_ex(json_object_array_get_idx(content, i), "text", &text) &&
      json_object_is_type(text, json_type_string))
   return json_object_get_string(text);
 return "";
}

/** host_result_failed - Is the tool result @blk one of a call that failed? */
static int host_result_failed(struct json_object *blk)
{
 struct json_object *err;

 return json_object_object_get_ex(blk, "is_error", &err) && json_object_get_boolean(err);
}

/** host_result_status - How the call of the tool result @blk ended: the number its @words begin with, else 1 for a failure. */
static int host_result_status(struct json_object *blk, const char *words)
{
 long status;

 if (!host_result_failed(blk)) return 0;
 if (strncmp(words, HOST_RESULT_STATUS_HEAD, strlen(HOST_RESULT_STATUS_HEAD))) return 1;
 status = strtol(words + strlen(HOST_RESULT_STATUS_HEAD), NULL, 10);
 return status > 0 && status <= HOST_RESULT_STATUS_MOST ? (int)status : 1;
}

/** host_handle_user - Read the tool results a user message carries; each one answers a tool the engine ran. */
static void host_handle_user(wpe_host *h, struct json_object *msg,
                             const wpe_host_events *ev, void *ud)
{
 struct json_object *content;
 int i, n;
 if (!msg || !json_object_object_get_ex(msg, "content", &content)) return;
 if (!json_object_is_type(content, json_type_array)) return;
 n = json_object_array_length(content);
 for (i = 0; i < n; i++) {
  struct json_object *blk = json_object_array_get_idx(content, i), *t, *id;
  const char *words;

  if (!blk || !json_object_object_get_ex(blk, "type", &t)) continue;
  if (strcmp(json_object_get_string(t), "tool_result")) continue;
  if (!json_object_object_get_ex(blk, "tool_use_id", &id)) continue;
  words = host_result_words(blk);
  if (ev->on_tool_result) ev->on_tool_result(json_object_get_string(id), words, host_result_status(blk, words), ud);
  host_resolve_edit(h, json_object_get_string(id), host_result_failed(blk), ev, ud);
 }
}

/* ------------------------------------------------------------------ spawn */

/**
 * wpe_host_command - The agent CLI to host, as the spawn will resolve it.
 *
 * XWPE_AI_HOST_CMD (a test, a one-off) wins over the persisted AIHostCommand
 * from Options; NULL means the built-in `claude` argv the editor builds
 * itself.  A configured command runs through the shell, so `aider`,
 * `opencode` and the rest need no code change, only a different setting --
 * and, because the editor cannot add flags to a line someone else wrote, the
 * caller has to know which of the two it is about to run.  One resolver, so a
 * caller cannot answer that differently from the spawn.
 * Return: the command, or NULL for the built-in one.
 */
const char *wpe_host_command(void)
{
 const char *cmd = getenv("XWPE_AI_HOST_CMD");
 if (cmd && *cmd) return cmd;
 if (e_ai_host_command && *e_ai_host_command) return e_ai_host_command;
 return NULL;
}

/**
 * host_argv - The command line of the hosted engine.
 * @argv: receives the words, NULL-terminated; room for HOST_ARGV_MAX;
 * @hostcmd: a configured command (run through the shell), or NULL for the
 * built-in `claude` argv; @model, @resume, @policy, @add_dirs, @instructions: as for
 * wpe_host_start.
 *
 * Built before the start, so the child only executes it.
 */
static void host_argv(char **argv, const char *hostcmd, const char *model,
                      const char *resume, int policy, const char *const *add_dirs,
                      const char *instructions)
{
  int a = 0;
  if (hostcmd && hostcmd[0]) {          /* mock/other host: run via the shell */
   argv[a++] = WPE_STARTPLAN_SHELL; argv[a++] = "-c"; argv[a++] = (char *)hostcmd; argv[a] = NULL;
   return;
  }
  argv[a++] = "claude";
  argv[a++] = "--print";
  argv[a++] = "--output-format"; argv[a++] = "stream-json";
  argv[a++] = "--input-format";  argv[a++] = "stream-json";
  argv[a++] = "--verbose";
  if (model && *model && strcmp(model, "default")) { argv[a++] = "--model"; argv[a++] = (char *)model; }
  if (resume && *resume) { argv[a++] = "--resume"; argv[a++] = (char *)resume; }
  /* Permission dial -> the CLI's permission mode, with per-tool prompts routed
     back to the editor at EVERY dial (--permission-prompts host
     --permission-prompt-tool stdio: the CLI emits a control_request and blocks
     until we answer on stdin).  The editor judges each request by the one
     workspace scope (a path beyond it asks, whatever the dial), so no dial
     asks the CLI to skip its own checks.
       Auto  : the CLI asks about every gated tool; the editor allows work inside the scope at once.
       Edits : the same; the editor asks before commands and other gated tools.
       Ask   : the same; the editor asks the user about every gated tool.
     The editor copies a file before it answers yes to a write, so the CLI
     must ask about every write at every dial. */
  (void)policy;
  argv[a++] = "--permission-mode";
  argv[a++] = HOST_MODE_ASK;
  argv[a++] = "--permission-prompts"; argv[a++] = "host";
  argv[a++] = "--permission-prompt-tool"; argv[a++] = "stdio";
  /* The engine's own rules come from the user's settings only.  The folder's settings files
     (project and local) are written by whoever made the folder, and an allow rule there would
     let the engine write without asking, before the editor could copy the file.  The same words
     leave out the user's MCP servers and commands; the init gate says what is left. */
  a = wpe_ai_cli_user_settings(argv, a);
  /* The folder's own instruction file is not read by the engine any more; the editor gives it as
     added system text, so it stands outside the user's task and no argument shows it. */
  if (instructions && instructions[0]) {
   argv[a++] = HOST_INSTRUCTIONS_FLAG; argv[a++] = (char *)instructions;
  }
  /* The folders the user already allowed the assistant to read, so the CLI
     does not escalate a read the editor would let through.  Variadic: it takes
     words up to the next flag, so it comes before the one that ends the line. */
  if (add_dirs && add_dirs[0]) {
   int d;
   argv[a++] = "--add-dir";
   for (d = 0; add_dirs[d] && d < WPE_HOST_ADD_DIR_MAX; d++) argv[a++] = (char *)add_dirs[d];
  }
  /* The web switch, on the command line as well as through the editor's
     permission callback: naming the two tools here keeps the CLI from reaching
     the network with the switch unanswered even where it would not ask. */
  if (wpe_ai_web_state() != WPE_AI_WEB_ON) {
   argv[a++] = "--disallowedTools";
   argv[a++] = "WebSearch"; argv[a++] = "WebFetch";
  }
  argv[a] = NULL;
}

/** host_on_ended - The engine's end: the session sees it as its output's end. */
static void host_on_ended(WpeChild *c, int status, int how, void *data)
{
 wpe_host *h = data;

 (void)c;
 wpe_ai_trace("host ended how=%d status=%d", how, status);
 if (!h || how != WPE_CHILD_ENDED)
  return;
 h->exit_status = status;
 h->exit_known = 1;
 if (h->on_end)
  h->on_end(h->on_end_ud);               /* last: the hook may end the session and free @h */
}

/**
 * host_profile - How the engine is held: the built-in claude argv or a
 * command the user wrote.
 * @hostcmd: the configured command, or NULL for the built-in engine.
 */
static const WpeContainProfile *host_profile(const char *hostcmd)
{
 if (hostcmd && hostcmd[0])
  return wpe_contain_host_command_now();
 /* The engine's own WebFetch and WebSearch need the web while the switch is on: the open network. */
 if (wpe_ai_web_state() == WPE_AI_WEB_ON)
  return &wpe_contain_host_claude_web;
 return &wpe_contain_host_claude;
}

/** wpe_host_profile_now - See we_ai_host.h. */
const struct WpeContainProfile *wpe_host_profile_now(void)
{
 return host_profile(wpe_host_command());
}

/**
 * host_start_failure_text - Why the engine did not start, in the user's words.
 * @hostcmd: the configured command, or NULL for the built-in `claude`;
 * @cwd: the folder the engine was to run in (the workspace it is judged
 * against), or NULL for the editor's own; @err, @errsz: receives it.
 *
 * When `claude` sits in a PATH folder inside the workspace (the workspace is
 * the home folder and the program is in ~/.local/bin) the engine's PATH
 * drops it; the text then names the folder and the reason instead of a bare
 * "Operation not permitted".
 */
static void host_start_failure_text(const char *hostcmd, const char *cwd, char *err, size_t errsz)
{
 int why = errno;
 char note[WPE_CONTAIN_NOTE_MAX];

 if (wpe_contain_start_refusal(note, sizeof note))
  wpe_fmt_shown(err, errsz, "%s", note);     /* the plan said why in its own words: the folder and the reason */
 else if (!(hostcmd && hostcmd[0]) &&
     wpe_contain_engine_note(&wpe_contain_host_claude, "claude", cwd, note, sizeof note))
  wpe_fmt_shown(err, errsz, "start: %s", note);
 else
  wpe_fmt_shown(err, errsz, "start: %s", strerror(why));
}

/**
 * host_spawn - Start the engine in a session of its own.
 * @h: the session; @argv: its command line; @cwd: the folder it starts in,
 * or NULL for the editor's own; @profile: which engine it is, which decides
 * the login variables it keeps.
 *
 * Its own session, so it cannot paint on the editor's screen; its stderr into a
 * pipe of its own (its answers are the stream on stdout, its error words are read
 * with wpe_host_errors_read and are never an answer); it dies with the editor.
 * Return: 0, or -1 with errno when it could not be started.
 */
static int host_spawn(wpe_host *h, char **argv, const char *cwd,
                      const WpeContainProfile *profile, const char *give_file)
{
 WpeChildSpec spec;

 memset(&spec, 0, sizeof spec);
 spec.argv = argv;
 spec.cwd = cwd;
 spec.io = WPE_CHILD_IO_PIPES;
 spec.group = WPE_CHILD_OWN_SESSION;
 spec.command_stderr_pipe = 1;
 spec.die_with_editor = 1;
 spec.side_pty_slave = WPE_CHILD_NO_FD;
 spec.tty_fd = WPE_CHILD_NO_FD;
 spec.what = HOST_WHAT;
 spec.give_file = give_file;
 return wpe_contain_start(profile, &spec, &h->child, host_on_ended, h);
}

wpe_host *wpe_host_start(const char *model, const char *resume, int policy,
                         const char *cwd, const char *const *add_dirs,
                         const char *instructions, char *err, size_t errsz)
{
 char *argv[HOST_ARGV_MAX];
 wpe_host *h;
 const char *given = NULL;              /* the file of instructions the engine is shown, if any */
 /* Which agent CLI to host: XWPE_AI_HOST_CMD (tests / one-off) wins, else the
    persisted AIHostCommand (Options), else NULL -> the built-in `claude` argv. */
 const char *hostcmd = wpe_host_command();

 if (err && errsz) err[0] = '\0';
 /* The "text" adapter renders a plain prompt-in/text-out CLI, so it needs a
    command to run -- there is no built-in text CLI. */
 if (e_ai_host_adapter == WPE_AI_HOST_ADAPTER_TEXT && (!hostcmd || !*hostcmd)) {
  if (err) snprintf(err, errsz, "AIHostAdapter text needs AIHostCommand set");
  return NULL;
 }
 h = calloc(1, sizeof *h);              /* before the start: nothing to end if it fails */
 if (!h) {
  if (err) snprintf(err, errsz, "out of memory");
  return NULL;
 }
 host_argv(argv, hostcmd, model, resume, policy, add_dirs, instructions);
 if (instructions && instructions[0])
  given = instructions;
 if (host_spawn(h, argv, cwd, host_profile(hostcmd), given) != 0) {
  if (err) host_start_failure_text(hostcmd, cwd, err, errsz);
  free(h);
  return NULL;
 }
 h->in_fd = h->child.in_fd;
 h->out_fd = h->child.out_fd;
 h->adapter = e_ai_host_adapter;
 h->own_command = hostcmd && hostcmd[0];
 h->started_with_web = wpe_ai_web_state() == WPE_AI_WEB_ON;
 if (cwd && wpe_path_copy(h->start_dir, sizeof h->start_dir, cwd))
  wpe_ai_trace("host start folder not kept: its record's folder is not judged");
 wpe_http_stream_init(&h->hs);
 h->hs.header_done = 1;                 /* raw pipe: bytes are body, not HTTP */
 h->hs.status = 200;
 return h;
}

int wpe_host_fd(wpe_host *h) { return h ? h->out_fd : -1; }

long wpe_host_pid(const wpe_host *h) { return h ? h->child.pid : 0; }

/** wpe_host_errors_fd - See we_ai_host.h. */
int wpe_host_errors_fd(const wpe_host *h)
{
 return h ? h->child.command_errors_fd : WPE_CHILD_NO_FD;
}

/** host_errors_close - The error stream is done with: watched no longer, closed once. */
static void host_errors_close(wpe_host *h)
{
 if (h->child.command_errors_fd == WPE_CHILD_NO_FD)
  return;
 wpe_fd_close(h->child.command_errors_fd);
 h->child.command_errors_fd = WPE_CHILD_NO_FD;
}

/** host_errors_blank - Is there nothing to read in the first @n bytes of @text? */
static int host_errors_blank(const char *text, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r')
   return 0;
 return 1;
}

/**
 * host_errors_whole - How many bytes of the line read so far end with a whole character.
 *
 * What the user gets: an accented letter whose second byte has not come yet is not shown as two bad bytes.
 */
static size_t host_errors_whole(const wpe_host *h)
{
 return wpe_fmt_whole_len(h->errors_line, h->errors_len);
}

/** host_errors_bounded - Show @line of @n bytes, or say once that more was left out than a turn shows. */
static void host_errors_bounded(wpe_host *h, const char *line, size_t n, wpe_host_errors_fn show, void *ud)
{
 if (h->errors_lines >= HOST_ERRORS_TURN_LINES || h->errors_bytes + n > HOST_ERRORS_TURN_BYTES) {
  if (!h->errors_left_out)
   show(NULL, ud);
  h->errors_left_out = 1;
  h->errors_lines = HOST_ERRORS_TURN_LINES;     /* a shorter line later is not shown out of its place */
  return;
 }
 h->errors_lines++;
 h->errors_bytes += n;
 h->errors_shown = 1;
 show(line, ud);
}

/**
 * host_errors_say - Show the first @n bytes of the line read so far as a line, and keep what stands after them.
 *
 * A line with nothing to read in it shows nothing.  With no @show the words are dropped.
 */
static void host_errors_say(wpe_host *h, size_t n, wpe_host_errors_fn show, void *ud)
{
 char part[HOST_ERRORS_LINE_MAX];
 size_t shown = n;

 if (shown && h->errors_line[shown - 1] == '\r')
  shown--;
 if (show && !host_errors_blank(h->errors_line, shown)) {
  memcpy(part, h->errors_line, shown);
  part[shown] = '\0';
  host_errors_bounded(h, part, shown, show, ud);
 }
 h->errors_len -= n;
 memmove(h->errors_line, h->errors_line + n, h->errors_len);
}

/** host_errors_line_end - The line of the error words is whole: show it, or what of it was not shown yet. */
static void host_errors_line_end(wpe_host *h, wpe_host_errors_fn show, void *ud)
{
 host_errors_say(h, h->errors_len, show, ud);
 h->errors_parts = 0;
}

/** wpe_host_errors_part_wait_ms - See we_ai_host.h. */
long wpe_host_errors_part_wait_ms(const wpe_host *h)
{
 int doubled;

 if (!h || h->errors_left_out || host_errors_whole(h) == 0)
  return 0;
 doubled = h->errors_parts < HOST_ERRORS_QUIET_DOUBLE ? h->errors_parts : HOST_ERRORS_QUIET_DOUBLE;
 return HOST_ERRORS_QUIET_MS << doubled;
}

/** wpe_host_errors_part - See we_ai_host.h. */
void wpe_host_errors_part(wpe_host *h, wpe_host_errors_fn show, void *ud)
{
 size_t n = h ? host_errors_whole(h) : 0;

 if (n == 0)
  return;
 host_errors_say(h, n, show, ud);
 h->errors_parts++;
}

/** wpe_host_errors_left_out - See we_ai_host.h. */
int wpe_host_errors_left_out(const wpe_host *h)
{
 return h && h->errors_left_out;
}

/** host_errors_take - Cut what was read into lines; a line longer than the room for one is shown in parts. */
static void host_errors_take(wpe_host *h, const char *buf, size_t n, wpe_host_errors_fn show, void *ud)
{
 size_t i;

 for (i = 0; i < n; i++) {
  if (buf[i] == '\n') {
   host_errors_line_end(h, show, ud);
   continue;
  }
  if (h->errors_len + 1 >= sizeof h->errors_line)
   host_errors_say(h, host_errors_whole(h), show, ud);
  h->errors_line[h->errors_len++] = buf[i] ? buf[i] : '?';
 }
}

/** wpe_host_errors_read - See we_ai_host.h. */
int wpe_host_errors_read(wpe_host *h, wpe_host_errors_fn show, void *ud)
{
 char buf[HOST_ERRORS_READ];
 ssize_t n;

 if (!h || h->child.command_errors_fd == WPE_CHILD_NO_FD)
  return 0;
 n = wpe_child_command_errors(&h->child, buf, sizeof buf);
 if (n > 0) {
  host_errors_take(h, buf, (size_t)n, show, ud);
  return 1;
 }
 if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
  host_errors_line_end(h, show, ud);       /* nothing can follow a last word */
  host_errors_close(h);
 }
 return 0;
}

/** wpe_host_errors_drain - See we_ai_host.h. */
void wpe_host_errors_drain(wpe_host *h, wpe_host_errors_fn show, void *ud)
{
 int i;

 if (!h)
  return;
 for (i = 0; i < HOST_ERRORS_DRAIN_READS && h->child.command_errors_fd != WPE_CHILD_NO_FD; i++)
  (void)wpe_host_errors_read(h, show, ud); /* a read of the sandbox's words alone says EAGAIN with more behind it */
 host_errors_line_end(h, show, ud);       /* a last word with no line break */
}

/** wpe_host_errors_turn - See we_ai_host.h. */
void wpe_host_errors_turn(wpe_host *h)
{
 if (!h)
  return;
 h->errors_lines = 0;
 h->errors_bytes = 0;
 h->errors_left_out = 0;
}

/**
 * wpe_host_last_output_ms - When the engine last said anything this turn.
 * @h: the live session.
 *
 * What the user gets: the pane can say how long a hosted engine has been
 * quiet, counted from its last byte (or from the moment the turn was sent
 * when it has said nothing yet), so a turn that is slow but alive is told
 * apart from one that has ended.
 * Return: the wpe_http_now_ms() clock of that moment, 0 for no session.
 */
long wpe_host_last_output_ms(wpe_host *h) { return h ? h->last_output_ms : 0; }

/**
 * wpe_host_restart_silence - Count the engine's quiet from now.
 * @h: the live session.
 *
 * What the user gets: the time spent reading a permission box is the user's,
 * not the engine's; once the answer is given, the engine is told to be quiet
 * only for the time it takes after that, so no notice follows the box at once.
 */
void wpe_host_restart_silence(wpe_host *h)
{
 if (h)
  h->last_output_ms = wpe_http_now_ms();
}

const char *wpe_host_session_id(wpe_host *h) { return h ? h->session_id : ""; }

/* ------------------------------------------------------------------ send */

/**
 * host_write_line - Write one stream-json object to the CLI's stdin, newline-ended.
 * @h: the live session; @o: the object, serialised plain (one line, no spaces).
 *
 * Every message the editor sends on the channel (a user turn, a permission
 * answer, an interrupt) goes through here, so a closed stdin is handled once
 * and the three cannot frame their lines differently.  The line and its
 * newline go to the editor's writer as one message: whole and in order, the
 * part the CLI does not take now written as it reads, and the editor takes
 * keys meanwhile; a CLI that stops reading is named on the status row.
 * Return: 0 when the line went out or waits its turn, -1 when the writer
 * refused it or the CLI's stdin is gone.
 */
static int host_write_line(wpe_host *h, struct json_object *o)
{
 const char *line;
 char *msg;
 size_t len;
 int r;

 if (!h || h->in_fd < 0 || !o) return -1;
 line = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
 len = strlen(line);
 msg = malloc(len + 1);
 if (!msg) return -1;
 memcpy(msg, line, len);
 msg[len] = '\n';
 r = wpe_fd_write(h->in_fd, msg, len + 1, HOST_WHAT, HOST_ENDS);
 free(msg);
 if (r == WPE_FD_WRITE_REFUSED || r == WPE_FD_WRITE_CLOSED) return -1;
 return 0;
}

/**
 * host_send_text_and_close - The text adapter's turn: the task, then end of file.
 * @h: the live session; @text: the task.
 *
 * A plain prompt-in/text-out CLI answers once its stdin ends, so the stdin is
 * handed to the editor's loop, which closes it after the last byte.
 * Return: 0, or -1 when the writer refused the task.
 */
static int host_send_text_and_close(wpe_host *h, const char *text)
{
 size_t tl = strlen(text);
 char *msg = malloc(tl + 1);
 int fd = h->in_fd, r;

 if (!msg) return -1;
 memcpy(msg, text, tl);
 msg[tl] = '\n';
 r = wpe_fd_write(fd, msg, tl + 1, HOST_WHAT, HOST_ENDS);
 free(msg);
 h->in_fd = -1;                         /* the loop owns it from here */
 if (r == WPE_FD_WRITE_REFUSED || r == WPE_FD_WRITE_CLOSED) {
  wpe_fd_close(fd);
  return -1;
 }
 wpe_fd_close_when_written(fd);         /* EOF: let the CLI produce its answer */
 return 0;
}

int wpe_host_send(wpe_host *h, const char *user_text)
{
 struct json_object *o, *m;
 int rc;

 if (!h || h->in_fd < 0 || h->init_refused) return -1;     /* a refused engine is sent nothing */
 h->text_seen = 0;                      /* a fresh turn begins */
 h->last_output_ms = wpe_http_now_ms(); /* its silence is counted from here */
 host_announced_discard(h);             /* edits of a turn that never gave its result: permission unknown, told of none */

 /* Text adapter: a plain prompt-in/text-out CLI.  Write the prompt as-is, then
    close its stdin so it gets EOF, processes, and exits -- its stdout streams
    back as the answer and the turn ends when it closes stdout.  (One-shot: the
    session ends after the turn; a fresh Alt-A g starts the next.) */
 if (h->adapter == WPE_AI_HOST_ADAPTER_TEXT)
  return host_send_text_and_close(h, user_text ? user_text : "");

 o = json_object_new_object();
 m = json_object_new_object();
 json_object_object_add(m, "role", json_object_new_string("user"));
 json_object_object_add(m, "content", json_object_new_string(user_text ? user_text : ""));
 json_object_object_add(o, "type", json_object_new_string("user"));
 json_object_object_add(o, "message", m);
 rc = host_write_line(h, o);
 json_object_put(o);
 return rc;
}

/**
 * wpe_host_interrupt - Ask the CLI to stop the turn it is in.
 * @h: the live session.
 *
 * Pressing Esc while the hosted engine works used to do nothing: the user could
 * only wait for the turn or end the whole session at the prompt.  This writes
 * the protocol's interrupt control request on the CLI's stdin with a fresh
 * request id; a CLI that honours it ends the turn with its usual result and
 * stays alive for the next one, so the user keeps the conversation.
 * Return: 0 when the request went out, -1 when stdin is closed (the text
 * adapter, a one-shot CLI) or the write failed.
 */
int wpe_host_interrupt(wpe_host *h)
{
 struct json_object *o, *req;
 char id[64];
 int rc;

 if (!h || h->in_fd < 0) return -1;
 h->interrupts++;
 snprintf(id, sizeof id, "%s%d", HOST_INTERRUPT_ID_PREFIX, h->interrupts);
 req = json_object_new_object();
 json_object_object_add(req, "subtype", json_object_new_string(HOST_CONTROL_INTERRUPT));
 o = json_object_new_object();
 json_object_object_add(o, "type", json_object_new_string("control_request"));
 json_object_object_add(o, "request_id", json_object_new_string(id));
 json_object_object_add(o, "request", req);
 rc = host_write_line(h, o);
 json_object_put(o);
 return rc;
}

/* What the engine reads for a no with no reason, and when there was no memory to ask. */
#define HOST_ANSWER_USERS_NO "Denied by the user"
#define HOST_ANSWER_NO_MEMORY "the editor is short of memory; nothing was done"

/* Answer a can_use_tool permission request on stdin, in the CLI's control-response
   envelope (verified against claude 2.1.278):
   {"type":"control_response","response":{"subtype":"success","request_id":R,
     "response":{"behavior":"allow","updatedInput":<input>}}}  (or deny + message).
   The CLI blocks until this arrives. */
static void host_answer_permission(wpe_host *h, const char *request_id,
                                   int allow, struct json_object *input, const char *why)
{
 struct json_object *o, *outer, *inner;

 if (!h || h->in_fd < 0 || !request_id) return;
 if (!why) why = HOST_ANSWER_NO_MEMORY;
 inner = json_object_new_object();
 json_object_object_add(inner, "behavior", json_object_new_string(allow ? "allow" : "deny"));
 if (allow) {
  if (input) json_object_object_add(inner, "updatedInput", json_object_get(input));
 } else {
  json_object_object_add(inner, "message", json_object_new_string(why && why[0] ? why : HOST_ANSWER_USERS_NO));
 }
 outer = json_object_new_object();
 json_object_object_add(outer, "subtype", json_object_new_string("success"));
 json_object_object_add(outer, "request_id", json_object_new_string(request_id));
 json_object_object_add(outer, "response", inner);
 o = json_object_new_object();
 json_object_object_add(o, "type", json_object_new_string("control_response"));
 json_object_object_add(o, "response", outer);
 host_write_line(h, o);                 /* a failed answer surfaces as the CLI's hang-up */
 json_object_put(o);
}

/* ------------------------------------------------------------------ parse */

/** host_key_order - qsort order of two key names. */
static int host_key_order(const void *a, const void *b)
{
 return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/** The most keys of a tool's input the identity of a call holds. */
#define HOST_IDENTITY_KEYS_MAX 64

/**
 * host_call_identity - Name a tool call by its whole input and the sub-agent that asked.
 * @in: the tool's input object (NULL for none); @parent: the sub-agent's tool_use id, "" for none.
 *
 * What the user gets: the editor tells two calls of the engine apart by everything the
 * engine sent, not by the one field the pane shows (a read at another offset, a search in
 * another folder, a page with another prompt, a helper that reads what the main agent read).
 * Return: the malloc'd text (keys sorted), or NULL out of memory.
 */
static char *host_call_identity(struct json_object *in, const char *parent)
{
 struct json_object *sorted, *v;
 const char *keys[HOST_IDENTITY_KEYS_MAX];
 int n = 0, i;
 char *text = NULL;
 sorted = json_object_new_object();
 if (!sorted) return NULL;
 if (in && json_object_is_type(in, json_type_object)) {
  json_object_object_foreach(in, key, val) {
   (void)val;
   if (n < HOST_IDENTITY_KEYS_MAX) keys[n++] = key;
  }
 }
 qsort(keys, (size_t)n, sizeof keys[0], host_key_order);
 for (i = 0; i < n; i++)
  if (json_object_object_get_ex(in, keys[i], &v))
   json_object_object_add(sorted, keys[i], json_object_get(v));
 text = wpe_fmt_dup("%s|%s", json_object_to_json_string_ext(sorted, JSON_C_TO_STRING_PLAIN), parent);
 json_object_put(sorted);
 return text;
}

/**
 * host_handle_tool_use - One tool the assistant is about to run: show it, and hold an edit until it is done.
 * @h: the session; @blk: the tool_use block; @parent: the sub-agent's id or ""; @ev/@ud: the editor's callbacks.
 */
static void host_handle_tool_use(wpe_host *h, struct json_object *blk, const char *parent,
                                 const wpe_host_events *ev, void *ud)
{
 struct json_object *nm, *in = NULL, *id;
 const char *tool = "tool";
 char sha[WPE_RUNHASH_HEX] = "";
 host_act_cx cx;
 if (json_object_object_get_ex(blk, "name", &nm)) tool = json_object_get_string(nm);
 json_object_object_get_ex(blk, "input", &in);
 if (ev->on_tool_id && json_object_object_get_ex(blk, "id", &id)) ev->on_tool_id(json_object_get_string(id), ud);
 if (ev->on_tool) ev->on_tool(tool, host_tool_arg(tool, in), ud);
 if (ev->on_call) {
  char *identity = host_call_identity(in, parent);
  ev->on_call(tool, identity ? identity : "", host_tool_path(in), ud);
  free(identity);
 }
 if (!host_is_edit_tool(tool)) return;
 memset(&cx, 0, sizeof cx);
 host_act_read(tool, in, &cx);
 host_write_digest(&cx.act, sha);
 host_act_free(&cx);
 host_announce_edit(h, json_object_object_get_ex(blk, "id", &id) ? json_object_get_string(id) : NULL,
                    host_tool_path(in), sha[0] ? sha : NULL);
}

/* Dispatch one assistant message's content blocks. */
static void host_handle_assistant(wpe_host *h, struct json_object *msg, const char *parent,
                                  const wpe_host_events *ev, void *ud)
{
 struct json_object *content;
 int i, n;
 if (!msg || !json_object_object_get_ex(msg, "content", &content)) return;
 if (!json_object_is_type(content, json_type_array)) {
  /* content may be a plain string */
  if (json_object_is_type(content, json_type_string) && ev->on_text)
   ev->on_text(json_object_get_string(content), ud);
  return;
 }
 n = json_object_array_length(content);
 for (i = 0; i < n; i++) {
  struct json_object *blk = json_object_array_get_idx(content, i), *t, *x;
  const char *bt;
  if (!blk || !json_object_object_get_ex(blk, "type", &t)) continue;
  bt = json_object_get_string(t);
  if (!strcmp(bt, "text")) {
   if (json_object_object_get_ex(blk, "text", &x)) {
    h->text_seen = 1;
    if (ev->on_text) ev->on_text(json_object_get_string(x), ud);
   }
  } else if (!strcmp(bt, "tool_use")) {
   host_handle_tool_use(h, blk, parent, ev, ud);
  }
 }
}

/** host_told_has - Is @line one of the lines of @told, which holds one sentence to a line? */
static int host_told_has(const char *told, const char *line)
{
 size_t len = strlen(line);
 const char *at, *end;

 for (at = told; *at; at = *end ? end + 1 : end) {
  end = at + strcspn(at, "\n");
  if ((size_t)(end - at) == len && !strncmp(at, line, len))
   return 1;
 }
 return 0;
}

/**
 * host_tell_start - Write the gate's sentences in the pane, one line each.
 * @h: the session; @why: the sentences, "" for a record with nothing to say; @ev, @ud: where they go.
 *
 * What the user gets: an engine that sends its record at every turn says each thing once; a line the record before
 * did not give is said, also one that was told and went away meanwhile.
 */
static void host_tell_start(wpe_host *h, const char *why, const wpe_host_events *ev, void *ud)
{
 char lines[WPE_HOST_INIT_WHY_MAX], *line, *rest = NULL;

 (void)WPE_FMT_SHOWN(lines, "%s", why);
 for (line = strtok_r(lines, "\n", &rest); line && ev->on_notice; line = strtok_r(NULL, "\n", &rest))
  if (!host_told_has(h->start_told, line))
   ev->on_notice(line, ud);
 (void)WPE_FMT_SHOWN(h->start_told, "%s", why);
}

/**
 * host_web_holds - May the engine's start record list the web tools?
 *
 * The built-in engine got or was refused them as it was started, whatever the switch says since.  A command of the
 * user's own was given neither, so what the pane tells them of it goes by the switch as it is now.
 */
static int host_web_holds(const wpe_host *h)
{
 if (h->own_command)
  return wpe_ai_web_state() == WPE_AI_WEB_ON;
 return h->started_with_web;
}

/**
 * host_init_refused - Judge the engine's init event against what the editor asked for.
 * @h: the session; @o: the parsed event; @ev, @ud: where the sentence goes.
 *
 * What the user gets: the built-in engine with a tool the editor refused or a looser permission mode is stopped
 * at its first event, with a sentence that names it; nothing it says afterwards is acted on.  A command of their
 * own goes on, and the pane says where it is wider than the editor's switches.
 * Return: 1 when the session was refused here (the turn ends as an error), else 0.
 */
static int host_init_refused(wpe_host *h, struct json_object *o, const wpe_host_events *ev, void *ud)
{
 /* Claude's names and Qwen's: a command of the user's own may be either. */
 static const char *const web_tools[] = { "WebSearch", "WebFetch", "web_search", "web_fetch", NULL };
 WpeHostInitAsk ask;
 char why[WPE_HOST_INIT_WHY_MAX];
 int verdict;
 ask.permission_mode = HOST_MODE_ASK;
 ask.refused_tools = host_web_holds(h) ? NULL : web_tools;
 ask.own_command = h->own_command;
 ask.cwd = h->start_dir[0] ? h->start_dir : NULL;
 verdict = wpe_host_init_gate(o, &ask, why, sizeof why);
 if (verdict == WPE_HOST_INIT_NOTE)
  wpe_ai_trace("host init note: %s", why);
 if (verdict == WPE_HOST_INIT_NOTE || verdict == WPE_HOST_INIT_OK) {
  host_tell_start(h, why, ev, ud);
  return 0;
 }
 if (verdict != WPE_HOST_INIT_REFUSED) return 0;
 h->init_refused = 1;
 wpe_ai_trace("host init refused: %s", why);
 wpe_child_end_detached(&h->child, SIGKILL);        /* the task was sent before this event came: the engine and its group end now */
 if (ev->on_result)                  /* a turn's error is shown after "[agent] error: ": the speaker is named once */
  ev->on_result(strncmp(why, HOST_SPEAKER, strlen(HOST_SPEAKER)) ? why : why + strlen(HOST_SPEAKER), 1, ud);
 return 1;
}

/**
 * host_ask_permission - Ask the editor about a gated tool, and keep the answer on the edit it is about.
 * @h: the session; @tool/@inp: the tool and its input; @act: the request read whole; @why: HOST_ANSWER_ROOM
 * bytes, empty, for the editor's reason, or NULL without memory; @ev/@ud: the editor's callbacks.
 * Return: 1 allowed, 0 not (also without memory).
 *
 * What the user gets: his answer, or the editor's reason, which may carry the text of a file the engine's
 * sandbox does not show; an edit answered no is never told as written.
 */
static int host_ask_permission(wpe_host *h, const char *tool, struct json_object *inp, const wpe_host_act *act,
                               char *why, const wpe_host_events *ev, void *ud)
{
 int allow = 0, by_user;

 if (why && h->letting_go != HOST_GO_DENY && ev->on_permission)
  allow = ev->on_permission(tool, host_tool_arg(tool, inp), act, why, HOST_ANSWER_ROOM, ud);
 by_user = why && !why[0];
 if (!allow && host_is_edit_tool(tool))
  host_announced_denied(h, act->tool_use_id, host_tool_path(inp), by_user ? HOST_DENIED_BY_USER : HOST_DENIED_BY_EDITOR);
 else if (allow && host_is_edit_tool(tool))
  host_announced_allowed(h, act->tool_use_id, host_tool_path(inp));
 return allow;
}

/* Parse and dispatch one complete stream-json line. */
static void host_handle_line(wpe_host *h, const char *line,
                             const wpe_host_events *ev, void *ud, int *turn_done)
{
 struct json_tokener *tok;
 struct json_object *o, *t, *r;
 const char *type;

 if (!line || !line[0]) return;
 if (h->init_refused) return;            /* the engine was refused at its start: nothing it says counts */
 if (h->adapter == WPE_AI_HOST_ADAPTER_TEXT) {   /* plain CLI: the line IS the answer */
  h->text_seen = 1;
  if (ev->on_text) ev->on_text(line, ud);
  return;
 }
 tok = json_tokener_new();
 o = json_tokener_parse_ex(tok, line, (int)strlen(line));
 if (!o || json_tokener_get_error(tok) != json_tokener_success) {
  if (o) json_object_put(o);
  json_tokener_free(tok);
  return;                               /* ignore a non-JSON / partial line */
 }
 json_tokener_free(tok);

 if (json_object_object_get_ex(o, "session_id", &r))
  snprintf(h->session_id, sizeof h->session_id, "%s", json_object_get_string(r));

 type = json_object_object_get_ex(o, "type", &t) ? json_object_get_string(t) : "";

 if (!strcmp(type, "assistant")) {
  struct json_object *m, *pid;
  const char *parent = "";
  if (json_object_object_get_ex(o, "parent_tool_use_id", &pid) &&
      json_object_is_type(pid, json_type_string))
   parent = json_object_get_string(pid);
  if (json_object_object_get_ex(o, "message", &m)) host_handle_assistant(h, m, parent, ev, ud);
 } else if (!strcmp(type, "user")) {
  struct json_object *m;
  if (json_object_object_get_ex(o, "message", &m)) host_handle_user(h, m, ev, ud);
 } else if (!strcmp(type, "system")) {
  /* system events are status/init/thinking-token counters -- Opus 5 emits many
     during a thinking phase.  Do NOT print one pane line each (it spammed the
     window); surface only an error subtype. */
  struct json_object *sub;
  const char *s = json_object_object_get_ex(o, "subtype", &sub)
                    ? json_object_get_string(sub) : "";
  if (host_init_refused(h, o, ev, ud)) {
   json_object_put(o);
   if (turn_done) *turn_done = 1;
   return;
  }
  if (ev->on_notice && s[0] && strstr(s, "error")) {
   char l[160]; snprintf(l, sizeof l, "[agent] %s", s); ev->on_notice(l, ud);
  }
 } else if (!strcmp(type, "result")) {
  const char *summary = "";
  int is_err = 0;
  struct json_object *x;
  if (json_object_object_get_ex(o, "is_error", &x)) is_err = json_object_get_boolean(x);
  if (json_object_object_get_ex(o, "result", &x)) summary = json_object_get_string(x);
  else if (json_object_object_get_ex(o, "subtype", &x)) summary = json_object_get_string(x);
  { int i; for (i = 0; i < h->nedited; i++)                 /* writes are on disk now */
     if (ev->on_file_edit && h->edited[i].state != HOST_EDITED_NOT) ev->on_file_edit(h->edited[i].path, ud); }
  h->nedited = 0;
  host_announced_end_turn(h, ev, ud);   /* an id that never got a result writes nothing the editor can name */
  /* Normally the answer streamed via on_text; only if the turn produced NO text
     (e.g. a pure result) do we surface the result string as the answer, so the
     answer neither doubles nor goes missing. */
  if (!is_err && !h->text_seen && summary[0] && ev->on_text) ev->on_text(summary, ud);
  if (ev->on_result) ev->on_result(summary, is_err, ud);
  if (turn_done) *turn_done = 1;
 } else if (!strcmp(type, "control_request")) {
  /* The agent asks to use a gated tool; ask the user (on_permission) and answer
     on stdin, which unblocks the CLI. */
  struct json_object *req, *sub, *tn, *inp = NULL, *rq, *tui = NULL;
  const char *reqid = json_object_object_get_ex(o, "request_id", &rq)
                        ? json_object_get_string(rq) : NULL;
  const char *subt = "", *tool = "tool", *useid = NULL;
  if (json_object_object_get_ex(o, "request", &req)) {
   if (json_object_object_get_ex(req, "subtype", &sub)) subt = json_object_get_string(sub);
   if (json_object_object_get_ex(req, "tool_name", &tn)) tool = json_object_get_string(tn);
   /* The id of the tool the request asks about: the engine's own name for the edit a denial ends. */
   if (json_object_object_get_ex(req, "tool_use_id", &tui)) useid = json_object_get_string(tui);
   json_object_object_get_ex(req, "input", &inp);
  }
  if (!strcmp(subt, "can_use_tool")) {
   host_act_cx cx;
   char *why;
   int allow;
   memset(&cx, 0, sizeof cx);
   host_act_read(tool, inp, &cx);
   cx.act.tool_use_id = useid;
   if (h->letting_go == HOST_GO_NONE && ev->holds_request && ev->holds_request(tool, &cx.act, ud) &&
       (h->held = strdup(line)) != NULL) {       /* without memory it is asked now */
    host_act_free(&cx);
    json_object_put(o);
    return;
   }
   why = calloc(1, HOST_ANSWER_ROOM);
   allow = host_ask_permission(h, tool, inp, &cx.act, why, ev, ud);
   host_act_free(&cx);
   host_answer_permission(h, reqid, allow, inp, why);
   free(why);
  }
 }
 /* "stream_event" (partials) is ignored; full assistant messages carry the
    text and tool calls, and "user" messages carry the tool results that tell
    the editor an edit was written. */
 json_object_put(o);
}

/**
 * host_handle_lines - Handle the complete lines that have come, up to a request that waits.
 *
 * What the user gets: nothing the engine said after a request is shown or
 * done before he has answered it.
 */
static void host_handle_lines(wpe_host *h, const wpe_host_events *ev, void *ud, int *turn_done)
{
 char *line;
 size_t llen;

 while (!h->held && wpe_http_stream_next_line(&h->hs, &line, &llen))
  host_handle_line(h, line, ev, ud, turn_done);
}

/** wpe_host_holds - See we_ai_host.h. */
int wpe_host_holds(const wpe_host *h)
{
 return h && h->held;
}

/** wpe_host_go_on - See we_ai_host.h. */
void wpe_host_go_on(wpe_host *h, const wpe_host_events *ev, void *ud, int asks, int *turn_done)
{
 char *line;

 if (turn_done) *turn_done = 0;
 if (!wpe_host_holds(h)) return;
 line = h->held;
 h->held = NULL;
 h->letting_go = asks ? HOST_GO_ASK : HOST_GO_DENY;
 host_handle_line(h, line, ev, ud, turn_done);
 h->letting_go = HOST_GO_NONE;
 free(line);
 host_handle_lines(h, ev, ud, turn_done);
}

void wpe_host_pump(wpe_host *h, const wpe_host_events *ev, void *ud,
                   int *turn_done, int *hup)
{
 char buf[8192];

 if (turn_done) *turn_done = 0;
 if (hup) *hup = 0;
 if (!h || h->out_fd < 0) { if (hup) *hup = 1; return; }

 h->said_from_ms = wpe_fd_quiet_ms();
 for (;;) {
  ssize_t rd = read(h->out_fd, buf, sizeof buf);
  if (rd > 0) {
   h->heard = 1;
   h->last_output_ms = wpe_http_now_ms();   /* the engine spoke: any silence starts again */
   wpe_http_stream_push(&h->hs, buf, (size_t)rd);
  }
  else if (rd == 0) { wpe_http_stream_eof(&h->hs); if (hup) *hup = 1; break; }
  else {
   if (errno == EAGAIN || errno == EWOULDBLOCK) break;
   if (errno == EINTR) continue;
   wpe_http_stream_eof(&h->hs); if (hup) *hup = 1; break;
  }
 }
 host_handle_lines(h, ev, ud, turn_done);
 h->said_from_ms = 0;
}

/** wpe_host_said_ago_ms - See we_ai_host.h. */
long wpe_host_said_ago_ms(const wpe_host *h)
{
 return h && h->said_from_ms ? (long)(wpe_clock_ms() - h->said_from_ms) : 0;
}

/* The statuses a shell leaves for a command it could not run. */
#define HOST_EXIT_NOT_EXECUTABLE 126
#define HOST_EXIT_NOT_FOUND      127
/* Room for "killed by signal 9" or "exit status 3". */
#define HOST_ENDED_HOW_MAX 48

/** wpe_host_end_awaited - See we_ai_host.h. */
int wpe_host_end_awaited(wpe_host *h)
{
 return h && !h->heard && !h->exit_known;
}

/** wpe_host_failed_unheard - See we_ai_host.h. */
int wpe_host_failed_unheard(const wpe_host *h)
{
 if (!h || h->heard || !h->exit_known)
  return 0;
 return !WIFEXITED(h->exit_status) || WEXITSTATUS(h->exit_status) != 0;
}

/** wpe_host_on_end - See we_ai_host.h. */
void wpe_host_on_end(wpe_host *h, wpe_host_end_fn fn, void *ud)
{
 if (!h)
  return;
 h->on_end = fn;
 h->on_end_ud = ud;
}

/**
 * host_say_ended_at_start - The sentence for an engine that ended before its first event.
 * @h: the session; @how: how it ended ("exit status %d", "killed by signal %d"); @why/@n: receive the sentence.
 *
 * What the user gets: the status the engine ended with.  When it wrote error words, the sentence points at them
 * (they are in the pane above it).  When it wrote none, the built-in engine is also said to have a version that
 * may not know an option the editor gives it; a command of your own is not given options, so that is left out.
 */
static void host_say_ended_at_start(const wpe_host *h, char *why, size_t n, const char *how)
{
 if (h->errors_shown)
  (void)wpe_fmt_shown(why, n, "it ended at its start (%s); what it wrote is above", how);
 else if (wpe_host_command())
  (void)wpe_fmt_shown(why, n, "it ended at its start with no word of its own (%s)", how);
 else
  (void)wpe_fmt_shown(why, n, "it ended at its start with no word of its own (%s); its version may not "
                      "know an option the editor gives it", how);
}

/** wpe_host_replaced_folder - See we_ai_host.h. */
int wpe_host_replaced_folder(wpe_host *h, char *folder, size_t n)
{
 if (!h || h->heard || !h->exit_known)
  return 0;
 return wpe_contain_changed_folder(&h->child, folder, n);
}

/** wpe_host_never_ran - See we_ai_host.h. */
int wpe_host_never_ran(wpe_host *h)
{
 char folder[WPE_PATH_SIZE];

 if (wpe_host_replaced_folder(h, folder, sizeof folder))
  return 1;
 if (!h || h->heard || !h->exit_known || !WIFEXITED(h->exit_status) || wpe_host_command())
  return 0;
 return WEXITSTATUS(h->exit_status) == HOST_EXIT_NOT_FOUND || WEXITSTATUS(h->exit_status) == HOST_EXIT_NOT_EXECUTABLE;
}

/** wpe_host_run_failure - See we_ai_host.h. */
int wpe_host_run_failure(wpe_host *h, char *why, size_t n)
{
 int status;
 char how[HOST_ENDED_HOW_MAX];

 if (!h || h->heard || !h->exit_known)
  return 0;
 status = h->exit_status;
 if (!WIFEXITED(status)) {
  (void)WPE_FMT_SHOWN(how, "killed by signal %d", WTERMSIG(status));
  host_say_ended_at_start(h, why, n, how);
  return 1;
 }
 if (WEXITSTATUS(status) == HOST_EXIT_NOT_FOUND) {
  wpe_fmt_shown(why, n, "the program was not found (exit %d)", HOST_EXIT_NOT_FOUND);
 } else if (WEXITSTATUS(status) == HOST_EXIT_NOT_EXECUTABLE) {
  wpe_fmt_shown(why, n, "the program cannot be run (exit %d)", HOST_EXIT_NOT_EXECUTABLE);
 } else {
  (void)WPE_FMT_SHOWN(how, "exit status %d", WEXITSTATUS(status));
  host_say_ended_at_start(h, why, n, how);
 }
 return 1;
}

/* ------------------------------------------------------------------ teardown */

/**
 * host_farewell_read - Read and drop what an engine still says while it ends.
 * @fd: a stream of its, closed here when it has no more; @data: a long of its own, the bytes still read.
 *
 * A program that writes a last line to a pipe nobody reads dies there, before it has saved anything.  One that
 * was left behind and writes without end is not read for ever: the editor would use a core for it.
 */
static void host_farewell_read(int fd, void *data)
{
 long *left = data;
 char buf[4096];
 ssize_t n = read(fd, buf, sizeof buf);

 if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
 if (n > 0)
  *left -= (long)n;
 if (n > 0 && *left > 0) return;
 wpe_fd_close(fd);
 free(left);
}

/**
 * host_farewell_begin_read - Give a stream of an ending engine to host_farewell_read.
 * Return: 1 when it was taken, 0 when the caller still has it to close.
 */
static int host_farewell_begin_read(int fd)
{
 long *left;

 if (fd < 0)
  return 0;
 left = malloc(sizeof *left);
 if (!left)
  return 0;
 *left = HOST_FAREWELL_BYTES;
 if (wpe_fd_add(fd, POLLIN, host_farewell_read, left) == 0)
  return 1;
 free(left);
 return 0;
}

/**
 * wpe_host_free - End the session: the engine is asked to quit, never waited for.
 * @h: the session, freed here; @at_rest: 1 when no turn of it is going.
 *
 * What the user gets: an engine at rest reads the end of its input and has the
 * children's owner's grace (WPE_CHILD_END_GRACE_MS) to write down its
 * conversation; one that is still there then is killed.  No signal goes with
 * it: in the sandbox a signal ends the outer program, and the engine with it
 * in the same moment.  An engine in the middle of a turn is ended at once, so
 * it changes no file after he ended it.  Nobody is called back, so the pane's
 * "session ended" comes at once, and the editor's own end waits for the engine
 * no longer than that grace.
 */
void wpe_host_free(wpe_host *h, int at_rest)
{
 if (!h) return;
 at_rest = at_rest && h->child.pid > 0;
 wpe_fd_close(h->in_fd);
 if (!at_rest || !host_farewell_begin_read(h->out_fd))
  wpe_fd_close(h->out_fd);
 if (at_rest && host_farewell_begin_read(h->child.command_errors_fd))
  h->child.command_errors_fd = WPE_CHILD_NO_FD;     /* the farewell reader closes it */
 host_errors_close(h);
 wpe_child_end_detached(&h->child, at_rest ? WPE_CHILD_NO_SIGNAL : SIGTERM);
 wpe_http_stream_free(&h->hs);
 host_announced_discard(h);
 free(h->announced);
 free(h->held);
 free(h);
}

#endif /* WPE_AI_AGENT_HOST */

typedef int wpe_ai_host_translation_unit;
