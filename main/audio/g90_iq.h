#pragma once
#include <stdint.h>

// J2 tip = I. Conjugate the ring channel exactly once, before IQ balance.
static inline int16_t g90_q(int16_t right)
{
    return right == INT16_MIN ? INT16_MAX : (int16_t)-right;
}
