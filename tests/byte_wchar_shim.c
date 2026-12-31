/* byte_wchar_shim.c -- the wide characters of macOS and the BSDs on Linux.
 *
 * In an 8-bit locale their C library makes a wide character of a byte by
 * keeping its number, so KOI8-R's D6 is 0xD6 and not U+0436, and it can write
 * and measure no wide character above FF.  Put in front of the editor
 * (LD_PRELOAD), this library answers so in an 8-bit locale and passes every
 * other locale on.
 */
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <wchar.h>

#define BYTE_LAST     0xFF
#define ASCII_LAST    0x7E
#define ASCII_SPACE   0x20
#define HIGH_LETTER   0xA0      /* below it, from 7F on, are controls */
#define FAILED        ((size_t)-1)

static int is_8bit(void)
{
	return MB_CUR_MAX == 1;
}

wint_t btowc(int c)
{
	static wint_t (*real)(int);

	if (is_8bit())
		return c >= 0 && c <= BYTE_LAST ? (wint_t)c : WEOF;
	if (!real)
		real = (wint_t (*)(int))dlsym(RTLD_NEXT, "btowc");
	return real(c);
}

int wcwidth(wchar_t wc)
{
	static int (*real)(wchar_t);

	if (is_8bit()) {
		if (wc == 0)
			return 0;
		return (wc >= ASCII_SPACE && wc <= ASCII_LAST) ||
		       (wc >= HIGH_LETTER && wc <= BYTE_LAST) ? 1 : -1;
	}
	if (!real)
		real = (int (*)(wchar_t))dlsym(RTLD_NEXT, "wcwidth");
	return real(wc);
}

size_t wcrtomb(char *s, wchar_t wc, mbstate_t *ps)
{
	static size_t (*real)(char *, wchar_t, mbstate_t *);

	if (is_8bit() && s) {
		if (wc < 0 || wc > BYTE_LAST) {
			errno = EILSEQ;
			return FAILED;
		}
		*s = (char)wc;
		return 1;
	}
	if (!real)
		real = (size_t (*)(char *, wchar_t, mbstate_t *))dlsym(RTLD_NEXT, "wcrtomb");
	return real(s, wc, ps);
}
