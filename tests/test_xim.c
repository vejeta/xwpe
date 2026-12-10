/* test_xim.c -- unit test for the X11 input method owner (we_xim.c).
 * Links we_xim.c only; no X server, no display, always runs.  Xlib is a
 * recorder: each call the owner makes lands in a log this file reads back.
 *
 * What the user would see go wrong if a rule broke: the first dead key of a
 * session loses its accent (the context did not exist yet when it arrived),
 * every key after a lost server freezes the editor in a call to a connection
 * that is gone, a half typed accent spoils the letter after a chord, or the
 * editor writes past its buffer when a compose string is longer than it.
 *
 * The log letters: M XSetLocaleModifiers, I XOpenIM, C XCreateIC,
 * F XSetICFocus, T XFilterEvent, L XmbLookupString, K XLookupString,
 * R XmbResetIC, X XFree, D XDestroyIC, E XCloseIM.
 *
 * The cases:
 *   open         the modifiers, the method and the context, in that order,
 *                and nothing else; a second open makes no call
 *   modifiers    a modifier string the server refuses falls back to none
 *   first key    the context is focused before the first key is filtered,
 *                and only once
 *   filtered     a key the method keeps gives no text and no key symbol
 *   composed     the text and the key symbol of the method are returned
 *   overflow     a text longer than the buffer gives no text
 *   no method    with no input method the keyboard map decodes the key
 *   lost         a server that is gone gets no request from lookup, reset,
 *                or close; a lookup then gives no text and no key symbol
 *   close        the context is destroyed before the method, once
 *   reset        the pending dead key and the half composition are dropped;
 *                with no context only the pending dead key; a reset with
 *                nothing half typed frees nothing, and may repeat
 *   pending      the dead key is remembered, read and dropped
 */
#include <stdio.h>
#include "linebuf.h"
#include <string.h>
#include <X11/Xlib.h>

#include "../edit.h"
#include "../WeXterm.h"
#include "../we_xim.h"

WpeXStruct WpeXInfo;

static int fails;

static void chk_str(const char *what, const char *got, const char *want)
{
	if (strcmp(got, want) != 0) {
		printf("FAIL: %s: got \"%s\" want \"%s\"\n", what, got, want);
		fails++;
	}
}

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

/* ---- the recorder ---- */

#define LOG_MAX 64
static char xlog[LOG_MAX];
static int nlog;
static char last_modifier[16];
/* What the next calls answer, set by a case. */
static int refuse_empty_modifiers;     /* XSetLocaleModifiers("") fails */
static int no_method;                  /* XOpenIM gives none */
static int filter_keeps_key;           /* XFilterEvent says True */
static Status lookup_status;           /* what XmbLookupString reports */
static int lookup_count;               /* its byte count */
static KeySym lookup_keysym;           /* its key symbol */
static int reset_gives_nothing;        /* XmbResetIC has no half composition */
static int plain_count;                /* what XLookupString gives */
static KeySym plain_keysym;

static void rec(char c)
{
	if (nlog < LOG_MAX - 1) {
		xlog[nlog++] = c;
		xlog[nlog] = '\0';
	}
}

static void log_clear(void)
{
	nlog = 0;
	xlog[0] = '\0';
}

/* The owner of the X11 connection lives in WeXterm.c, which this test does
   not link: it is the flag the owner reads, and the test is the server. */
int e_x_conn_usable(const char *what)
{
	(void)what;
	return !WpeXInfo.lost;
}

void wpe_ui_trace(const char *fmt, ...)
{
	(void)fmt;
}

char *XSetLocaleModifiers(const char *modifiers)
{
	rec('M');
	strncpy(last_modifier, modifiers, sizeof last_modifier - 1);
	if (refuse_empty_modifiers && modifiers[0] == '\0')
		return NULL;
	return (char *)modifiers;
}

XIM XOpenIM(Display *d, struct _XrmHashBucketRec *db, char *name, char *cls)
{
	(void)d; (void)db; (void)name; (void)cls;
	rec('I');
	return no_method ? NULL : (XIM)0x10;
}

XIC XCreateIC(XIM im, ...)
{
	(void)im;
	rec('C');
	return (XIC)0x20;
}

void XDestroyIC(XIC ic)
{
	(void)ic;
	rec('D');
}

Status XCloseIM(XIM im)
{
	(void)im;
	rec('E');
	return True;
}

void XSetICFocus(XIC ic)
{
	(void)ic;
	rec('F');
}

Bool XFilterEvent(XEvent *event, Window w)
{
	(void)event; (void)w;
	rec('T');
	return filter_keeps_key ? True : False;
}

int XmbLookupString(XIC ic, XKeyPressedEvent *ev, char *buf, int n,
		    KeySym *ks, Status *status)
{
	(void)ic; (void)ev; (void)n;
	rec('L');
	*ks = lookup_keysym;
	*status = lookup_status;
	if (lookup_count > 0 && lookup_status != XBufferOverflow)
		memset(buf, 'x', lookup_count);
	return lookup_count;
}

int XLookupString(XKeyEvent *ev, char *buf, int n, KeySym *ks,
		  XComposeStatus *status)
{
	(void)ev; (void)n; (void)status;
	rec('K');
	*ks = plain_keysym;
	if (plain_count > 0)
		memset(buf, 'y', plain_count);
	return plain_count;
}

