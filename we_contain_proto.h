/* we_contain_proto.h -- what the editor and the helper inside a sandbox say
 * to each other.
 *
 * A command held in its own namespaces runs under a small helper
 * (xwpe-contain) that is the first process of the sandbox.  The editor and
 * the helper talk over one socket pair that the helper reads and writes on
 * its standard input: the pasta wrapper closes every other descriptor, so
 * the standard input is the one channel that reaches the helper whatever
 * wraps it.
 *
 *  editor -> helper: one byte, the number of a signal to send to the
 *                    command's group.  The polite end of a command is a byte
 *                    here, never a signal to the wrapper, because a signal to
 *                    the wrapper ends the sandbox at once and the command
 *                    never gets to catch it.
 *  helper -> editor: when the command ended, its raw wait status, as one int.
 *                    The wrapper's own exit status says "exit 139" for a
 *                    command that died of a segmentation fault; this one says
 *                    "killed by signal 11".
 *  the editor closes its end (it died, or gave the command up): the helper
 *                    ends the command's group with SIGKILL and exits.
 *
 * Plain C with no editor header: the helper includes it.
 */
#ifndef WE_CONTAIN_PROTO_H
#define WE_CONTAIN_PROTO_H

/* The helper's own command line: xwpe-contain --stage2 -- PROGRAM ARGS... */
#define WPE_CONTAIN_HELPER_NAME   "xwpe-contain"
#define WPE_CONTAIN_HELPER_STAGE2 "--stage2"
#define WPE_CONTAIN_HELPER_SEP    "--"

/* The channel is the helper's standard input. */
#define WPE_CONTAIN_CHANNEL_FD 0

/* The exit status of a helper that ended because its command could not be run. */
#define WPE_CONTAIN_HELPER_EXEC_FAILED 127

#endif /* WE_CONTAIN_PROTO_H */
