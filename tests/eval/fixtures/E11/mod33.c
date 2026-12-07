#include "lib.h"

static int mod33_scale(int x)
{
    return x * 33;
}

/* Pause for the i/o layer: grows with the queue. */
int backoff_ms_for_io(int queued)
{
    return 20 + queued * 5;
}

int mod33_value(int x)
{
    return mod33_scale(x) + 5;
}
