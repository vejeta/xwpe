/* we_traceline.h -- the one writer of the editor's trace files.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   A trace is a file the user named in a variable ($XWPE_UI_TRACE,
   $XWPE_AI_TRACE, $XWPE_LSP_TRACE, $XWPE_WL_FRAME_TRACE, $WPE_TRACE_FILE) to
   read afterwards what the editor did.  Every line of every trace is written
   here, so two promises hold for all of them at once:

   - a trace file that reached the session's file size limit (`ulimit -f`),
     or a full disk, costs the line and never the editor or the text in it:
     the write wears the write owner's size guard (we_write.h);
   - a program the editor starts never inherits a descriptor of a trace file:
     every one is opened with close-on-exec.

   The unit needs only the owner of a formatted text (we_fmt.c), so every
   writer of a trace can link it, the units tested on their own included. */

#ifndef WE_TRACELINE_H
#define WE_TRACELINE_H

#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>

/* How a trace file is opened, besides O_WRONLY, which wpe_trace_open spells
   at the call: a line goes at the end of what is there, the file is made when
   it is not there, and a program the editor starts never inherits the
   descriptor. */
#define WPE_TRACE_OPEN_AT_END (O_APPEND | O_CREAT | O_CLOEXEC)
/* The bits a new trace file is asked to be, before the umask takes its share:
   a file of the user who traced the run. */
#define WPE_TRACE_FILE_MODE 0666

int  wpe_trace_open(const char *path);
void wpe_trace_put(int fd, const char *bytes, size_t len);
void wpe_trace_vput(int fd, const char *fmt, va_list ap);
void wpe_trace_vline(const char *path, const char *fmt, va_list ap);

#endif /* WE_TRACELINE_H */
