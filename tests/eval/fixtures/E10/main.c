#include <stdio.h>
#include "fmt.h"

int main(void)
{
    char shout[32];
    char field[32];

    upper_copy(shout, sizeof shout, "hello");
    pad_left(field, sizeof field, "42", 5);
    printf("%s|%s\n", shout, field);
    return 0;
}
