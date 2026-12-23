/* we_ai_hostinit.h -- the gate on what a hosted engine says of itself at its start.

   The first stream-json event of a hosted CLI is `system/init`.  It lists the tools, the MCP servers, the
   plug-ins and the permission mode the engine really started with, which can come from settings the editor
   does not read (a user file, a folder file, a managed policy).  The editor asked for a narrower engine on the
   command line.  This gate compares the two: anything the event names that widens what the engine may do (a
   server, a hook, a plug-in, a tool the editor refused, a looser permission mode) ends the start with one
   sentence.  Fields the gate does not know are ignored, so a newer engine that adds a harmless one still
   starts.  Pure C over json-c; a unit test feeds it hostile events. */
#ifndef WE_AI_HOSTINIT_H
#define WE_AI_HOSTINIT_H

#include <stddef.h>

struct json_object;

/* What the editor asked for on the command line. */
typedef struct {
	const char *permission_mode;          /* the mode it passed; NULL: not judged */
	const char *const *refused_tools;     /* tool names it disallowed, NULL-terminated; may be NULL */
} WpeHostInitAsk;

#define WPE_HOST_INIT_OK       0          /* an init event that asks for nothing wider */
#define WPE_HOST_INIT_NOT_INIT 1          /* some other event: not judged */
#define WPE_HOST_INIT_REFUSED  (-1)       /* a widening the editor does not allow (a tool it refused, a looser mode): the session ends */
#define WPE_HOST_INIT_NOTE     2          /* an MCP server, hook or plug-in of the engine's own settings: @why says so, the session goes on */

#define WPE_HOST_INIT_WHY_MAX 320

/**
 * wpe_host_init_gate - Judge one parsed event of a hosted engine.
 * @o: the event; @ask: what the editor asked for; @why, @n: receive the sentence for the pane.
 *
 * What the user gets: an engine that started with an MCP server, a hook, a plug-in or a tool they did not allow
 * is stopped before it runs anything, and the pane says what it was and what to do about it.
 * Return: one of WPE_HOST_INIT_*.
 */
int wpe_host_init_gate(struct json_object *o, const WpeHostInitAsk *ask, char *why, size_t n);

#endif /* WE_AI_HOSTINIT_H */
