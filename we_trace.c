/* we_trace.c -- implementation of the WPE_TRACE facility (see we_trace.h).
 *
 * The whole translation unit compiles to nothing unless WPE_TRACE is defined,
 * so it is safe to keep in the build at all times. */
#include "we_trace.h"

#ifdef WPE_TRACE

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>

#include "we_paint.h"   /* WPE_TRACE_OPEN_FLAGS, WPE_TRACE_FILE_MODE */
#include "we_write.h"   /* the size guard every trace line wears */

/* wpe_trace_file -- the lazily-opened append handle for the trace file.
 * Opened once, on the first trace, and only when $WPE_TRACE_FILE names a file
 * the user chose: with no name the trace is off, so a name fixed in a shared
 * folder is never written by a trace build.  It is opened with the trace
 * writer's own flags, so a program the editor starts never inherits the
 * descriptor.  Returns NULL (tracing silently off) if there is no name or the
 * file cannot be opened, and does not retry. */
static FILE *wpe_trace_file(void)
{
    static FILE *fp = NULL;
    static int tried = 0;

    if (!tried) {
        const char *path = getenv("WPE_TRACE_FILE");
        int fd;

        tried = 1;
        if (path && *path) {
            fd = open(path, O_WRONLY | WPE_TRACE_OPEN_AT_END,
                      WPE_TRACE_FILE_MODE);
            if (fd >= 0) {
                fp = fdopen(fd, "a");
                if (!fp)
                    close(fd);
            }
        }
    }
    return fp;
}

/* One record, flushed and written under the write owner's size guard: a trace
 * file that reached the session's limit costs the record, never the editor and
 * the text in it. */
void wpe_trace_write(const char *category, const char *fmt, ...)
{
    FILE *fp = wpe_trace_file();
    va_list ap;

    if (!fp)
        return;
    wpe_write_guard_enter();
    fprintf(fp, "[%s] ", category ? category : "?");
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fflush(fp);
    wpe_write_guard_leave();
}

#endif /* WPE_TRACE */
