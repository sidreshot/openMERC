/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * See gl3_dofpick.h. No engine services.
 */

#include "gl3_dofpick.h"

#include <math.h>

static void
SortUp(float *s, int n)
{
	int i;

	for (i = 1; i < n; i++)
	{
		float v = s[i];
		int j = i;

		while ((j > 0) && (s[j - 1] > v))
		{
			s[j] = s[j - 1];
			j--;
		}

		s[j] = v;
	}
}

float
GL3_DofScopeNear(const float *depth, int n)
{
	float best = 4096.0f;
	int i, any = 0;

	if (!depth || (n <= 0))
	{
		return best;
	}

	for (i = 0; i < n; i++)
	{
		if ((depth[i] > GL3_DOF_NEAR_REJECT) && (depth[i] < best))
		{
			best = depth[i];
			any = 1;
		}
	}

	return any ? best : 4096.0f;
}

float
GL3_DofCineFocus(const float *depth, int n)
{
	float s[64];
	int i, m = 0, k;

	if (!depth || (n <= 0))
	{
		return 4096.0f;
	}

	if (n > 64)
	{
		n = 64;
	}

	for (i = 0; i < n; i++)
	{
		if ((depth[i] > GL3_DOF_NEAR_REJECT) && (depth[i] < GL3_DOF_SKY_REJECT))
		{
			s[m++] = depth[i];
		}
	}

	if (m == 0)
	{
		return 4096.0f;
	}

	SortUp(s, m);
	k = (m * 12) / 100;

	if (k < 5)
	{
		k = 5;
	}

	if (k > m)
	{
		k = m;
	}

	return s[(k - 1) / 2];
}

float
GL3_DofCoc(float dist, float focus, float aperture, float maxcoc, int cinematic)
{
	float dev;

	if ((dist < GL3_DOF_NEAR_REJECT) || (focus <= 0.0f))
	{
		return 0.0f;
	}

	dev = fabsf(dist - focus) / dist;

	if (cinematic)
	{
		dev -= GL3_DOF_CINE_BAND;

		if (dev < 0.0f)
		{
			dev = 0.0f;
		}
	}

	dev *= aperture;

	if (dev > maxcoc)
	{
		dev = maxcoc;
	}

	if (dev < 0.0f)
	{
		dev = 0.0f;
	}

	return dev;
}
