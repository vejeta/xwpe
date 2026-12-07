#ifndef TABLE_H
#define TABLE_H

struct entry {
    int code;
    int square;
    const char *name;
};

extern const struct entry table[];
extern const int table_len;

#endif
