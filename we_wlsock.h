/* we_wlsock.h -- the one owner of reading the Wayland socket.
 *
 * Private to the Wayland translation units.  Nothing else calls
 * wl_display_prepare_read, wl_display_read_events, wl_display_cancel_read or
 * wl_display_get_fd: this owner does, and tests/check-wayland-frame.sh fails
 * the build when another file does.
 *
 * What the user gets: the compositor is never left with a full socket while
 * the editor works on a large file or folder.  A reader thread moves the
 * bytes from the socket into libwayland's queues and does nothing else (it
 * delivers nothing, sends nothing, touches no editor data); only the main
 * thread delivers events.  When the compositor ends the connection, every
 * event it sent before is still delivered, so the typed keys that were not
 * applied are counted, and the end is told by this owner.
 *
 * Order of a read, for both readers: prepare, look, poll, read or cancel.
 */
#ifndef WE_WLSOCK_H
#define WE_WLSOCK_H

#ifdef HAVE_WAYLAND

#include <wayland-client.h>

/* What wpe_wlsock_read says. */
#define WPE_WLSOCK_READ_OK       0    /* read, or nothing to read */
#define WPE_WLSOCK_READ_BROKEN  (-1)  /* the connection is over (errno says how) */
#define WPE_WLSOCK_READ_DELIVER 1     /* events wait in the default queue: deliver, ask again */

int  wpe_wlsock_start(struct wl_display *d);
void wpe_wlsock_stop(void);
int  wpe_wlsock_wait_fd(struct wl_display *d);
void wpe_wlsock_take(void);
int  wpe_wlsock_read(struct wl_display *d);
long wpe_wlsock_total(void);

#ifdef WPE_WLSOCK_TEST_ENTRY
void wpe_wlsock_test_bound(long bytes);
#endif

#endif /* HAVE_WAYLAND */
#endif
