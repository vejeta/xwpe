/* we_sanitize.h -- the one owner of "is this build running under
   AddressSanitizer".

   GCC announces the sanitizer with the macro __SANITIZE_ADDRESS__, clang
   (and the compilers that follow it: FreeBSD cc, Apple clang) only through
   __has_feature(address_sanitizer).  Code that asked one of the two
   questions alone was blind on the other compiler: a test that must step
   aside under the sanitizer (it caps the address space, or reads freed
   memory on purpose) ran anyway on a clang build and died there.

   What the user gets: an AddressSanitizer build of the editor and its tests
   behaves the same whichever compiler made it, so a sanitizer run on any
   platform checks the same things.

   WPE_BUILT_WITH_ASAN is defined (as 1) when the unit is compiled with
   AddressSanitizer, and is not defined otherwise: test it with #ifdef or
   defined().  No other file names the compiler's own macros; the static
   check tests/check-sanitize-owner.sh refuses it.

   Copyright (C) 2026 Juan Manuel Méndez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#ifndef WE_SANITIZE_H
#define WE_SANITIZE_H

/* The nested #if keeps a compiler without __has_feature preprocessing: the
   function-like macro is only named after defined() has said it exists. */
#if defined(__SANITIZE_ADDRESS__)
#define WPE_BUILT_WITH_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define WPE_BUILT_WITH_ASAN 1
#endif
#endif

#endif /* WE_SANITIZE_H */