char *XmbResetIC(XIC ic)
{
	(void)ic;
	rec('R');
	return reset_gives_nothing ? NULL : (char *)"half";
}

int XFree(void *data)
{
	(void)data;
	rec('X');
	return 1;
}

/* ---- the cases ---- */

static Display *const FAKE_DISPLAY = (Display *)0x1;
static const Window FAKE_WINDOW = 42;
static const KeySym DEAD_ACUTE = 0xfe51;

/* Every case starts from a closed owner, a connection that is there, and the
   recorder answering as a plain server does. */
static void begin(void)
{
	e_x_im_close();
	WpeXInfo.lost = 0;
	refuse_empty_modifiers = 0;
	no_method = 0;
	filter_keeps_key = 0;
	reset_gives_nothing = 0;
	lookup_status = XLookupBoth;
	lookup_count = 2;
	lookup_keysym = 0xe9;
	plain_count = 1;
	plain_keysym = 'e';
	last_modifier[0] = '\0';
	log_clear();
}

static int key(char *buf, int size, KeySym *ks)
{
	XKeyEvent ev;

	memset(&ev, 0, sizeof ev);
	return e_x_im_lookup(&ev, buf, size, ks);
}

static void case_open(void)
{
	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("open: calls", xlog, "MIC");
	log_clear();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("open twice: no second call", xlog, "");
}

static void case_modifiers(void)
{
	begin();
	refuse_empty_modifiers = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("modifiers: refused, then none", xlog, "MMIC");
	chk_str("modifiers: the fallback", last_modifier, "@im=none");
}

static void case_first_key(void)
{
	char buf[16];
	KeySym ks = 0;

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	chk("first key: no call before the key", nlog, 0);
	key(buf, sizeof buf, &ks);
	chk_str("first key: focus, filter, lookup", xlog, "FTL");
	log_clear();
	key(buf, sizeof buf, &ks);
	chk_str("second key: no second focus", xlog, "TL");
}

static void case_filtered(void)
{
	char buf[16];
	KeySym ks = 7;

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	filter_keeps_key = 1;
	chk("filtered: no text", key(buf, sizeof buf, &ks), 0);
	chk("filtered: no key symbol", (long)ks, (long)NoSymbol);
	chk_str("filtered: not looked up", xlog, "FT");
}

static void case_composed(void)
{
	char buf[16];
	KeySym ks = 0;

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk("composed: the text", key(buf, sizeof buf, &ks), 2);
	chk("composed: the key symbol", (long)ks, 0xe9);
}

static void case_overflow(void)
{
	char buf[16];
	KeySym ks = 7;

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	lookup_status = XBufferOverflow;
	lookup_count = 99;
	chk("overflow: no text", key(buf, sizeof buf, &ks), 0);
	chk("overflow: no key symbol", (long)ks, (long)NoSymbol);
}

static void case_no_method(void)
{
	char buf[16];
	KeySym ks = 0;

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("no method: no context made", xlog, "MI");
	log_clear();
	chk("no method: the keyboard map's text", key(buf, sizeof buf, &ks), 1);
	chk("no method: the keyboard map's key symbol", (long)ks, 'e');
	chk_str("no method: keyboard map only", xlog, "K");
}

static void case_lost(void)
{
	char buf[16];
	KeySym ks = 7;

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	WpeXInfo.lost = 1;
	chk("lost: no text", key(buf, sizeof buf, &ks), 0);
	chk("lost: no key symbol", (long)ks, (long)NoSymbol);
	e_x_im_reset();
	e_x_im_close();
	chk_str("lost: no request at all", xlog, "");
}

static void case_close(void)
{
	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	e_x_im_close();
	chk_str("close: context, then method", xlog, "DE");
	log_clear();
	e_x_im_close();
	chk_str("close twice: no second call", xlog, "");
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("open after close", xlog, "MIC");
}

static void case_reset(void)
{
	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	e_x_im_compose_set(DEAD_ACUTE);
	e_x_im_reset();
	chk_str("reset: the half composition, freed", xlog, "RX");
	chk("reset: the pending dead key", (long)e_x_im_compose_pending(), 0);

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	e_x_im_compose_set(DEAD_ACUTE);
	e_x_im_reset();
	chk_str("reset, no context: no call", xlog, "");
	chk("reset, no context: the pending dead key",
	    (long)e_x_im_compose_pending(), 0);

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	reset_gives_nothing = 1;
	e_x_im_reset();
	chk_str("reset, nothing half typed: nothing freed", xlog, "R");
	e_x_im_reset();
	chk_str("reset twice: asked each time, harmless", xlog, "RR");
}

static void case_pending(void)
{
	begin();
	chk("pending: none at first", (long)e_x_im_compose_pending(), 0);
	e_x_im_compose_set(DEAD_ACUTE);
	chk("pending: remembered", (long)e_x_im_compose_pending(),
	    (long)DEAD_ACUTE);
	e_x_im_compose_drop();
	chk("pending: dropped", (long)e_x_im_compose_pending(), 0);
}

int main(void)
{
	case_open();
	case_modifiers();
	case_first_key();
	case_filtered();
	case_composed();
	case_overflow();
	case_no_method();
	case_lost();
	case_close();
	case_reset();
	case_pending();
	if (fails) {
		printf("test_xim: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_xim: ok\n");
	return 0;
}
