/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Full-auto tracers (machine pistol, assault rifle, machine gun). Each shot
 * records one short-lived segment from its muzzle to the first surface it
 * hit. The drawn piece is a short streak that travels along that segment and
 * is gone when the life elapses. It is not the old stretched beam sprite.
 * The GL3 renderer draws the streak (OM_AutoTracerFrame); this file owns the
 * records so a test can read them with no window.
 */

#include "fx_local.h"
#include "../../common/header/om_tracer.h"

#define FX_TRACER_MAX 32
#define FX_TRACER_LIFE 0.11f /* seconds; the streak is gone after this */
#define FX_TRACER_FLY 0.08f  /* seconds for the head to reach the impact */
#define FX_TRACER_SPAN 72.0f /* world units of the visible streak */

extern void *reflib_handle;
extern unsigned reflib_gen;

typedef struct
{
	qboolean inuse;
	qboolean local; /* fired from this view; the streak stays on the view-weapon barrel */
	vec3_t muzzle;
	vec3_t impact;
	float born;
	float life;
} fx_tracer_t;

static fx_tracer_t fx_tracers[FX_TRACER_MAX];

static void
FX_TracerExpire(float now)
{
	int i;

	for (i = 0; i < FX_TRACER_MAX; i++)
	{
		if (fx_tracers[i].inuse && (now - fx_tracers[i].born >= fx_tracers[i].life))
		{
			fx_tracers[i].inuse = false;
		}
	}
}

void
FX_AutoTracer_Clear(void)
{
	memset(fx_tracers, 0, sizeof(fx_tracers));
}

/* The temp-entity handler for a full-auto shot. muzzle and impact are that
   shot's own ends; the impact is the first surface the shot hit. */
void
FX_AutoTracer_Add(const vec3_t muzzle, const vec3_t impact)
{
	int i, slot, oldest;
	float oldestborn;

	FX_TracerExpire(fx_now);
	slot = -1;
	oldest = 0;
	oldestborn = 1.0e30f;

	for (i = 0; i < FX_TRACER_MAX; i++)
	{
		if (!fx_tracers[i].inuse)
		{
			slot = i;
			break;
		}

		if (fx_tracers[i].born < oldestborn)
		{
			oldestborn = fx_tracers[i].born;
			oldest = i;
		}
	}

	if (slot < 0)
	{
		slot = oldest;
	}

	fx_tracers[slot].inuse = true;
	VectorCopy(muzzle, fx_tracers[slot].muzzle);
	VectorCopy(impact, fx_tracers[slot].impact);
	fx_tracers[slot].born = fx_now;
	fx_tracers[slot].life = FX_TRACER_LIFE;
	/* Decide once. A later look change must not drop the streak back onto the
	   crosshair ray for the rest of this short life. */
	{
		vec3_t toM, shot, fwd;
		float dist2, path;

		VectorSubtract(muzzle, cl.refdef.vieworg, toM);
		dist2 = DotProduct(toM, toM);
		VectorSubtract(impact, muzzle, shot);
		path = VectorNormalize(shot);
		AngleVectors(cl.refdef.viewangles, fwd, NULL, NULL);
		fx_tracers[slot].local = (dist2 <= 40.0f * 40.0f) && (path >= 1.0f) &&
			(DotProduct(shot, fwd) >= 0.85f);
	}
	FX_TraceLog("auto tracer (%.1f %.1f %.1f) -> (%.1f %.1f %.1f) life %.3f\n",
			muzzle[0], muzzle[1], muzzle[2], impact[0], impact[1], impact[2], FX_TRACER_LIFE);
}

int
FX_AutoTracer_Count(void)
{
	int i, n = 0;

	FX_TracerExpire(fx_now);

	for (i = 0; i < FX_TRACER_MAX; i++)
	{
		if (fx_tracers[i].inuse)
		{
			n++;
		}
	}

	return n;
}

qboolean
FX_AutoTracer_Get(int index, vec3_t muzzle, vec3_t impact, float *born, float *life)
{
	int i, n = 0;

	FX_TracerExpire(fx_now);

	for (i = 0; i < FX_TRACER_MAX; i++)
	{
		if (!fx_tracers[i].inuse)
		{
			continue;
		}

		if (n == index)
		{
			VectorCopy(fx_tracers[i].muzzle, muzzle);
			VectorCopy(fx_tracers[i].impact, impact);

			if (born)
			{
				*born = fx_tracers[i].born;
			}

			if (life)
			{
				*life = fx_tracers[i].life;
			}

			return true;
		}

		n++;
	}

	return false;
}

/* The streak a record draws at `now`: a short piece of the shot, head moving
   from the muzzle toward the impact, never past the impact. */
