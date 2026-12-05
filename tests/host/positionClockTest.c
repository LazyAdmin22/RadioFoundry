// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 Tyler Kramer
// The clock from FM in the position service (core/position/position.c, CONFIG_RDS_CLOCK): no time until an RDS
// station sends one, then that time counted forward with the tick (seconds, the next day, a month's and a leap year's
// end), the local offset kept with it, and a newer time replacing it. Built without the GPS and the host source, so the
// RDS time is the only one.
#include <stdio.h>
#include <string.h>
#include "position/position.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

// The settings store, which position_set_cfg writes (not called here)
static settings_t store;
settings_t *settings_begin(void) { return &store; }
void settings_end(uint32_t now_ms) { (void)now_ms; }

static bool utc(uint32_t now_ms, uint32_t *date, uint32_t *hms)
{
	*date = *hms = 0xFFFFFFFFu;
	return position_utc_fields(date, hms, now_ms);
}

int main(void)
{
	uint32_t date, hms;
	int16_t off;
	position_init();
	CHECK(!utc(1000, &date, &hms));
	CHECK(!position_local_offset(&off));

	// MJD 61013 = 2025-12-04, 19:32 UTC at t = 5000 ms, 5 hours behind UTC
	position_set_rds_time(61013u, 19u * 60u + 32u, -10, 5000u);
	CHECK(utc(5000, &date, &hms) && date == 41225u && hms == 193200u);
	CHECK(utc(5000 + 61500, &date, &hms) && hms == 193301u);	// a minute and 1.5 s later
	CHECK(position_local_offset(&off) && off == -300);
	// Past midnight UTC: 4 h 28 min later is the next day
	CHECK(utc(5000 + (4u * 3600u + 28u * 60u) * 1000u, &date, &hms) && date == 51225u && hms == 0u);

	// A month's end and a leap day: MJD 60734 = 2025-02-28, 60368 = 2024-02-28
	position_set_rds_time(60734u, 23u * 60u + 59u, 2, 0u);
	CHECK(utc(60000u, &date, &hms) && date == 10325u && hms == 0u);	// 2025: no Feb 29
	position_set_rds_time(60368u, 23u * 60u + 59u, 0, 0u);
	CHECK(utc(60000u, &date, &hms) && date == 290224u && hms == 0u);	// 2024: Feb 29
	CHECK(position_local_offset(&off) && off == 0);
	// The turn of a century that is not a leap year (2100-02-28, MJD 88127) and of a year (2025-12-31, MJD 61040)
	position_set_rds_time(88127u, 23u * 60u + 59u, 0, 0u);
	CHECK(utc(60000u, &date, &hms) && date == 10300u);
	position_set_rds_time(61040u, 23u * 60u + 59u, 0, 0u);
	CHECK(utc(60000u, &date, &hms) && date == 10126u && hms == 0u);

	// The tick wraps (49.7 days): counted from the time it came, not from 0
	position_set_rds_time(61013u, 0u, 0, 0xFFFFF000u);
	CHECK(utc(0x00001000u, &date, &hms) && date == 41225u && hms == 8u);	// 8192 ms later

	printf("# positionClockTest: %s\n", failures ? "FAILED" : "PASSED");
	return failures != 0;
}
