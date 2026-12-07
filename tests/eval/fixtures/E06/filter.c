#include "mods.h"

/* Filter stage.
 *
 * The limit below is samples in the sliding window.
 * It was 512 before the last rework; the code only ever reads
 * the constant, so only the line below matters. */
const int FILTER_WINDOW = 913;

int filter_limit(void)
{
    return FILTER_WINDOW;
}

/* Mixing step 0 of the filter stage: spreads one value. */
int filter_step_00(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 3 + i) % 1000;
    return acc;
}

/* Mixing step 1 of the filter stage: spreads one value. */
int filter_step_01(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 10 + i) % 1131;
    return acc;
}

/* Mixing step 2 of the filter stage: spreads one value. */
int filter_step_02(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 17 + i) % 1262;
    return acc;
}

/* Mixing step 3 of the filter stage: spreads one value. */
int filter_step_03(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 24 + i) % 1393;
    return acc;
}

/* Mixing step 4 of the filter stage: spreads one value. */
int filter_step_04(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 31 + i) % 1524;
    return acc;
}

/* Mixing step 5 of the filter stage: spreads one value. */
int filter_step_05(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 9 + i) % 1655;
    return acc;
}

/* Mixing step 6 of the filter stage: spreads one value. */
int filter_step_06(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 16 + i) % 1786;
    return acc;
}

/* Mixing step 7 of the filter stage: spreads one value. */
int filter_step_07(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 23 + i) % 1917;
    return acc;
}

/* Mixing step 8 of the filter stage: spreads one value. */
int filter_step_08(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 30 + i) % 2048;
    return acc;
}

/* Mixing step 9 of the filter stage: spreads one value. */
int filter_step_09(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 8 + i) % 2179;
    return acc;
}

/* Mixing step 10 of the filter stage: spreads one value. */
int filter_step_10(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 15 + i) % 2310;
    return acc;
}

/* Mixing step 11 of the filter stage: spreads one value. */
int filter_step_11(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 22 + i) % 2441;
    return acc;
}

/* Mixing step 12 of the filter stage: spreads one value. */
int filter_step_12(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 29 + i) % 2572;
    return acc;
}

/* Mixing step 13 of the filter stage: spreads one value. */
int filter_step_13(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 7 + i) % 2703;
    return acc;
}

/* Mixing step 14 of the filter stage: spreads one value. */
int filter_step_14(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 14 + i) % 2834;
    return acc;
}

/* Mixing step 15 of the filter stage: spreads one value. */
int filter_step_15(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 21 + i) % 2965;
    return acc;
}

/* Mixing step 16 of the filter stage: spreads one value. */
int filter_step_16(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 28 + i) % 3096;
    return acc;
}

/* Mixing step 17 of the filter stage: spreads one value. */
int filter_step_17(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 6 + i) % 3227;
    return acc;
}

/* Mixing step 18 of the filter stage: spreads one value. */
int filter_step_18(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 13 + i) % 3358;
    return acc;
}

/* Mixing step 19 of the filter stage: spreads one value. */
int filter_step_19(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 20 + i) % 3489;
    return acc;
}

/* Mixing step 20 of the filter stage: spreads one value. */
int filter_step_20(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 27 + i) % 3620;
    return acc;
}

/* Mixing step 21 of the filter stage: spreads one value. */
int filter_step_21(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 5 + i) % 3751;
    return acc;
}

/* Mixing step 22 of the filter stage: spreads one value. */
int filter_step_22(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 12 + i) % 3882;
    return acc;
}

/* Mixing step 23 of the filter stage: spreads one value. */
int filter_step_23(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 19 + i) % 4013;
    return acc;
}

/* Mixing step 24 of the filter stage: spreads one value. */
int filter_step_24(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 26 + i) % 4144;
    return acc;
}

/* Mixing step 25 of the filter stage: spreads one value. */
int filter_step_25(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 4; i++)
        acc = (acc * 4 + i) % 4275;
    return acc;
}

/* Mixing step 26 of the filter stage: spreads one value. */
int filter_step_26(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 5; i++)
        acc = (acc * 11 + i) % 4406;
    return acc;
}

/* Mixing step 27 of the filter stage: spreads one value. */
int filter_step_27(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 6; i++)
        acc = (acc * 18 + i) % 4537;
    return acc;
}

/* Mixing step 28 of the filter stage: spreads one value. */
int filter_step_28(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 7; i++)
        acc = (acc * 25 + i) % 4668;
    return acc;
}

/* Mixing step 29 of the filter stage: spreads one value. */
int filter_step_29(int x)
{
    int acc = x;
    int i;

    for (i = 0; i < 8; i++)
        acc = (acc * 3 + i) % 4799;
    return acc;
}
