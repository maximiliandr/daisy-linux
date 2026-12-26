// SPDX-License-Identifier: GPL-2.0-only
// cc -std=c11 -Wall -Wextra -Werror -I drivers/power/supply test-daisy.c -o test-daisy
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include "qcom-smbchg-daisy.h"

int main(void)
{
	struct daisy_limits l;
	int t, level;

	assert(daisy_zone(DAISY_NORMAL, 50, true, false, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_NORMAL, 51, true, false, false) == DAISY_COOL);
	assert(daisy_zone(DAISY_NORMAL, 150, true, false, false) == DAISY_COOL);
	assert(daisy_zone(DAISY_NORMAL, 151, true, false, false) == DAISY_NORMAL);
	assert(daisy_zone(DAISY_NORMAL, 399, true, false, false) == DAISY_NORMAL);
	assert(daisy_zone(DAISY_NORMAL, 400, true, false, false) == DAISY_WARM);
	assert(daisy_zone(DAISY_NORMAL, 449, true, false, false) == DAISY_WARM);
	assert(daisy_zone(DAISY_NORMAL, 450, true, false, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_BLOCKED, 69, true, false, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_BLOCKED, 70, true, false, false) == DAISY_COOL);
	assert(daisy_zone(DAISY_BLOCKED, 431, true, false, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_BLOCKED, 430, true, false, false) == DAISY_WARM);
	assert(daisy_zone(DAISY_WARM, 381, true, false, false) == DAISY_WARM);
	assert(daisy_zone(DAISY_WARM, 380, true, false, false) == DAISY_NORMAL);
	assert(daisy_zone(DAISY_COOL, 169, true, false, false) == DAISY_COOL);
	assert(daisy_zone(DAISY_COOL, 170, true, false, false) == DAISY_NORMAL);
	assert(daisy_zone(DAISY_NORMAL, 250, false, false, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_NORMAL, 250, true, true, true) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_NORMAL, 250, true, true, false) == DAISY_COOL);
	assert(daisy_zone(DAISY_NORMAL, 250, true, false, true) == DAISY_WARM);
	assert(daisy_zone(DAISY_NORMAL, 410, true, true, false) == DAISY_BLOCKED);
	assert(daisy_zone(DAISY_NORMAL, 120, true, false, true) == DAISY_BLOCKED);
	l = daisy_limits(DAISY_WARM, 0, 1000000, 4400000);
	assert(l.ua == 500000 && l.uv == 4100000);
	l = daisy_limits(DAISY_COOL, 0, 400000, 4000000);
	assert(l.ua == 400000 && l.uv == 4000000);
	l = daisy_limits(DAISY_NORMAL, 0, 1000000, 4400000);
	assert(l.ua == 1000000 && l.uv == 4400000);
	assert(daisy_limits(DAISY_NORMAL, 1, 1000000, 4400000).ua == 500000);
	for (t = -400; t <= 900; ++t) {
		for (level = 0; level <= 2; ++level) {
			enum daisy_zone z = daisy_zone(DAISY_NORMAL, t, true, false, false);
			l = daisy_limits(z, level, 2000000, 4400000);
			assert(l.ua <= 1000000 && l.uv <= 4400000);
			if (t <= 50 || t >= 450 || level == 2)
				assert(l.ua == 0);
			if (t <= 150 || t >= 400 || level)
				assert(l.ua <= 500000);
		}
	}
	puts("Daisy JEITA limits, hysteresis, fault handling and 3903 thermal cases passed");
}
