# Task

Add a function `word_count` to the text library.

- Declare `int word_count(const char *s);` in `textkit.h` and define it in a
  new file `words.c`.
- It returns the number of words in `s`. A word is a run of characters other
  than space, tab and newline. `NULL` has no words.
- Add a test program `check_words.c` (a new file) that checks it on at least
  four different strings, one of them empty.
- Extend the `Makefile` so that `make` builds both `check_trim` and
  `check_words`, and `make test` runs both.

Do not change `trim.c` or `check_trim.c`.
