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
 * The log letters: M XSetLocaleModifiers, I XOpenIM,
 * Q XGetIMValues, C XCreateIC,
 * F XSetICFocus, T XFilterEvent, L XmbLookupString, K XLookupString,
 * R XmbResetIC, X XFree, D XDestroyIC, E XCloseIM.
 *
 * The cases:
 *   open         the modifiers, the method and the context, in that order,
 *                and nothing else; a second open makes no call
 *   styles       the context is asked for with the best style the method
 *                offers, and not at all when it offers none of the editor's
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
 *   pending      with no context the dead key is remembered, combines with
 *                the next letter and is dropped by it
 *   own table    with no context the lookup itself composes the accent
 *                (case_own_table_composes_in_lookup) and a modifier between
 *                the dead key and the letter keeps it
 *                (case_own_table_modifier_does_not_cancel)
 *   focus        a focus event before the open does nothing; FocusIn focuses
 *                the context once and a key then claims nothing; FocusOut
 *                resets the input method (the half composition is dropped),
 *                drops the pending dead key (also with no context) and
 *                unfocuses the context, and the next key claims the focus
 *                again; events of a grab and events after a lost server
 *                change nothing
 *   hint         on XQuartz (vendor or display name) with no Alt bound the
 *                press of an Option key (group shift, Mode_switch) gives the
 *                one-line hint once; another key, an Alt that is bound and
 *                another server give none
 *   alt          the Alt bit of a key's state is kept when no Alt key is
 *                known to be down, or when a key of a side that acts as Alt
 *                is; it goes when only keys of the other side are down; by
 *                default the left side acts; right, both and none are read
 *                back; Meta_L and Meta_R count as their sides, other
 *                modifiers as nothing; a FocusOut forgets the keys held
 */
#include <stdarg.h>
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
static char plain_char = 'y';          /* the byte it gives */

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

/* What the method offers: the pair every X.Org library has, unless a case
   says otherwise. */
static XIMStyle offered_pairs[] = { XIMPreeditNone | XIMStatusNone,
                                    XIMPreeditNothing | XIMStatusNothing };
static XIMStyles offered = { 2, offered_pairs };
static XIMStyle asked_style;           /* the style XCreateIC was given */

char *XGetIMValues(XIM im, ...)
{
	va_list ap;
	char *name;

	(void)im;
	rec('Q');
	va_start(ap, im);
	name = va_arg(ap, char *);
	if (strcmp(name, XNQueryInputStyle) == 0) {
		*va_arg(ap, XIMStyles **) = &offered;
		name = NULL;
	}
	va_end(ap);
	return name;
}

