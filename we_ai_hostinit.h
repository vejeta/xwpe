/* we_ai_hostinit.h -- the gate on what a hosted engine says of itself at its start.

   The first stream-json event of a hosted CLI is `system/init`.  It lists the tools, the MCP servers, the
   plug-ins, the permission mode and the working folder the engine really started with, which can come from
   settings the editor does not read (a user file, a folder file, a managed policy).  For the engine the editor
   starts itself it asked for a narrower one on the command line, and this gate compares the two: a tool the
   editor refused or a looser permission mode ends the start with one sentence.  A command the user wrote was
   asked for nothing, so the same two are told and it goes on.  An MCP server, hook or plug-in of the engine's
   own settings, and another working folder, are told.  Fields the gate does not know are ignored, so a newer
   engine that adds a harmless one still starts.  Pure C over json-c; a unit test feeds it hostile events. */
#ifndef WE_AI_HOSTINIT_H
#define WE_AI_HOSTINIT_H

#include <stddef.h>

struct json_object;

/* What the editor asked for when it started the engine. */
typedef struct {
	const char *permission_mode;          /* the mode it passed; NULL: not judged */
	const char *const *refused_tools;     /* tool names it disallowed, NULL-terminated; may be NULL */
	int own_command;                      /* a command the user wrote, asked for nothing: what is wider is told */
	const char *cwd;                      /* the folder the engine was started in; NULL: not judged */
} WpeHostInitAsk;

#define WPE_HOST_INIT_OK       0          /* an init event with nothing to say */
#define WPE_HOST_INIT_NOT_INIT 1          /* some other event: not judged */
#define WPE_HOST_INIT_REFUSED  (-1)       /* the built-in engine with a tool the editor refused or a looser mode: the session ends */
#define WPE_HOST_INIT_NOTE     2          /* something the user is told: @why says it, the session goes on */

#define WPE_HOST_INIT_WHY_MAX 1024        /* room for every sentence one record can give */

/**
 * wpe_host_init_gate - Judge one parsed event of a hosted engine.
 * @o: the event; @ask: what the editor asked for; @why, @n: receive the sentences for the pane, one to a line.
 *
 * What the user gets: the built-in engine that started with a tool or a permission mode they did not allow is
 * stopped before it runs anything.  A command of their own runs as they wrote it, and the pane says where it is
 * wider than the editor's switches.
 * Return: one of WPE_HOST_INIT_*.
 */
int wpe_host_init_gate(struct json_object *o, const WpeHostInitAsk *ask, char *why, size_t n);

#endif /* WE_AI_HOSTINIT_H */
