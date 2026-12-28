// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "drag.h"

#include "elementary.h"

#include <stdint.h>

// Below this k h, the series: their first terms dropped are below 2^-40
// of the sum.
#define SERIES_LIMIT 0.25

mvfxDragFactors mvfxDragFactorsOf(double drag, double seconds)
{
    double x = drag * seconds;
    if (x == 0.0)
    {
        // The series' sums, exactly.
        return (mvfxDragFactors){1.0f, (float)seconds, (float)(seconds * seconds * 0.5)};
    }
    double decay = 0.0;
    double phi1 = 0.0;
    double phi2 = 0.0;
    if (x < SERIES_LIMIT)
    {
        // phi_n(x) = sum over j of (-x)^j / (j + n)!, eight terms.
        double term1 = 1.0;
        double term2 = 0.5;
        for (int32_t j = 0; j < 8; ++j)
        {
            phi1 += term1;
            phi2 += term2;
            term1 *= -x / (double)(j + 2);
            term2 *= -x / (double)(j + 3);
        }
        decay = 1.0 - x * phi1;
    }
    else
    {
        decay = mvfxExpDouble(-x);
        phi1 = (1.0 - decay) / x;
        phi2 = (1.0 - phi1) / x;
    }
    return (mvfxDragFactors){
        .decay = (float)decay,
        .carry = (float)(seconds * phi1),
        .push = (float)(seconds * seconds * phi2),
    };
}