XIC XCreateIC(XIM im, ...)
{
	va_list ap;

	(void)im;
	rec('C');
	va_start(ap, im);
	if (strcmp(va_arg(ap, char *), XNInputStyle) == 0)
		asked_style = va_arg(ap, XIMStyle);
	va_end(ap);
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

void XUnsetICFocus(XIC ic)
{
	(void)ic;
	rec('U');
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
		memset(buf, plain_char, plain_count);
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
	plain_char = 'y';
	last_modifier[0] = '\0';
	log_clear();
}

static int key(char *buf, int size, KeySym *ks)
{
	XKeyEvent ev;

	memset(&ev, 0, sizeof ev);
	return e_x_im_lookup(&ev, buf, size, ks);
}

/* A key the keyboard map gives as @keysym with @count bytes of @ch, decoded
   with no input method context (the editor's own dead key table). */
static int plain_key(KeySym keysym, int count, char ch, KeySym *ks)
{
	char buf[16];

	plain_keysym = keysym;
	plain_count = count;
	plain_char = ch;
	return key(buf, sizeof buf, ks);
}

/* The dead acute pressed with no context: the own table now waits. */
static void arm_dead(void)
{
	KeySym ks;

	plain_key(DEAD_ACUTE, 0, 'y', &ks);
}

/* How many bytes the letter e gives now: 2 when a dead key was waiting for
   it (the accented letter), 1 when not.  It uses up what was waiting. */
static int letter_e_gives(void)
{
	KeySym ks;

	return plain_key('e', 1, 'e', &ks);
}

static void case_open(void)
{
	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("open: calls", xlog, "MIQXC");
	chk("open: the best style", (long)asked_style,
	    (long)(XIMPreeditNothing | XIMStatusNothing));
	log_clear();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("open twice: no second call", xlog, "");
}

/* The styles AIX's library offers, and a method with none the editor can
   work with. */
static void case_styles(void)
{
	XIMStyle kept[2] = { offered_pairs[0], offered_pairs[1] };

	begin();
	offered_pairs[0] = XIMPreeditNone | XIMStatusNone;
	offered_pairs[1] = XIMPreeditNothing | XIMStatusNone;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("styles: no status window, a context", xlog, "MIQXC");
	chk("styles: the pair both have", (long)asked_style,
	    (long)(XIMPreeditNothing | XIMStatusNone));
	begin();
	offered_pairs[0] = XIMPreeditArea | XIMStatusArea;
	offered_pairs[1] = XIMPreeditCallbacks | XIMStatusCallbacks;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("styles: none in common, no context", xlog, "MIQX");
	offered_pairs[0] = kept[0];
	offered_pairs[1] = kept[1];
}

static void case_modifiers(void)
{
	begin();
	refuse_empty_modifiers = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk_str("modifiers: refused, then none", xlog, "MMIQXC");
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
	chk_str("open after close", xlog, "MIQXC");
}

static void case_reset(void)
{
	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	e_x_im_reset();
	chk_str("reset: the half composition, freed", xlog, "RX");

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	arm_dead();
	log_clear();
	e_x_im_reset();
	chk_str("reset, no context: no call", xlog, "");
	chk("reset, no context: the pending dead key is dropped",
	    letter_e_gives(), 1);

	begin();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	reset_gives_nothing = 1;
	e_x_im_reset();
	chk_str("reset, nothing half typed: nothing freed", xlog, "R");
	e_x_im_reset();
	chk_str("reset twice: asked each time, harmless", xlog, "RR");
}

static void focus_event(int type, int mode)
{
	XFocusChangeEvent ev;

	memset(&ev, 0, sizeof ev);
	ev.type = type;
	ev.mode = mode;
	e_x_im_focus_event(&ev);
}

static void case_focus(void)
{
	char buf[16];
	KeySym ks = 0;

	begin();
	focus_event(FocusIn, NotifyNormal);
	chk_str("focus before open: no call", xlog, "");

	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	log_clear();
	focus_event(FocusIn, NotifyNormal);
	chk_str("focus in: the context is focused", xlog, "F");
	log_clear();
	key(buf, sizeof buf, &ks);
	chk_str("key after focus in: no second focus", xlog, "TL");

	log_clear();
	focus_event(FocusOut, NotifyNormal);
	chk_str("focus out: the half composition reset and freed, then unfocused",
	    xlog, "RXU");

	log_clear();
	key(buf, sizeof buf, &ks);
	chk_str("key after focus out: focus claimed again", xlog, "FTL");

	log_clear();
	focus_event(FocusOut, NotifyGrab);
	focus_event(FocusIn, NotifyUngrab);
	chk_str("focus events of a grab are ignored", xlog, "");

	WpeXInfo.lost = 1;
	focus_event(FocusOut, NotifyNormal);
	chk_str("focus after a lost server: no request", xlog, "");

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	arm_dead();
	log_clear();
	focus_event(FocusOut, NotifyNormal);
	chk_str("focus out, no context: no call", xlog, "");
	chk("focus out, no context: the pending dead key is dropped",
	    letter_e_gives(), 1);

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	arm_dead();
	log_clear();
	focus_event(FocusOut, NotifyGrab);
	chk("focus out of a grab: the pending dead key stays",
	    letter_e_gives(), 2);
}

/* The hint a server of this vendor gets, or "" for none, for a key. */
static const char *hint_for(KeySym keysym)
{
	const char *hint = e_x_im_option_hint_take(keysym);

	return hint ? hint : "";
}

static void case_option_hint(void)
{
	const KeySym GROUP_SHIFT = 0xfe06;
	const KeySym MODE_SWITCH = 0xff7e;

	begin();
	e_x_im_option_hint_arm("The XQuartz Project", ":0", 0);
	chk("hint: XQuartz with no Alt bound is armed",
	    e_x_im_option_hint_armed(), 1);
	chk_str("hint: another key says nothing", hint_for(XK_a), "");
	chk_str("hint: the Option key says it", hint_for(GROUP_SHIFT),
	        E_X_OPTION_HINT_TEXT);
	chk_str("hint: and only once", hint_for(GROUP_SHIFT), "");
	chk("hint: taken, no longer armed", e_x_im_option_hint_armed(), 0);

	e_x_im_option_hint_arm("The XQuartz Project", ":0", 0);
	chk_str("hint: Mode_switch is an Option key too", hint_for(MODE_SWITCH),
	        E_X_OPTION_HINT_TEXT);

	e_x_im_option_hint_arm("The X.Org Foundation", "/private/tmp/org.xquartz:0",
	                       0);
	chk("hint: the launcher's display name tells XQuartz",
	    e_x_im_option_hint_armed(), 1);

	e_x_im_option_hint_arm("The XQuartz Project", ":0", 1);
	chk("hint: never when an Alt key is bound",
	    e_x_im_option_hint_armed(), 0);
	chk_str("hint: and so no text", hint_for(GROUP_SHIFT), "");

	e_x_im_option_hint_arm("The X.Org Foundation", ":0", 0);
	chk("hint: never on another server", e_x_im_option_hint_armed(), 0);
	e_x_im_option_hint_arm(NULL, NULL, 0);
	chk("hint: nothing known, nothing said", e_x_im_option_hint_armed(), 0);
}

static void case_alt_state(void)
{
	const unsigned int ALT = Mod1Mask;
	const unsigned int OTHER = ShiftMask | ControlMask;

	begin();
	e_x_im_set_alt_sides(E_X_ALT_LEFT);
	e_x_im_note_modifier(XK_Alt_L, 0);
	e_x_im_note_modifier(XK_Alt_R, 0);
	chk("alt: a state without the bit is as it was",
	    e_x_im_alt_state(OTHER, ALT), OTHER);
	chk("alt: the bit with no Alt key known to be down is kept",
	    e_x_im_alt_state(ALT | OTHER, ALT), ALT | OTHER);

	e_x_im_note_modifier(XK_Alt_L, 1);
	chk("alt: the left key acts as Alt by default",
	    e_x_im_alt_state(ALT | OTHER, ALT), ALT | OTHER);
	e_x_im_note_modifier(XK_Alt_L, 0);

	e_x_im_note_modifier(XK_Alt_R, 1);
	chk("alt: the right key composes by default",
	    e_x_im_alt_state(ALT | OTHER, ALT), OTHER);
	e_x_im_note_modifier(XK_Meta_L, 1);
	chk("alt: Meta_L is a left key too",
	    e_x_im_alt_state(ALT, ALT), ALT);
	e_x_im_note_modifier(XK_Meta_L, 0);
	e_x_im_note_modifier(XK_Alt_R, 0);
	chk("alt: both let go is as no key known",
	    e_x_im_alt_state(ALT, ALT), ALT);

	e_x_im_note_modifier(XK_Meta_R, 1);
	chk("alt: Meta_R is a right key too",
	    e_x_im_alt_state(ALT, ALT), 0);
	e_x_im_note_modifier(XK_Meta_R, 0);
	e_x_im_note_modifier(XK_Shift_L, 1);
	chk("alt: another modifier changes nothing",
	    e_x_im_alt_state(ALT, ALT), ALT);

	e_x_im_set_alt_sides(E_X_ALT_RIGHT);
	e_x_im_note_modifier(XK_Alt_L, 1);
	chk("alt: with the right side as Alt the left key composes",
	    e_x_im_alt_state(ALT, ALT), 0);
	e_x_im_note_modifier(XK_Alt_R, 1);
	chk("alt: and the right key is Alt",
	    e_x_im_alt_state(ALT, ALT), ALT);

	e_x_im_set_alt_sides(E_X_ALT_BOTH);
	e_x_im_note_modifier(XK_Alt_R, 0);
	chk("alt: with both sides either key is Alt",
	    e_x_im_alt_state(ALT, ALT), ALT);

	e_x_im_set_alt_sides(E_X_ALT_NONE);
	chk("alt: with none no key is Alt",
	    e_x_im_alt_state(ALT, ALT), 0);
	e_x_im_note_modifier(XK_Alt_L, 0);
	chk("alt: with none even an unknown key is not",
	    e_x_im_alt_state(ALT, ALT), 0);
	chk("alt: the sides read back", e_x_im_alt_sides(), E_X_ALT_NONE);

	e_x_im_set_alt_sides(E_X_ALT_LEFT);
	e_x_im_note_modifier(XK_Alt_R, 1);
	log_clear();
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	focus_event(FocusOut, NotifyNormal);
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk("alt: a FocusOut forgets the keys held",
	    e_x_im_alt_state(ALT, ALT), ALT);

	/* An Alt released during a window manager's keyboard grab (Alt-Tab
	   back) is never seen: the grab's focus events forget it too. */
	e_x_im_note_modifier(XK_Alt_R, 1);
	focus_event(FocusIn, NotifyGrab);
	chk("alt: a FocusIn of a grab forgets the keys held",
	    e_x_im_alt_state(ALT, ALT), ALT);
	e_x_im_note_modifier(XK_Alt_R, 1);
	focus_event(FocusOut, NotifyUngrab);
	chk("alt: a FocusOut of a grab's end forgets the keys held",
	    e_x_im_alt_state(ALT, ALT), ALT);
	e_x_im_note_modifier(XK_Alt_R, 1);
	log_clear();
	focus_event(FocusIn, NotifyWhileGrabbed);
	chk("alt: any focus event forgets them, the context is left alone",
	    e_x_im_alt_state(ALT, ALT), ALT);
}

static void case_pending(void)
{
	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	chk("pending: none at first", letter_e_gives(), 1);
	arm_dead();
	chk("pending: remembered, the letter is accented", letter_e_gives(), 2);
	chk("pending: dropped by the letter", letter_e_gives(), 1);
}

/* The editor's own table runs inside the lookup when there is no context. */
static void case_own_table_composes_in_lookup(void)
{
	char buf[16];
	KeySym ks = 0;
	int count;

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	count = plain_key(DEAD_ACUTE, 0, 'y', &ks);
	chk("own table: the dead key types nothing", count, 0);
	chk("own table: and has no key symbol", (long)ks, (long)NoSymbol);
	plain_keysym = 'e';
	plain_count = 1;
	plain_char = 'e';
	count = key(buf, sizeof buf, &ks);
	chk("own table: the accented letter is two bytes", count, 2);
	chk("own table: first byte", (unsigned char)buf[0], 0xc3);
	chk("own table: second byte", (unsigned char)buf[1], 0xa9);
	chk("own table: its key symbol", (long)ks, 0xe9);
}

/* A modifier between the dead key and the letter does not lose the accent. */
static void case_own_table_modifier_does_not_cancel(void)
{
	char buf[16];
	KeySym ks = 0;
	int count;

	begin();
	no_method = 1;
	e_x_im_open(FAKE_DISPLAY, FAKE_WINDOW);
	plain_key(DEAD_ACUTE, 0, 'y', &ks);
	count = plain_key(XK_Shift_L, 0, 'y', &ks);
	chk("own table, Shift: types nothing", count, 0);
	chk("own table, Shift: keeps its symbol", (long)ks, (long)XK_Shift_L);
	plain_keysym = 'E';
	plain_count = 1;
	plain_char = 'E';
	count = key(buf, sizeof buf, &ks);
	chk("own table, Shift: the capital with the accent is two bytes", count, 2);
	chk("own table, Shift: first byte", (unsigned char)buf[0], 0xc3);
	chk("own table, Shift: second byte", (unsigned char)buf[1], 0x89);
}

int main(void)
{
	case_open();
	case_styles();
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
	case_own_table_composes_in_lookup();
	case_own_table_modifier_does_not_cancel();
	case_focus();
	case_option_hint();
	case_alt_state();
	if (fails) {
		printf("test_xim: %d failure(s)\n", fails);
		return 1;
	}
	printf("test_xim: ok\n");
	return 0;
}
