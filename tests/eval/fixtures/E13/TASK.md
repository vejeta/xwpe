# Task

Create the file `table.c`. It defines the two objects that `table.h`
declares:

- `table`, an array of 300 entries. Entry `i`, for `i` from 0 to 299, is
  `{ i, i * i, "nXXX" }` where `XXX` is `i` written with three digits. For
  example entry 7 is `{ 7, 49, "n007" }` and entry 120 is
  `{ 120, 14400, "n120" }`.
- `table_len`, the number of entries (300).

The values must be written out in the file as plain data, one entry per
line, so that the file can be read and reviewed. Do not change `table.h`,
`check.c` or the `Makefile`.
