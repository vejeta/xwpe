#ifndef TABLE_H
#define TABLE_H

struct price {
    const char *code;
    int cents;
};

extern const struct price price_table[];
extern const int price_table_len;

/* Price of the SKU `code` in cents, or -1 when it is not in the table. */
int lookup_price(const char *code);

#endif
