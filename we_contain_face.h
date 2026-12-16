/* we_contain_face.h -- the command line of xwpe-contain.
 *
 *   xwpe-contain --workspace DIR [--shape tool|cli] [--rw PATH]... [--ro PATH]...
 *                [--mask PATH]... [--discard PATH]... [--swap SRC:DST]...
 *                [--net off|endpoint|open] [--forward PORT] [--env NAME=VALUE]...
 *                [--report] -- PROGRAM [ARGUMENT...]
 *
 * Runs PROGRAM held by the same code as the assistant's own commands
 * (we_contain.c): the evaluation lanes and the editor are contained by one
 * owner, so a lane's result and an editor's run compare fairly.  This file
 * reads the words and judges nothing: what a shape holds, which places are
 * allowed and what a refusal says belong to the owner.
 *
 * Exit status:
 *   the command's own exit number, or 128+N when signal N ended it;
 *   64   the command line is wrong (nothing was started);
 *   66   a folder or place it names is not there (nothing was started);
 *   69   the start was refused: this build cannot hold what was asked, or
 *        the containment mode (XWPE_AI_CONTAIN=strict) cannot hold it on this
 *        system, or the sandbox would not hold the command (nothing ran);
 *   70   the command's end was not seen;
 *   126  the program was found but could not be run;
 *   127  the program was not found.
 *
 * With --report the first line on the standard output is
 *   xwpe-contain: mode=<m> shape=<s> fs=... net=... ipc=... pid=... (we_contain.h)
 * and the command's output (its standard error is merged into it) follows.
 * The command's standard input is /dev/null.
 *
 * Pure C: the C tests link the parser without the process.
 */
#ifndef WE_CONTAIN_FACE_H
#define WE_CONTAIN_FACE_H

#include <stddef.h>
#include "we_contain.h"

#define WPE_FACE_EXIT_USAGE      64
#define WPE_FACE_EXIT_NO_PLACE   66
#define WPE_FACE_EXIT_REFUSED    69
#define WPE_FACE_EXIT_END_LOST   70
#define WPE_FACE_EXIT_OUT_LOST   71   /* the command ended well but its output could not all be delivered */
#define WPE_FACE_EXIT_NOT_RUN    126
#define WPE_FACE_EXIT_NOT_FOUND  127

/* The words of the command line that are not options of the owner's (we_contain.h). */
#define WPE_FACE_NAME         "xwpe-contain"
#define WPE_FACE_SHAPE_TOOL   "tool"
#define WPE_FACE_SHAPE_CLI    "cli"
#define WPE_FACE_NET_OFF      "off"
#define WPE_FACE_NET_ENDPOINT "endpoint"
#define WPE_FACE_NET_OPEN     "open"
#define WPE_FACE_HELP_LONG    "--help"
#define WPE_FACE_HELP_SHORT   "-h"
#define WPE_FACE_REPORT_HEAD  "xwpe-contain: "     /* what --report's line begins with */

#define WPE_FACE_PLACES_MAX   64       /* the most of each repeated option */
#define WPE_FACE_PORT_MAX     65535

#define WPE_FACE_USAGE \
 "usage: xwpe-contain --workspace DIR [--shape tool|cli] [--rw PATH]... [--ro PATH]...\n" \
 "                    [--mask PATH]... [--discard PATH]... [--swap SRC:DST]...\n" \
 "                    [--net off|endpoint|open] [--forward PORT] [--env NAME=VALUE]...\n" \
 "                    [--report] -- PROGRAM [ARGUMENT...]\n"

/* What wpe_face_parse found besides a lane. */
#define WPE_FACE_PARSED  0   /* a lane and a command */
#define WPE_FACE_BAD     1   /* the line is wrong: the sentence is in @err */
#define WPE_FACE_HELP    2   /* the user asked for the usage */

int wpe_face_wanted(int argc, char **argv);
int wpe_face_parse(WpeContainLane *lane, int argc, char **argv, int *first, char *err, size_t n);
int wpe_face_main(int argc, char **argv);

#endif /* WE_CONTAIN_FACE_H */
