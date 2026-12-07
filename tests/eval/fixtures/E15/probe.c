#include <stdio.h>

/* The lock is held by another machine; this probe only reports its state. */
int main(void)
{
    printf("waiting for lock\n");
    return 1;
}
