/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Drives the cutscene focus pick and the circle of confusion on the depths
 * recorded from a settled nyc1 intro (eye 1924 -1035 -124, fov 111, t=3.6).
 * The optical centre there is the back wall at 452. The people are nearer.
 * Exit code is the failure count.
 */

#include "gl3_dofpick.h"

#include <math.h>
#include <stdio.h>

static int failures;

static void
expect_true(const char *name, int cond)
{
	if (cond)
	{
		return;
	}

	fprintf(stderr, "FAIL %s\n", name);
	failures++;
}

/* Subject band of the settled nyc1 intro, sky included so the reject is tested.
   Top of the frame down to just above the near ground. */
static const float nyc1_subjects[] = {
	388, 401, 519, 37789, 37789, 37789, 37789, 346, 372, 354, 121, 99,
	388, 401, 420, 420, 452, 452, 452, 386, 483, 528, 121, 33,
	162, 401, 253, 420, 452, 452, 452, 386, 483, 644, 121, 34,
	229, 240, 253, 420, 452, 452, 165, 386, 483, 644, 121, 35,
	254, 254, 254, 254, 254, 254, 254, 254, 254, 254, 121, 32
};

static void
Nyc1(void)
{
	float focus = GL3_DofCineFocus(nyc1_subjects, (int)(sizeof(nyc1_subjects) / sizeof(nyc1_subjects[0])));
	float again = GL3_DofCineFocus(nyc1_subjects, (int)(sizeof(nyc1_subjects) / sizeof(nyc1_subjects[0])));
	float wall[9] = {452, 452, 452, 452, 420, 452, 452, 452, 452};

	printf("nyc1 cine focus %.1f\n", focus);
	expect_true("same depths, same focus", focus == again);
	expect_true("nyc1 focus is the near figure, not the back wall", (focus > 30.0f) && (focus < 40.0f));
	expect_true("centre-nearest stays on the back wall", GL3_DofScopeNear(wall, 9) > 400.0f);
}

/* One tap just past the weapon reject must not pull the cast off 165. */
static void
StrayNear(void)
{
	float d[16];
	int i;
	float focus;

	d[0] = 25.5f;

	for (i = 1; i < 16; i++)
	{
		d[i] = 165.0f;
	}

	focus = GL3_DofCineFocus(d, 16);
	printf("stray focus %.1f\n", focus);
	expect_true("a stray near edge is not the focus", fabsf(focus - 165.0f) < 0.1f);
}

static void
Scope(void)
{
	float taps[9] = {12.0f, 18.0f, 30.0f, 452.0f, 100.0f, 80.0f, 24.0f, 200.0f, 90.0f};
	float weapon[4] = {8.0f, 12.0f, 20.0f, 24.0f};
	float sky[4] = {37789.0f, 37789.0f, 5000.0f, 8000.0f};

	expect_true("scope ignores the weapon and takes the nearest aim", fabsf(GL3_DofScopeNear(taps, 9) - 30.0f) < 0.1f);
	expect_true("nothing past the weapon", GL3_DofScopeNear(weapon, 4) > 4000.0f);
	expect_true("sky is not a cutscene subject", GL3_DofCineFocus(sky, 4) > 4000.0f);
}

/* Wide nyc1 lens: subjects under the sharp threshold, the wall only gently soft, never the cap. */
static void
WideLens(void)
{
	float focus = GL3_DofCineFocus(nyc1_subjects, (int)(sizeof(nyc1_subjects) / sizeof(nyc1_subjects[0])));
	float t = tanf(111.0f * 3.14159265f / 360.0f);
	float ap720 = 3.0f / (t * t) * (720.0f / 1080.0f);
	float ap1440 = 3.0f / (t * t) * (1440.0f / 1080.0f);
	float sabre720 = GL3_DofCoc(165.0f, focus, ap720, 14.0f * (720.0f / 1080.0f), 1);
	float sabre1440 = GL3_DofCoc(165.0f, focus, ap1440, 14.0f * (1440.0f / 1080.0f), 1);
	float figure = GL3_DofCoc(33.0f, focus, ap1440, 14.0f * (1440.0f / 1080.0f), 1);
	float wall = GL3_DofCoc(452.0f, focus, ap1440, 14.0f * (1440.0f / 1080.0f), 1);
	float bug = GL3_DofCoc(33.0f, 452.0f, ap1440, 14.0f * (1440.0f / 1080.0f), 0);
	float cap = 14.0f * (1440.0f / 1080.0f);

	printf("coc sabre720 %.3f sabre1440 %.3f figure %.3f wall %.3f bug %.3f\n",
		sabre720, sabre1440, figure, wall, bug);
	expect_true("weapon stays out of the circle", GL3_DofCoc(10.0f, focus, ap1440, cap, 1) == 0.0f);
	expect_true("Sabre stays under the sharp threshold at 720", sabre720 < 0.75f);
	expect_true("Sabre stays under the sharp threshold at 1440", sabre1440 < 0.75f);
	expect_true("the near figure stays sharp", figure < 0.75f);
	expect_true("the back wall is softer than Sabre", wall > sabre1440);
	expect_true("the wide wall is not a tilt-shift cap", wall < cap * 0.25f);
	expect_true("the old centre focus blurs the near figure", bug > wall * 4.0f);
}

int
main(void)
{
	Nyc1();
	StrayNear();
	Scope();
	WideLens();
	printf("dof_focus_test failures=%d\n", failures);
	return failures;
}
