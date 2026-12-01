/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * One visible piece of a full-auto tracer, already clipped to the shot and
 * facing the camera. The client fills these; the GL3 shader only draws them.
 */

#ifndef OM_TRACER_H
#define OM_TRACER_H

typedef struct
{
	float tail[3];
	float head[3];
	float muzzle[3]; /* the shot's start, the hitscan muzzle */
	float impact[3]; /* the first surface that shot hit */
	float age;  /* 0 at birth, 1 at the end of the tracer's life */
	float fade; /* 1 while it flies, falling to 0 as it expires */
} om_tracer_seg_t;

#define OM_TRACER_DRAW_MAX 32

#endif