qboolean
FX_AutoTracer_Segment(int index, float now, vec3_t tail, vec3_t head, float *fade, float *age01)
{
	int i, n = 0;
	fx_tracer_t *t;
	vec3_t dir;
	float age, path, u, head_d, tail_d, f;

	for (i = 0; i < FX_TRACER_MAX; i++)
	{
		if (!fx_tracers[i].inuse)
		{
			continue;
		}

		if (n == index)
		{
			break;
		}

		n++;
	}

	if (i >= FX_TRACER_MAX)
	{
		return false;
	}

	t = &fx_tracers[i];
	age = now - t->born;

	if ((age < 0.0f) || (age >= t->life))
	{
		return false;
	}

	VectorSubtract(t->impact, t->muzzle, dir);
	path = VectorNormalize(dir);

	if (path < 1.0f)
	{
		return false;
	}

	u = age / FX_TRACER_FLY;

	if (u > 1.0f)
	{
		u = 1.0f;
	}

	head_d = path * u;

	/* the first sliver of a frame still shows a short streak at the muzzle */
	if ((age > 0.0f) && (head_d < 8.0f))
	{
		head_d = (path < 8.0f) ? path : 8.0f;
	}

	if (head_d > path)
	{
		head_d = path;
	}

	tail_d = head_d - FX_TRACER_SPAN;

	if (tail_d < 0.0f)
	{
		tail_d = 0.0f;
	}

	VectorMA(t->muzzle, tail_d, dir, tail);
	VectorMA(t->muzzle, head_d, dir, head);
	f = age / t->life;

	if (fade)
	{
		*fade = (f < 0.55f) ? 1.0f : (1.0f - (f - 0.55f) / 0.45f);
	}

	if (age01)
	{
		*age01 = f;
	}

	return true;
}

/* A local shot is stored on the crosshair ray. The barrel on screen is the
   view weapon's flash bolt, and that bolt moves with the view. Keep the same
   fraction of the flight, but run it from the bolt to the impact. Another
   shooter's tracer is left on the line it was fired along. */
static void
FX_TracerBarrel(const fx_tracer_t *t, vec3_t tail, vec3_t head)
{
	vec3_t shot, bolt, bfwd, bright, bup, rel, gap;
	float path, path2, tail_d, head_d;

	VectorSubtract(t->impact, t->muzzle, shot);
	path = VectorNormalize(shot);

	if (!t->local || (path < 1.0f) || !FXG_ViewBoltFrame("flash", bolt, bfwd, bright, bup))
	{
		return;
	}

	VectorSubtract(tail, t->muzzle, rel);
	tail_d = DotProduct(rel, shot);
	VectorSubtract(head, t->muzzle, rel);
	head_d = DotProduct(rel, shot);

	if (tail_d < 0.0f)
	{
		tail_d = 0.0f;
	}

	if (head_d < tail_d)
	{
		head_d = tail_d;
	}

	if (head_d > path)
	{
		head_d = path;
	}

	VectorSubtract(t->impact, bolt, shot);
	path2 = VectorNormalize(shot);

	if (path2 < 1.0f)
	{
		return;
	}

	VectorMA(bolt, (tail_d / path) * path2, shot, tail);
	VectorMA(bolt, (head_d / path) * path2, shot, head);

	/* While the streak has not left the muzzle, tail is the bolt itself. */
	if (tail_d <= 0.0f)
	{
		VectorSubtract(tail, bolt, gap);
		FX_TraceLog("tracer barrel (%.1f %.1f %.1f) muzzle (%.1f %.1f %.1f) tail gap %.3f\n",
			bolt[0], bolt[1], bolt[2], t->muzzle[0], t->muzzle[1], t->muzzle[2], VectorLength(gap));
	}
}

void
FX_AutoTracer_Submit(void)
{
	static unsigned gen;
	static void (*push)(const om_tracer_seg_t *, int);
	om_tracer_seg_t segs[OM_TRACER_DRAW_MAX];
	int i, n = 0;

	if (gen != reflib_gen)
	{
		gen = reflib_gen;
		push = NULL;
	}

	if (!push && reflib_handle)
	{
		push = (void (*)(const om_tracer_seg_t *, int))Sys_GetProcAddress(reflib_handle,
				"OM_AutoTracerFrame");
	}

	if (!push)
	{
		return;
	}

	FX_TracerExpire(fx_now);

	for (i = 0; i < FX_TRACER_MAX && n < OM_TRACER_DRAW_MAX; i++)
	{
		float fade = 0, age = 0;
		int live;

		if (!fx_tracers[i].inuse)
		{
			continue;
		}

		/* index among live records, matching FX_AutoTracer_Segment */
		live = 0;

		{
			int k;

			for (k = 0; k < i; k++)
			{
				if (fx_tracers[k].inuse)
				{
					live++;
				}
			}
		}

		if (!FX_AutoTracer_Segment(live, fx_now, segs[n].tail, segs[n].head, &fade, &age))
		{
			continue;
		}

		FX_TracerBarrel(&fx_tracers[i], segs[n].tail, segs[n].head);
		segs[n].age = age;
		segs[n].fade = fade;
		VectorCopy(fx_tracers[i].muzzle, segs[n].muzzle);
		VectorCopy(fx_tracers[i].impact, segs[n].impact);
		n++;
	}

	push(segs, n);
}
