/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Client effects: the particle pool (1024 records), particle behaviours
 * (billboards, beams, Ghoul particles, invisible timers), collisions, trails,
 * attached particles and the hand-off of particles and quad chains to the
 * renderer.
 *
 * Order within a rendered frame: free, simulate, submit. SPEC-400 submits
 * before simulating; simulating first shows the same states one frame earlier
 * and keeps the submitted records unchanged until the renderer has drawn them
 * (the renderer reads and writes the live records, SPEC-002). One Frame
 * particles are still drawn exactly once and the renderer's level-of-detail
 * marks are still read in the following frame.
 *
 * Implements: SPEC-400 (Particle pool, Particle simulation, Rendering
 * hand-off), SPEC-401 (puffs, sparks, timers, spinning particles), SPEC-412
 * s.8-s.10 (record contents the renderer reads)
 */

#include "fx_local.h"
#include "../../common/header/om_fxcfg.h"

#if defined(_MSC_VER)
#include <intrin.h> /* _BitScanForward */
#endif

fx_part_t fx_parts[FX_MAX_PARTICLES];
static int fx_free_list[FX_MAX_PARTICLES];
static int fx_num_free;
static qboolean fx_oneframe_drawn[FX_MAX_PARTICLES];
/* A replaced view card keeps its authored deadline, not the keeper's renewal.
   Retiring is per particle: a later note or a reused pool slot starts fresh. */
static struct
{
	float deadline;
	qboolean retired;
} fx_viewjet_card[FX_MAX_PARTICLES];

/* OpenMerc: the pool grew to 8192 records; the per-frame passes (free, simulate, attach, submit) walk only the
   live ones through this bit set, in index order as before (a record allocated during a pass at a higher index is
   still reached by that pass). Walking all 8192 records 4-5 times a frame was 10% of a phone's CPU. */
static unsigned int fx_live[FX_MAX_PARTICLES / 32];

/* Dropped smoke. The slot keeps the birth point and the size the eft asked for.
   Cleared with the particle, so a reused slot starts over. */
typedef struct
{
	unsigned char on;
	float born[3];
	float s1, s2;       /* eft size at birth, not a grown card */
	float rate1, rate2; /* eft size change per second, kept after the rate is cleared */
	int a0;
	float phase;
	float spin;
} fx_smoke_t;

static fx_smoke_t fx_smoke[FX_MAX_PARTICLES];
static vec3_t fx_smoke_drop[FX_MAX_PARTICLES];
static unsigned char fx_smoke_drop_ok[FX_MAX_PARTICLES];
static const char *fx_smoke_name[FX_MAX_PARTICLES];
static cvar_t *fx_smoke_cv;
static cvar_t *fx_smoke_debug;
static int fx_smoke_resolved;
static float fx_smoke_log_at;
static vec3_t fx_jet_org;
static vec3_t fx_jet_dir;
static int fx_jet_org_set;

static int
FX_Ctz(unsigned int v)
{
#if defined(_MSC_VER)
	unsigned long r;

	_BitScanForward(&r, v);
	return (int)r;
#else
	return __builtin_ctz(v);
#endif
}

/* the first live record at or after i, FX_MAX_PARTICLES when none */
static int
FX_NextLive(int i)
{
	int w = i >> 5;
	unsigned int bits;

	if (i >= FX_MAX_PARTICLES)
	{
		return FX_MAX_PARTICLES;
	}

	bits = fx_live[w] & (~0u << (i & 31));

	while (!bits)
	{
		if (++w >= FX_MAX_PARTICLES / 32)
		{
			return FX_MAX_PARTICLES;
		}

		bits = fx_live[w];
	}

	return (w << 5) + FX_Ctz(bits);
}

#define FX_FOR_LIVE(i) for ((i) = FX_NextLive(0); (i) < FX_MAX_PARTICLES; (i) = FX_NextLive((i) + 1))
static int fx_serial;
int fx_stat_freed[3], fx_stat_chains, fx_stat_chainquads;

static sof_alphaquad_t *fx_scene_quads[SOF_MAX_ALPHAQUADS];
static int fx_num_scene_quads;
static sof_quadchain_t *fx_scene_chains[SOF_MAX_QUADCHAINS];
static int fx_num_scene_chains;

#define FX_TWO_PI 6.2831853f

/* ---- verification log (om_fxtrace): what one message created ------------- */

int
FX_ParticleSerial(void)
{
	return fx_serial;
}

/* "  => particles +N (billboard b, line l, ghoul g, timer t) sprites a xN, b xM ..., lights +L"
   for every live particle allocated after `since` (FX_ParticleSerial before the message) */
void
FX_TraceCreated(int since, int lights_since)
{
	int kinds[5] = {0, 0, 0, 0, 0}, n = 0, i, j, nnames = 0;
	const char *names[8];
	int counts[8];
	char text[512];

	if (!fx_trace || !fx_trace->value)
	{
		return;
	}

	for (i = 0; i < FX_MAX_PARTICLES; i++)
	{
		const fx_part_t *p = &fx_parts[i];
		const char *name;

		if ((p->kind == FXK_FREE) || (p->serial <= since))
		{
			continue;
		}

		n++;
		kinds[p->kind]++;
		name = ((p->kind == FXK_BILLBOARD) || (p->kind == FXK_LINE)) && p->q.texname ? p->q.texname : NULL;

		if (!name)
		{
			continue;
		}

		if (!strncmp(name, "textures/sprites/", 17))
		{
			name += 17;
		}

		for (j = 0; j < nnames; j++)
		{
			if (!strcmp(names[j], name))
			{
				break;
			}
		}

		if (j == nnames)
		{
			if (nnames == 8)
			{
				continue;
			}

			names[nnames] = name;
			counts[nnames++] = 0;
		}

		counts[j]++;
	}

	/* always printed (also "+0"): it closes the temp entity's block in the log */
	Com_sprintf(text, sizeof(text), "  => particles +%d (billboard %d, line %d, ghoul %d, timer %d)", n,
			kinds[FXK_BILLBOARD], kinds[FXK_LINE], kinds[FXK_GHOUL], kinds[FXK_TIMER]);

	for (j = 0; j < nnames; j++)
	{
		Q_strlcat(text, va("%s %s x%d", j ? "," : " sprites", names[j], counts[j]), sizeof(text));
	}

	if (cl_sof_lights_added != lights_since)
	{
		Q_strlcat(text, va(", lights +%d", cl_sof_lights_added - lights_since), sizeof(text));
	}

	FX_TraceLog("%s\n", text);
}

/* ---- pool ---------------------------------------------------------------- */

void
FX_ClearParticles(void)
{
	int i;

	for (i = 0; i < FX_MAX_PARTICLES; i++)
	{
		FXG_FreeInstance(fx_parts[i].ginst);
	}

	memset(fx_parts, 0, sizeof(fx_parts));
	memset(fx_live, 0, sizeof(fx_live));
	memset(fx_oneframe_drawn, 0, sizeof(fx_oneframe_drawn));
	memset(fx_viewjet_card, 0, sizeof(fx_viewjet_card));
	memset(fx_smoke, 0, sizeof(fx_smoke));
	memset(fx_smoke_drop_ok, 0, sizeof(fx_smoke_drop_ok));
	memset(fx_smoke_name, 0, sizeof(fx_smoke_name));
	fx_num_free = 0;

	for (i = FX_MAX_PARTICLES - 1; i >= 0; i--)
	{
		fx_free_list[fx_num_free++] = i;
	}
}

fx_part_t *
FX_AllocParticle(void)
{
	fx_part_t *p;
	int serial;

	if (!fx_num_free && !fx_parts[0].serial && (fx_parts[0].kind == FXK_FREE))
	{
		FX_ClearParticles(); /* first use */
	}

	if (!fx_num_free || FX_Frozen())
	{
		return NULL;
	}

	p = &fx_parts[fx_free_list[--fx_num_free]];
	fx_live[(p - fx_parts) >> 5] |= 1u << ((p - fx_parts) & 31);
	serial = ++fx_serial;

	memset(p, 0, sizeof(*p));
	p->serial = serial;
	p->kind = FXK_BILLBOARD;
	p->fx = -1;
	p->prim = -1;
	p->next = -1;
	p->spawn = fx_now;
	p->die = fx_now;
	p->alpha = 255;
	p->rgb[0] = p->rgb[1] = p->rgb[2] = 255;
	p->noimage = true;
	p->q.f18 = 1;
	p->q.f1c = 0;
	p->q.fogcache = -1;
	p->q.leaf = -1;
	p->q.lightdir = AQ_DIR_DEFAULT;

	return p;
}

void
FX_FreeParticle(fx_part_t *p)
{
	int idx = (int)(p - fx_parts), *link;
	fx_run_t *r;

	if (p->kind == FXK_FREE)
	{
		return;
	}

	if (fx_viewjet_card[idx].retired && fx_trace && (fx_trace->value >= 3))
		FX_TraceLog("OMVIEWCARD free t %.4f serial %d age %.4f life %.4f alpha %d\n",
			fx_now, p->serial, fx_now - p->spawn, p->die - p->spawn, p->alpha);
	memset(&fx_viewjet_card[idx], 0, sizeof(fx_viewjet_card[idx]));
	fx_smoke[idx].on = 0;
	fx_smoke_drop_ok[idx] = 0;
	fx_smoke_name[idx] = NULL;

	if ((p->fx >= 0) && (p->fx < FX_MAX_RUNNING))
	{
		r = &fx_running[p->fx];

		if (r->inuse && (p->prim >= 0) && (p->prim < FX_MAX_PRIMS))
		{
			link = &r->slot[p->prim].head;

			while (*link >= 0)
			{
				if (*link == idx)
				{
					*link = p->next;
					r->slot[p->prim].live--;
					break;
				}

				link = &fx_parts[*link].next;
			}
		}
	}

	/* a freed Ghoul particle's model instance is destroyed */
	FXG_FreeInstance(p->ginst);
	p->ginst = NULL;
	p->kind = FXK_FREE;
	p->fx = -1;
	fx_live[idx >> 5] &= ~(1u << (idx & 31));
	fx_oneframe_drawn[idx] = false; /* a later record in this slot is not a drawn One Frame particle */
	fx_free_list[fx_num_free++] = idx;
}

void
FX_SetLife(fx_part_t *p, float seconds)
{
	p->die = fx_now + seconds;
	fx_viewjet_card[p - fx_parts].deadline = p->die;
}

/* once per rendered frame, before submission (SPEC-400 Particle pool item 5) */
void
FX_FreeDeadParticles(void)
{
	int i;
	fx_part_t *p;

	FX_FOR_LIVE(i)
	{
		int rising;

		p = &fx_parts[i];
		rising = OM_FxKeepRising((float)p->alpha, p->astyle, fx_now - p->spawn, 1);

		if ((p->die <= fx_now) || ((p->alpha < 2) && !rising) ||
			(p->noimage && (p->kind != FXK_TIMER) && (p->kind != FXK_GHOUL)))
		{
			/* om_fxtrace 2 statistics: why emitter particles end */
			if (p->fx >= 0)
			{
				fx_stat_freed[(p->die <= fx_now) ? 0 : ((p->alpha < 2) ? 1 : 2)]++;

				/* a rising particle (alpha styles 2/3 start at 1) freed before it was ever drawn */
				if ((p->die > fx_now) && (p->alpha < 2) && (p->astyle >= 2) && fx_trace &&
					(fx_trace->value >= 2) && (p->fx < FX_MAX_RUNNING) && fx_running[p->fx].def)
				{
					FX_TraceLog("  freed at alpha %d, age %.3f s: '%s' prim %d alpha style %d peak %.0f min %.0f\n",
							p->alpha, fx_now - p->spawn, fx_running[p->fx].def->name, p->prim, p->astyle,
							p->arate, p->a0);
				}
			}

			FX_FreeParticle(p);
		}
	}
}

/* ---- creation helpers for temp entities (SPEC-401 notation) ------------------ */

void
FX_PuffInit(fx_puff_t *pf)
{
	memset(pf, 0, sizeof(*pf));
	pf->sprite = -1;
	pf->r = pf->g = pf->b = pf->a = 255;
	pf->lightdir = AQ_DIR_DEFAULT;
}

static int
FX_Clamp255(int v)
{
	return v < 0 ? 0 : (v > 255 ? 255 : v);
}

fx_part_t *
FX_Puff(const vec3_t org, const fx_puff_t *pf)
{
	fx_part_t *p = FX_AllocParticle();
	const char *name;
	int flags = AQ_BILLBOARD;

	if (!p)
	{
		return NULL;
	}

	p->kind = FXK_BILLBOARD;
	VectorCopy(org, p->pos);
	VectorCopy(pf->vel, p->vel);
	VectorCopy(pf->accel, p->accel);
	p->d1 = pf->h;
	p->d2 = pf->w;
	p->r1 = p->r2 = pf->grow;
	p->angle = pf->rot;
	p->avel = pf->avel;
	p->arate = pf->arate;
	p->rgb[0] = (byte)FX_Clamp255(pf->r);
	p->rgb[1] = (byte)FX_Clamp255(pf->g);
	p->rgb[2] = (byte)FX_Clamp255(pf->b);
	p->alpha = FX_Clamp255(pf->a);
	FX_SetLife(p, pf->life_ms / 1000.0f);

	name = FX_SpriteName(pf->sprite);

	if (name)
	{
		p->noimage = false;
		p->q.texname = name;
	}
	else
	{
		p->die = fx_now; /* a sprite outside the list: no image, dies at once */
	}

	if (pf->blend == 1)
	{
		flags |= AQ_ADDITIVE;
	}
	else if (pf->blend == 2)
	{
		flags |= AQ_DARKEN;
	}

	if (pf->volume)
	{
		flags |= AQ_VOLUME; /* not AQ_LIT: a lit card is excluded from the volume fan */
	}
	else if (pf->lit)
	{
		flags |= AQ_LIT;
	}
	else if (pf->novolume)
	{
		flags |= AQ_NOVOLUME; /* a chip or a wisp, not the cotton ball */
	}

	if (pf->flat)
	{
		flags |= AQ_ORIENTED;
		VectorSet(p->q.normal, 0, 0, 1);
	}
	else if (pf->normal)
	{
		flags |= AQ_ORIENTED;
		VectorCopy(pf->normal, p->q.normal);
	}

	p->q.flags = (unsigned short)flags;
	p->q.lightdir = (byte)pf->lightdir;

	return p;
}

/* Armed tripmine laser. Two additive lines, updated in place so a short life cannot
   blink them out. The breathe is only alpha. Width does not change. */
#define MINE_BEAM_SPRITE 36

typedef struct
{
	int gidx, gser, cidx, cser;
	qboolean live;
} minebeam_t;

static minebeam_t mine_beams[MAX_EDICTS];
static qboolean mine_beams_ready;

static int
MineBeamSprite(void)
{
	const char *n = FX_SpriteName(MINE_BEAM_SPRITE);

	if (!n || !strstr(n, "/beam"))
	{
		return -1;
	}

	return MINE_BEAM_SPRITE;
}

static void
MineBeamTouch(int *idx, int *ser, const vec3_t a, const vec3_t b, float half,
		int r, int g, int bl, int alpha)
{
	fx_part_t *p = NULL;
	int sprite = MineBeamSprite();

	if (sprite < 0)
	{
		return;
	}

	if ((*idx >= 0) && (*idx < FX_MAX_PARTICLES))
	{
		p = &fx_parts[*idx];

		if ((p->kind != FXK_LINE) || (p->serial != *ser) || (p->fx != -1))
		{
			p = NULL;
		}
	}

	if (!p)
	{
		p = FX_Line(a, b, sprite, half, r, g, bl, alpha, 1000.0f, 1, false);

		if (!p)
		{
			return;
		}

		*idx = (int)(p - fx_parts);
		*ser = p->serial;
	}

	VectorCopy(a, p->pos);
	VectorCopy(b, p->end);
	p->d1 = p->d2 = half;
	p->r1 = p->r2 = 0;
	VectorClear(p->vel);
	VectorClear(p->endvel);
	VectorClear(p->accel);
	VectorClear(p->endaccel);
	p->lookahead = 0;
	p->physics = false;
	p->attached = false;
	p->stopped = false;
	p->arate = 0;
	p->astyle = 0;
	p->clocked = false;
	p->oneframe = false;
	p->noimage = false;
	p->alpha = FX_Clamp255(alpha);
	p->rgb[0] = (byte)FX_Clamp255(r);
	p->rgb[1] = (byte)FX_Clamp255(g);
	p->rgb[2] = (byte)FX_Clamp255(bl);
	p->q.flags = (unsigned short)(AQ_BEAM | AQ_ADDITIVE);
	p->q.texname = FX_SpriteName(sprite);
	FX_SetLife(p, 1.0f);
}

static void
MineBeamDrop(int *idx, int *ser)
{
	if ((*idx >= 0) && (*idx < FX_MAX_PARTICLES))
	{
		fx_part_t *p = &fx_parts[*idx];

		if ((p->kind == FXK_LINE) && (p->serial == *ser) && (p->fx == -1))
		{
			FX_FreeParticle(p);
		}
	}

	*idx = -1;
	*ser = 0;
}

void
CLFX_MineLaserReset(void)
{
	int i;

	for (i = 0; i < MAX_EDICTS; i++)
	{
		mine_beams[i].gidx = -1;
		mine_beams[i].cidx = -1;
		mine_beams[i].gser = 0;
		mine_beams[i].cser = 0;
		mine_beams[i].live = false;
	}

	mine_beams_ready = true;
}

void
CLFX_MineLaserBegin(void)
{
	int i;

	if (!mine_beams_ready)
	{
		CLFX_MineLaserReset();
	}

	for (i = 0; i < MAX_EDICTS; i++)
	{
		mine_beams[i].live = false;
	}
}

void
CLFX_MineLaser(int entnum, const vec3_t start, const vec3_t end, float s)
{
	minebeam_t *m;
	int ga, ca;

	if ((entnum <= 0) || (entnum >= MAX_EDICTS))
	{
		return;
	}

	if (s > 1.0f)
	{
		s = 1.0f;
	}

	if (s < -1.0f)
	{
		s = -1.0f;
	}

	m = &mine_beams[entnum];
	m->live = true;
	/* Saturated blue. A near-white core added on a lit door burned out to grey.
	   Peak core opacity 0.54 is 46% transparent. The dim end stays at 0.38. */
	ga = (int)((0.22f + 0.06f * s) * 255.0f + 0.5f);
	ca = (int)((0.46f + 0.08f * s) * 255.0f + 0.5f);
	MineBeamTouch(&m->gidx, &m->gser, start, end, 3.2f, 0, 70, 255, ga);
	MineBeamTouch(&m->cidx, &m->cser, start, end, 1.15f, 20, 90, 255, ca);
}

void
CLFX_SurvivalZoneBeam(int entnum, const vec3_t start, const vec3_t end, float s)
{
	minebeam_t *m;
	if ((entnum <= 0) || (entnum >= MAX_EDICTS))
		return;
	if (s > 1.0f)
		s = 1.0f;
	if (s < -1.0f)
		s = -1.0f;
	if (!mine_beams_ready)
		CLFX_MineLaserReset();
	m = &mine_beams[entnum];
	m->live = true;
	/* The defense boundary is a gameplay marker, not a mine.  Use a wider,
	 * brighter cyan shell so it remains readable through the whole arena. */
	MineBeamTouch(&m->gidx, &m->gser, start, end, 8.0f, 0, 170, 255,
	              (int)((0.38f + 0.08f * s) * 255.0f + 0.5f));
	MineBeamTouch(&m->cidx, &m->cser, start, end, 2.5f, 90, 220, 255,
	              (int)((0.72f + 0.10f * s) * 255.0f + 0.5f));
	if (m->gidx >= 0 && m->gidx < FX_MAX_PARTICLES)
		fx_parts[m->gidx].q.flags |= AQ_NOZ;
	if (m->cidx >= 0 && m->cidx < FX_MAX_PARTICLES)
		fx_parts[m->cidx].q.flags |= AQ_NOZ;
}

void
CLFX_MineLaserEnd(void)
{
	int i;

	for (i = 0; i < MAX_EDICTS; i++)
	{
		if (mine_beams[i].live)
		{
			continue;
		}

		if (mine_beams[i].gidx >= 0)
		{
			MineBeamDrop(&mine_beams[i].gidx, &mine_beams[i].gser);
		}

		if (mine_beams[i].cidx >= 0)
		{
			MineBeamDrop(&mine_beams[i].cidx, &mine_beams[i].cser);
		}
	}
}

fx_part_t *
FX_Line(const vec3_t start, const vec3_t end, int sprite, float halfwidth, int r, int g, int b,
		int a, float life_ms, int blend, qboolean lit)
{
	fx_part_t *p = FX_AllocParticle();
	const char *name;
	int flags = AQ_BEAM;

	if (!p)
	{
		return NULL;
	}

	p->kind = FXK_LINE;
	VectorCopy(start, p->pos);
	VectorCopy(end, p->end);
	p->d1 = p->d2 = halfwidth;
	p->rgb[0] = (byte)FX_Clamp255(r);
	p->rgb[1] = (byte)FX_Clamp255(g);
	p->rgb[2] = (byte)FX_Clamp255(b);
	p->alpha = FX_Clamp255(a);
	FX_SetLife(p, life_ms / 1000.0f);

	name = FX_SpriteName(sprite);

	if (name)
	{
		p->noimage = false;
		p->q.texname = name;
	}
	else
	{
		p->die = fx_now;
	}

	if (blend == 1)
	{
		flags |= AQ_ADDITIVE;
	}
	else if (blend == 2)
	{
		flags |= AQ_DARKEN;
	}

	if (lit)
	{
		flags |= AQ_LIT;
	}

	p->q.flags = (unsigned short)flags;
	return p;
}

fx_part_t *
FX_Timer(const vec3_t org, fx_timer_cb_t cb, float interval_ms, float jitter, float life_ms)
{
	fx_part_t *p = FX_AllocParticle();

	if (!p)
	{
		return NULL;
	}

	p->kind = FXK_TIMER;
	VectorCopy(org, p->pos);
	p->timercb = cb;
	p->tinterval = interval_ms;
	p->tjitter = jitter;
	p->tlife = life_ms;
	FX_SetLife(p, life_ms / 1000.0f);
	p->tnext = fx_now + interval_ms / 1000.0f * FX_flrand(1.0f - jitter, 1.0f + jitter);
	return p;
}

/* ---- behaviours ---------------------------------------------------------------- */

static void
FX_StartCollisionEffect(fx_part_t *p, const vec3_t normal)
{
	fx_params_t prm;
	vec3_t back;

	if (!p->desc || !p->desc->collide[0])
	{
		return;
	}

	FX_DefaultParams(&prm);
	VectorCopy(p->pos, prm.origin);
	VectorNegate(normal, back);
	FX_AxesFromDir(back, prm.fwd, prm.right, prm.up);
	FX_StartNamed(p->desc->collide, &prm, FXS_COLLIDE);
}

/* Moves pos by dt * vel with a box trace. Returns 0 = moved freely,
   1 = hit (bounced, not moved), 2 = killed. */
static int
FX_CollideMove(fx_part_t *p, vec3_t pos, vec3_t vel, float dt, qboolean removeonhit)
{
	vec3_t end, n;
	trace_t tr;
	int hit, i;
	float vn;

	if (!vel[0] && !vel[1] && !vel[2])
	{
		return 0;
	}

	VectorMA(pos, dt, vel, end);
	FX_Trace(pos, p->bmin, p->bmax, end, p->hitents ? FXTR_SOLID : FXTR_BRUSHES, &tr, &hit);

	if ((tr.fraction > 0.99f) && !tr.startsolid)
	{
		VectorCopy(end, pos);
		return 0;
	}

	VectorCopy(tr.plane.normal, n);
	FX_Bounce(vel, n, p->elasticity);
	(void)vn;
	(void)i;

	if (tr.surface && (tr.surface->flags & (SURF_SKY | SURF_NODRAW)))
	{
		p->die = fx_now;
		p->alpha = 0;
		return 2;
	}

	FX_StartCollisionEffect(p, n);

	if (removeonhit)
	{
		p->die = fx_now;
		return 2;
	}

	return 1;
}

/* v := e (v - 1.8 (v.n) n); integer components within -29..29: at rest */
void
FX_Bounce(vec3_t vel, const vec3_t n, float e)
{
	float vn = DotProduct(vel, n);
	int i;

	for (i = 0; i < 3; i++)
	{
		vel[i] = e * (vel[i] - 1.8f * vn * n[i]);
	}

	if (((int)vel[0] >= -29) && ((int)vel[0] <= 29) && ((int)vel[1] >= -29) &&
		((int)vel[1] <= 29) && ((int)vel[2] >= -29) && ((int)vel[2] <= 29))
	{
		VectorClear(vel);
	}
}

/* alpha of styles 2 and 3 at life fraction t (already + 0.01) */
float
FX_StyleAlpha(int style, float t, float a0, float peak)
{
	float f;

	if (style == 2)
	{
		return (t < 0.5f) ? a0 + (peak - a0) * 2.0f * t : a0 + (peak - a0) * 2.0f * (1.0f - t);
	}

	f = t < 0 ? 0 : (t > 1 ? 1 : t);
	return a0 + (peak - a0) * sinf((float)M_PI * f);
}

static void
FX_Accelerate(fx_part_t *p, vec3_t vel, const vec3_t accel, float dt, qboolean decel)
{
	float old;

	if (p->stopped || (!accel[0] && !accel[1] && !accel[2]))
	{
		return;
	}

	old = VectorLength(vel);
	VectorMA(vel, dt, accel, vel);

	if (decel && (VectorLength(vel) > old))
	{
		/* "Decelerate to a stop": the particle freezes in place */
		VectorClear(vel);
		VectorClear(p->accel);
		p->stopped = true;
	}
}

static void
FX_AlphaColour(fx_part_t *p, float dt)
{
	float t, v, f;
	int i;
	const fx_eft_particle_t *d = p->desc;

	t = (p->die > p->spawn) ? (fx_now - p->spawn) / (p->die - p->spawn) + 0.01f : 1.01f;

	if (!d || (p->astyle == 0) || (p->astyle == 1))
	{
		v = (float)p->alpha + dt * p->arate;
	}
	else
	{
		v = FX_StyleAlpha(p->astyle, t, p->a0, p->arate);
	}

	p->alpha = FX_Clamp255((int)v);

	if (d && ((p->cstyle == 2) || (p->cstyle == 3)))
	{
		f = t < 0 ? 0 : (t > 1 ? 1 : t);

		if (p->cstyle == 3)
		{
			f = sinf(f * (float)M_PI * 0.5f);
		}

		for (i = 0; i < 3; i++)
		{
			p->rgb[i] = (byte)FX_Clamp255((int)(d->rgba[i].min * (1.0f - f) + d->rgba[i].max * f));
		}
	}
}

/* -1 follows the preset: on for High and for an unset desktop preset, off otherwise.
   A saved 0 or more is left alone. A GLES renderer forces 0. */
static void
FX_SmokeResolve(void)
{
	cvar_t *preset, *rend;
	int p;

	if (fx_smoke_resolved)
	{
		return;
	}

	if (!fx_smoke_cv)
	{
		fx_smoke_cv = Cvar_Get("r_om_fxsmoke", "-1", CVAR_ARCHIVE);
	}

	if (fx_smoke_cv->value >= 0.0f)
	{
		fx_smoke_resolved = 1;
		return;
	}

	rend = Cvar_Get("vid_renderer", "gl3", 0);

	if (rend->string && Q_strcasestr(rend->string, "gles"))
	{
		Cvar_Set("r_om_fxsmoke", "0");
		fx_smoke_resolved = 1;
		return;
	}

	preset = Cvar_Get("r_om_preset", "0", CVAR_ARCHIVE);
	p = (int)preset->value;
	Cvar_Set("r_om_fxsmoke", ((p == 0) || (p == 3)) ? "1" : "0");
	fx_smoke_resolved = 1;
}

static qboolean
FX_SmokeOn(void)
{
	FX_SmokeResolve();
	return fx_smoke_cv && (fx_smoke_cv->value > 0.0f);
}

static qboolean
FX_SmokeImage(const char *img)
{
	if (!img || !img[0])
	{
		return false;
	}

	/* flameball, flare and the flash card of a mixed trail stay on the old path */
	if (Q_strcasestr(img, "fire") || Q_strcasestr(img, "flame") || Q_strcasestr(img, "spark") ||
		Q_strcasestr(img, "blood") || Q_strcasestr(img, "flare") || Q_strcasestr(img, "flash"))
	{
		return false;
	}

	return Q_strcasestr(img, "smoke") || Q_strcasestr(img, "steam") || Q_strcasestr(img, "smk") ||
		Q_strcasestr(img, "fume");
}

static qboolean
FX_SmokeEffect(const char *name)
{
	static const char *keys[] = {
		"rockettrail", "jz_rocket_smoke", "heli_trail", "normalsmoke", "normalsteam",
		"metal_steam", "sm_steam", "sm_jet", "tv_smoke", "helismoke", "machgun_smoke"
	};
	int i;

	if (!name || !name[0])
	{
		return false;
	}

	for (i = 0; i < (int)(sizeof(keys) / sizeof(keys[0])); i++)
	{
		if (Q_strcasestr(name, keys[i]))
		{
			return true;
		}
	}

	return false;
}

static const char *
FX_SmokeEffectName(const fx_part_t *p)
{
	int idx = (int)(p - fx_parts);

	if ((idx >= 0) && (idx < FX_MAX_PARTICLES) && fx_smoke_name[idx])
	{
		return fx_smoke_name[idx];
	}

	if ((p->fx >= 0) && (p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse && fx_running[p->fx].def)
	{
		return fx_running[p->fx].def->name;
	}

	return p->q.texname;
}

/* A billboard, not a line and not a Ghoul model. Smoke or steam by image, or one
   of the named trails. Fire, flame, spark and blood images never qualify. */
static qboolean
FX_SmokeMatch(const fx_part_t *p)
{
	const char *eff;

	if (p->kind != FXK_BILLBOARD)
	{
		return false;
	}

	if (FX_SmokeImage(p->q.texname))
	{
		return true;
	}

	if (p->q.texname && (Q_strcasestr(p->q.texname, "fire") || Q_strcasestr(p->q.texname, "flame") ||
			Q_strcasestr(p->q.texname, "spark") || Q_strcasestr(p->q.texname, "blood") ||
			Q_strcasestr(p->q.texname, "flare") || Q_strcasestr(p->q.texname, "flash")))
	{
		return false;
	}

	eff = FX_SmokeEffectName(p);
	return FX_SmokeEffect(eff);
}

/* 0 rocket trail, 1 normalsmoke, 2 normalsteam, 3 anything else. */
static int
FX_SmokeBucket(const char *nm)
{
	if (!nm)
	{
		return 3;
	}

	if (Q_strcasestr(nm, "rockettrail") || Q_strcasestr(nm, "jz_rocket_smoke") ||
		Q_strcasestr(nm, "heli_trail") || Q_strcasestr(nm, "smoke2"))
	{
		return 0;
	}

	if (Q_strcasestr(nm, "normalsteam"))
	{
		return 2;
	}

	if (Q_strcasestr(nm, "normalsmoke"))
	{
		return 1;
	}

	return 3;
}

/* Once a quarter second: rocket puffs first, then level smoke and steam, then
   the rest. A live trail puff is printed again on the next quarter, so its age
   is not stuck at birth. */
static void
FX_SmokeDump(void)
{
	static int keep[4][128];
	static int kn[4];
	int i, b, take, k, left, limtab[4];

	if (!FX_SmokeOn())
	{
		return;
	}

	if (!fx_smoke_debug)
	{
		fx_smoke_debug = Cvar_Get("om_smokedebug", "0", 0);
	}

	if (!fx_smoke_debug->value || (fx_now < fx_smoke_log_at))
	{
		return;
	}

	fx_smoke_log_at = fx_now + 0.25f;
	kn[0] = kn[1] = kn[2] = kn[3] = 0;

	FX_FOR_LIVE(i)
	{
		fx_part_t *p = &fx_parts[i];
		const char *nm;

		if (!fx_smoke[i].on || (p->kind != FXK_BILLBOARD))
		{
			continue;
		}

		nm = FX_SmokeEffectName(p);
		b = FX_SmokeBucket(nm);

		if (kn[b] < 128)
		{
			keep[b][kn[b]++] = i;
		}
		else
		{
			keep[b][kn[b] % 128] = i;
			kn[b]++;
		}
	}

	limtab[0] = 12;
	limtab[1] = 4;
	limtab[2] = 4;
	limtab[3] = 40;
	left = 40;

	for (b = 0; b < 4 && left > 0; b++)
	{
		int cap = kn[b] < 128 ? kn[b] : 128;
		int want = limtab[b] < left ? limtab[b] : left;

		take = want < cap ? want : cap;

		for (k = 0; k < take; k++)
		{
			int slot = keep[b][cap <= take ? k : (k * cap / take)];
			fx_part_t *p = &fx_parts[slot];
			float age = fx_now - p->spawn;
			float rad = p->d1 > p->d2 ? p->d1 : p->d2;
			const char *nm = FX_SmokeEffectName(p);

			if (age < 0.0f)
			{
				age = 0.0f;
			}

			Com_Printf("OMSMOKE %d %s %.1f %.1f %d %d %d\n", slot, nm ? nm : "smoke",
					age, rad, (int)p->pos[0], (int)p->pos[1], (int)p->pos[2]);
			left--;
		}
	}
}

/* Grow across the eft life, hold alpha for the first half, curl away from the
   birth point. An attached card stays on its bolt; the dropped copy drifts. */
static void
FX_SmokeStep(fx_part_t *p, float step)
{
	int idx = (int)(p - fx_parts);
	fx_smoke_t *s = &fx_smoke[idx];
	float life, age, t, scale, rad;
	const char *nm;

	if (!s->on)
	{
		unsigned h = (unsigned)idx * 2246822519u ^ (unsigned)(p->spawn * 4096.0f);
		float ang = (h & 65535) * (6.2831853f / 65536.0f);
		float side = 22.0f + (float)((h >> 16) & 7);
		const char *en = FX_SmokeEffectName(p);
		int boom = en && Q_strcasestr(en, "explod");

		s->on = 1;
		VectorCopy(p->pos, s->born);
		/* the eft size and its rate, before the rate is cleared. A zero start
		   still grows: the drawn size is the eft size at this age. */
		s->s1 = p->d1;
		s->s2 = p->d2;
		s->rate1 = p->r1;
		s->rate2 = p->r2;
		/* Style 0 already carries the real alpha (level smoke). Style 2 and up is
		   born at 1, with the peak in arate. Holding that 1 lets the reaper free
		   the card on the next frame. */
		if ((p->astyle >= 2) && (p->alpha < 2))
		{
			int peak = (int)(p->arate + 0.5f);

			if (peak < 2)
			{
				peak = 2;
			}

			s->a0 = peak;
		}
		else
		{
			s->a0 = p->alpha;
		}
		s->phase = (h & 1023) * 0.00613f;
		s->spin = (h & 1) ? 1.0f : -1.0f;
		p->r1 = p->r2 = 0;

		if (!p->attached)
		{
			/* An explosion puff is already 35..80. It rises and rolls by about its
			   own radius, and the white card is pulled down to soot. A trail puff
			   keeps the small drift. */
			if (boom)
			{
				float rad0 = p->d1 > p->d2 ? p->d1 : p->d2;
				int c;

				if (rad0 < 8.0f)
				{
					rad0 = 8.0f;
				}

				side = 10.0f + rad0 * 0.15f;
				p->vel[2] = 18.0f + rad0 * 0.45f;

				for (c = 0; c < 3; c++)
				{
					p->rgb[c] = (byte)(p->rgb[c] * 0.62f);
				}
			}
			else
			{
				p->vel[2] = 24.0f;
			}

			p->vel[0] = cosf(ang) * side;
			p->vel[1] = sinf(ang) * side;
			VectorClear(p->accel);
		}

		nm = FX_SmokeEffectName(p);

		if (!nm || !nm[0])
		{
			nm = p->q.texname;
		}

		fx_smoke_name[idx] = nm;
	}

	if (!p->attached)
	{
		float yaw = step * 2.0f * s->spin;
		float c = cosf(yaw), sn = sinf(yaw);
		float x = p->vel[0], y = p->vel[1];

		p->vel[0] = x * c - y * sn;
		p->vel[1] = x * sn + y * c;
		VectorMA(p->pos, step, p->vel, p->pos);
	}

	life = p->die - p->spawn;

	if (life < 0.001f)
	{
		life = 0.001f;
	}

	age = fx_now - p->spawn;

	if (age < 0.0f)
	{
		age = 0.0f;
	}

	t = age / life;

	if (t > 1.0f)
	{
		t = 1.0f;
	}

	nm = FX_SmokeEffectName(p);
	/* The eft of an explosion already grows the puff (35 to 80). The extra
	   scale would pin it on the 96 cap. A trail and level smoke still triple. */
	scale = (nm && Q_strcasestr(nm, "explod")) ? 1.0f : (1.0f + 2.0f * t);
	rad = (s->s1 + s->rate1 * age) * scale;

	{
		float cap = (s->s1 >= 24.0f) ? 96.0f : 48.0f;

		if (rad > cap)
		{
			rad = cap;
		}
	}

	if (rad < 0.0f)
	{
		rad = 0.0f;
	}

	p->d1 = rad;
	rad = (s->s2 + s->rate2 * age) * scale;

	{
		float cap = (s->s2 >= 24.0f) ? 96.0f : 48.0f;

		if (rad > cap)
		{
			rad = cap;
		}
	}

	if (rad < 0.0f)
	{
		rad = 0.0f;
	}

	p->d2 = rad;

	if (t < 0.5f)
	{
		p->alpha = s->a0;
	}
	else
	{
		p->alpha = (int)((float)s->a0 * (1.0f - (t - 0.5f) * 2.0f) + 0.5f);
	}

	if (p->alpha < 0)
	{
		p->alpha = 0;
	}

	p->q.flags |= AQ_VOLUME;
	(void)s->phase;
}

static qboolean
FX_RunHasLight(const fx_def_t *def)
{
	int i;

	if (!def)
	{
		return false;
	}

	for (i = 0; i < def->eft.count && i < FX_MAX_PRIMS; i++)
	{
		if (def->eft.prims[i].type == FXP_LIGHT)
		{
			return true;
		}
	}

	return false;
}

/* One warm light on the rocket, not one per puff. An effect that already has
   a light primitive keeps that light and does not get a second. */
static void
FX_SmokeLights(void)
{
	int i;

	if (!FX_SmokeOn())
	{
		return;
	}

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		fx_run_t *r = &fx_running[i];
		const char *nm;

		if (!r->inuse || !r->def)
		{
			continue;
		}

		nm = r->def->name;

		if (!nm || (!Q_strcasestr(nm, "rockettrail") && !Q_strcasestr(nm, "jz_rocket_smoke") &&
				!Q_strcasestr(nm, "heli_trail")))
		{
			continue;
		}

		if (FX_RunHasLight(r->def))
		{
			continue;
		}

		CL_SoF_AddLight(0x534D0000 + i, r->p.origin, 256, 141, 51, 112.0f, 100.0f, 0.0f);
	}
}

static void
FX_TrailCopy(fx_part_t *p)
{
	fx_part_t *c;
	const fx_eft_particle_t *d = p->desc;
	float life = d->trail_life;
	int idx;

	if (life <= 0)
	{
		return;
	}

	idx = (int)(p - fx_parts);
	c = FX_AllocParticle();

	if (!c)
	{
		return;
	}

	p = &fx_parts[idx];
	c->kind = p->kind;
	VectorCopy(p->pos, c->pos);
	VectorCopy(p->end, c->end);
	c->d1 = p->d1;
	c->d2 = p->d2;
	c->angle = p->angle;
	c->rgb[0] = p->rgb[0];
	c->rgb[1] = p->rgb[1];
	c->rgb[2] = p->rgb[2];
	c->alpha = p->alpha;
	c->noimage = p->noimage;
	c->q.texname = p->q.texname;
	c->q.flags = p->q.flags & ~(AQ_HIDDEN | AQ_DRAWN);
	VectorCopy(p->q.normal, c->q.normal);
	FX_SetLife(c, life);

	if (p->kind == FXK_LINE)
	{
		if (d->flags & FXF_FADE_TRAILS)
		{
			c->arate = -(float)c->alpha / life;
		}
		else
		{
			c->r1 = c->r2 = -c->d1 / life;
		}
	}
	else
	{
		if (d->flags & FXF_FADE_TRAILS)
		{
			c->arate = -2.0f * (float)c->alpha; /* gone after 0.5 s */
		}
		else
		{
			c->r1 = c->r2 = -p->d2 / life;
		}
	}

	if (FX_SmokeOn() && FX_SmokeImage(c->q.texname))
	{
		const char *nm = FX_SmokeEffectName(p);

		/* A smoke line drops a volume, not a copy of the line card. The fire
		   line is not a smoke image, so it stays a line. */
		if (p->kind == FXK_LINE)
		{
			/* smoke2 is 8 by 6 in the eft. The old 48 ball was several times that. */
			c->kind = FXK_BILLBOARD;
			c->d1 = (p->d1 > 0.5f) ? p->d1 : 8.0f;
			c->d2 = (p->d2 > 0.5f) ? p->d2 : c->d1;
			c->r1 = 0;
			c->r2 = 0;
			c->arate = 0;
			c->astyle = 0;
			c->alpha = 110;
			c->angle = FX_flrand(0, 6.2831853f);
			VectorClear(c->vel);
			c->attached = false;
			c->q.flags = (unsigned short)(AQ_BILLBOARD | AQ_VOLUME);
		}
		else if (fx_smoke[idx].on)
		{
			/* the parent's birth size, not the radius it has already grown to */
			c->d1 = fx_smoke[idx].s1;
			c->d2 = fx_smoke[idx].s2;
			c->r1 = fx_smoke[idx].rate1;
			c->r2 = fx_smoke[idx].rate2;
		}

		if (!nm || !nm[0])
		{
			nm = c->q.texname;
		}

		fx_smoke_name[(int)(c - fx_parts)] = nm;
	}
}

static void
FX_Trails(fx_part_t *p, qboolean particles)
{
	fx_params_t prm;
	int idx;

	if (p->trailint <= 0)
	{
		return;
	}

	if (fx_now - p->trailtime <= p->trailint)
	{
		return;
	}

	p->trailtime = fx_now;

	if (p->trailcb)
	{
		p->trailcb(p);
		return;
	}

	if (!p->desc)
	{
		return;
	}

	if (p->desc->trail[0])
	{
		vec3_t from, at;
		float dist;
		int extras, n;

		idx = (int)(p - fx_parts);
		FX_DefaultParams(&prm);
		VectorCopy(p->pos, prm.origin);

		if (VectorLength(p->vel) > 0)
		{
			FX_AxesFromDir(p->vel, prm.fwd, prm.right, prm.up);
		}

		prm.mode = FXA_PARTICLE;
		prm.part = idx;
		prm.part_serial = p->serial;

		if (!FX_SmokeOn() || (idx < 0) || (idx >= FX_MAX_PARTICLES) ||
			!(FX_SmokeMatch(p) || FX_SmokeImage(p->q.texname) ||
				Q_strcasestr(p->desc->trail, "smoke") || Q_strcasestr(p->desc->trail, "steam") ||
				Q_strcasestr(p->desc->trail, "rocket") || Q_strcasestr(p->desc->trail, "smk") ||
				Q_strcasestr(p->desc->trail, "fume")))
		{
			FX_StartNamed(p->desc->trail, &prm, FXS_TRAIL);
			return;
		}

		if (fx_smoke_drop_ok[idx])
		{
			vec3_t delta;

			VectorCopy(fx_smoke_drop[idx], from);
			VectorSubtract(p->pos, from, delta);
			dist = VectorLength(delta);
			extras = (dist > 12.0f) ? (int)((dist + 11.999f) / 12.0f) - 1 : 0;

			if (extras > 8)
			{
				extras = 8;
			}

			/* planted on the segment. Following the parent would stack them on the rocket. */
			prm.mode = FXA_POSITION;
			prm.part = -1;

			for (n = 1; n <= extras; n++)
			{
				float f = (float)n / (float)(extras + 1);

				if (!fx_num_free)
				{
					break;
				}

				at[0] = from[0] + (p->pos[0] - from[0]) * f;
				at[1] = from[1] + (p->pos[1] - from[1]) * f;
				at[2] = from[2] + (p->pos[2] - from[2]) * f;
				VectorCopy(at, prm.origin);
				FX_StartNamed(p->desc->trail, &prm, FXS_TRAIL);
				p = &fx_parts[idx];
			}

			prm.mode = FXA_PARTICLE;
			prm.part = idx;
			prm.part_serial = p->serial;
		}

		VectorCopy(p->pos, prm.origin);
		FX_StartNamed(p->desc->trail, &prm, FXS_TRAIL);
		p = &fx_parts[idx];
		VectorCopy(p->pos, fx_smoke_drop[idx]);
		fx_smoke_drop_ok[idx] = 1;
		return;
	}

	if (particles && (p->desc->flags & (FXF_FADE_TRAILS | FXF_SHRINK_TRAILS)))
	{
		int slot = (int)(p - fx_parts);
		vec3_t delta;
		float dist;

		/* A smoke line waits until it has travelled one diameter of itself.
		   Anything else, including the fire line, still drops one copy per think. */
		if (!FX_SmokeOn() || !FX_SmokeImage(p->q.texname) || (p->kind != FXK_LINE) ||
			(slot < 0) || (slot >= FX_MAX_PARTICLES))
		{
			FX_TrailCopy(p);
			return;
		}

		if (!fx_smoke_drop_ok[slot])
		{
			FX_TrailCopy(p);
			p = &fx_parts[slot];
			VectorCopy(p->pos, fx_smoke_drop[slot]);
			fx_smoke_drop_ok[slot] = 1;
			return;
		}

		VectorSubtract(p->pos, fx_smoke_drop[slot], delta);
		dist = VectorLength(delta);

		{
			float reach = (p->d1 > p->d2 ? p->d1 : p->d2) * 2.0f;

			/* one diameter of this line, so the soft balls touch. Not a fill of
			   extra cards along the segment. */
			if (reach < 16.0f)
			{
				reach = 16.0f;
			}

			if (dist < reach)
			{
				return; /* the drop point stays, so the distance keeps adding up */
			}
		}

		FX_TrailCopy(p);
		p = &fx_parts[slot];
		VectorCopy(p->pos, fx_smoke_drop[slot]);
	}
}

/* r_om_flameclock 1 (default): the flamethrower stream moves and fades by the
   slice the clock keeps, so a frame above 60 fps does not burn a full 1/60 of
   the stream. 0 keeps the old 1/60 step. Other effects are not touched. */
static cvar_t *fx_flameclock;
static cvar_t *fx_flamelog;
static float fx_flame_log_at;

static cvar_t *fx_flamestream;

static int
FX_FlameClockOn(void)
{
	if (!fx_flameclock)
	{
		fx_flameclock = Cvar_Get("r_om_flameclock", "1", 0);
	}

	return fx_flameclock->value != 0.0f;
}

/* 0: the boiling cards. 1: each card of a level fire is a soft ball. */
static cvar_t *fx_firevol;
static cvar_t *fx_gbfiretrace;

static int
FX_FireVolOn(void)
{
	if (!fx_firevol)
	{
		fx_firevol = Cvar_Get("r_om_firevol", "0", 0);
	}

	return fx_firevol->value != 0.0f;
}

/* Keep the authored gbfire cards instead of the old held oval/smoke proxies.
   This source-only rollback must not change accepted firesmall/firelarge paths. */
static int
FX_FireVolForParticle(const fx_part_t *p)
{
	static cvar_t *native;
	const char *name;
	if (!FX_FireVolOn())
		return 0;
	if (!native)
		native = Cvar_Get("r_om_gbfire_native", "0", 0);
	name = native->value ? FX_SmokeEffectName(p) : NULL;
	return !name || !Q_strcasestr(name, "gbfire");
}

static const fx_run_t *
FX_GBFireRun(const fx_part_t *p)
{
	if (!FX_FireVolForParticle(p) || (p->kind != FXK_BILLBOARD) || !p->q.texname ||
		!Q_strcasestr(p->q.texname, "gb_fire") || (p->fx < 0) || (p->fx >= FX_MAX_RUNNING))
		return NULL;
	const fx_run_t *r = &fx_running[p->fx];
	return (r->inuse && r->def && Q_strcasestr(r->def->name, "gbfire")) ? r : NULL;
}

/* A draw cap, not a particle killer: the next run's cards must survive until
   the previous finite body ends. Distinct attached/world sources never compete. */
static qboolean
FX_GBFireHidden(const fx_part_t *p)
{
	const fx_run_t *r = FX_GBFireRun(p);
	int i;
	if (!r)
		return false;
	FX_FOR_LIVE(i)
	{
		const fx_part_t *o = &fx_parts[i];
		const fx_run_t *other;
		vec3_t delta;
		if ((o == p) || (o->die <= fx_now) || o->noimage || (o->alpha < 2) ||
			((o->q.flags & AQ_HIDDEN) && !(o->pflags & FXF_PHYSICS)) ||
			(o->spawn > p->spawn) || ((o->spawn == p->spawn) && (o > p)))
			continue;
		other = FX_GBFireRun(o);
		if (!other || (other->def != r->def) || (other->source != r->source) ||
			(other->p.mode != r->p.mode) || (other->p.ent != r->p.ent) ||
			(other->p.ghoul_inst != r->p.ghoul_inst) || (other->p.bolt != r->p.bolt) ||
			(other->p.part != r->p.part) || (other->p.part_serial != r->p.part_serial))
			continue;
		VectorSubtract(other->p.origin, r->p.origin, delta);
		if (DotProduct(delta, delta) < 1.0f)
			return true;
	}
	return false;
}

/* A standing fire, not the flamethrower and not its smoke. */
static qboolean
FX_LevelFire(const fx_part_t *p)
{
	const char *nm = FX_SmokeEffectName(p);
	const char *tx;

	if (!nm)
	{
		return false;
	}

	if (!Q_strcasestr(nm, "firesmall") && !Q_strcasestr(nm, "firelarge") &&
		!Q_strcasestr(nm, "gbfire") && !Q_strcasestr(nm, "onfire") &&
		!Q_strcasestr(nm, "phosburn") && !Q_strcasestr(nm, "roadflare"))
	{
		return false;
	}

	tx = p->q.texname;

	if (tx && (Q_strcasestr(tx, "smoke") || Q_strcasestr(tx, "fume") || Q_strcasestr(tx, "steam")))
	{
		return false;
	}

	return true;
}

/* 0: the boiling cards. 1: each card of the stream is a soft ball. */
static int
FX_FlameStreamOn(void)
{
	if (!fx_flamestream)
	{
		fx_flamestream = Cvar_Get("r_om_flamestream", "0", 0);
	}

	return fx_flamestream->value != 0.0f;
}

static qboolean
FX_FlameStream(const fx_part_t *p)
{
	const char *nm = FX_SmokeEffectName(p);

	if (!nm)
	{
		return false;
	}

	return Q_strcasestr(nm, "fthrow") || Q_strcasestr(nm, "flamegun") ||
		Q_strcasestr(nm, "flamebuild") || Q_strcasestr(nm, "flamerelease") ||
		Q_strcasestr(nm, "flamehit");
}

static float
FX_FlameStep(const fx_part_t *p, float dt)
{
	if (p->clocked)
	{
		return fx_clock_dt;
	}

	if (FX_FlameClockOn() && FX_FlameStream(p))
	{
		return fx_clock_dt;
	}

	return dt;
}

static void
FX_FlameLog(const fx_part_t *p, float step, float dt)
{
	const char *nm;

	if (!fx_flamelog)
	{
		fx_flamelog = Cvar_Get("om_flamelog", "0", 0);
	}

	if (!fx_flamelog->value || (fx_now < fx_flame_log_at) || !FX_FlameStream(p))
	{
		return;
	}

	fx_flame_log_at = fx_now + 0.1f;
	nm = FX_SmokeEffectName(p);
	Com_Printf("OMFLAME t %.3f age %.3f life %.3f alpha %d step %.4f dt %.4f clock %d %s\n",
		fx_now, fx_now - p->spawn, p->die - p->spawn, p->alpha, step, dt,
		FX_FlameClockOn(), nm ? nm : "-");
}

static qboolean
FX_LocalFlameNote(const fx_part_t *p)
{
	static const char prefix[] = "weapons/playermz/fthrow";
	const fx_run_t *r;
	if ((p->fx < 0) || (p->fx >= FX_MAX_RUNNING))
	{
		return false;
	}
	r = &fx_running[p->fx];
	return r->inuse && r->def && (r->p.mode == FXA_VIEWBOLT) &&
		!Q_strncasecmp(r->def->name, prefix, sizeof(prefix) - 1);
}

static void
FX_RunBillboard(fx_part_t *p, float dt)
{
	/* Above 60 fps the sim still steps a full 1/60 s and then clamps the clock.
	   A clocked card uses only the slice the clock keeps, so its life is real time.
	   The flamethrower stream does the same while r_om_flameclock is 1. */
	float step = FX_FlameStep(p, dt);
	qboolean view_flame = (FX_LocalFlameNote(p) && Cvar_VariableValue("r_om_viewflame")) ||
		fx_viewjet_card[p - fx_parts].retired;

	/* gb_fire02 is authored to shrink, fade and fly off in a fifth of a second.
	   Pin it before the step, or the tongue is gone by the next frame. */
	if (FX_FireVolForParticle(p) && p->q.texname && Q_strcasestr(p->q.texname, "gb_fire") &&
		(p->fx >= 0) && (p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse &&
		fx_running[p->fx].def && Q_strcasestr(fx_running[p->fx].def->name, "gbfire"))
	{
		if (p->vel[2] < 14.0f)
		{
			p->vel[2] = 14.0f;
		}

		p->r1 = 0.0f;
		p->r2 = 0.0f;

		if (p->d1 < 16.0f)
		{
			p->d1 = 16.0f;
		}

		if (p->d2 < 22.0f)
		{
			p->d2 = 22.0f;
		}

		/* A finite body covers this run's authored emission/repeat schedule.
		   Never move the deadline with fx_now: that kept a one-shot alive forever.
		   Drawing selects one card per source, without killing its successors. */
		{
			const fx_run_t *r = &fx_running[p->fx];
			float end = r->start;
			int i;
			for (i = 0; i < r->def->eft.count; i++)
			{
				end = Q_max(end, r->slot[i].trigger);
				if (r->def->eft.prims[i].type == FXP_EMITTER)
					end = Q_max(end, r->slot[i].end);
			}
			end += Q_max(0.0f, r->def->eft.repeat.max);
			/* Submission precedes simulation: retain the old body through the
			   boundary step and the new run's first submitted step. This fixed
			   two-step handoff is not a renewing lifetime or a clock change. */
			end += 2.0f / Q_max(fx_sim_time->value, 1.0f);
			p->die = Q_max(p->die, end);
		}

		if (p->alpha < 180)
		{
			p->alpha = 180;
		}

		return;
	}

	/* The same wall fire's smoke card is a speck inside the tongue.
	   Hold a grey puff above it. */
	if (FX_FireVolForParticle(p) && p->q.texname && FX_SmokeImage(p->q.texname) &&
		(p->fx >= 0) && (p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse &&
		fx_running[p->fx].def && Q_strcasestr(fx_running[p->fx].def->name, "gbfire"))
	{
		VectorClear(p->accel);
		p->vel[0] = 6.0f * sinf(fx_now * 1.6f);
		p->vel[1] = 4.0f * cosf(fx_now * 1.3f);
		p->vel[2] = 3.0f * sinf(fx_now * 2.1f);
		p->r1 = 0.0f;
		p->r2 = 0.0f;
		p->d1 = 28.0f;
		p->d2 = 28.0f;
		p->a0 = 180.0f;
		p->arate = 0.0f;
		p->astyle = 0;
		p->alpha = 180;
		p->rgb[0] = p->rgb[1] = p->rgb[2] = 80;
		p->q.flags = (unsigned short)((p->q.flags & ~(AQ_ADDITIVE | AQ_DARKEN | AQ_VOLUME)) | AQ_NOVOLUME);

		if ((p->die - p->spawn) < 2.0f)
		{
			p->pos[2] += 40.0f;
			p->die = p->spawn + 2.0f;
		}

		return;
	}

	/* Stream smoke rides inside the tongue and is one unit wide, so it
	   never reads. Lift a light grey puff. The tongue cards are not touched. */
	if (!view_flame && FX_FlameStreamOn() && FX_FlameStream(p) && p->q.texname && FX_SmokeImage(p->q.texname))
	{
		VectorClear(p->accel);

		if (p->d1 < 22.0f)
		{
			p->d1 = 22.0f;
		}

		if (p->d2 < 22.0f)
		{
			p->d2 = 22.0f;
		}

		p->r1 = 0.0f;
		p->r2 = 0.0f;
		p->a0 = 180.0f;
		p->arate = 0.0f;
		p->astyle = 0;
		p->alpha = 160;
		p->oneframe = false;
		fx_oneframe_drawn[(int)(p - fx_parts)] = false;
		p->rgb[0] = p->rgb[1] = p->rgb[2] = 90;
		p->q.flags = (unsigned short)((p->q.flags & ~(AQ_ADDITIVE | AQ_DARKEN | AQ_VOLUME)) | AQ_NOVOLUME);
		{
			int idx = (int)(p - fx_parts);

			if ((idx >= 0) && (idx < FX_MAX_PARTICLES) && !fx_smoke_name[idx])
			{
				fx_smoke_name[idx] = "fthrow";
			}
		}

		/* Once, just above the jet. Velocity was carrying the puff out of the frame. */
		VectorClear(p->vel);

		if ((p->die - p->spawn) < 0.7f)
		{
			p->pos[2] += 6.0f;
			p->die = p->spawn + 1.4f;
		}

		return;
	}

	/* The burst's cards grow until they cover the wall. Keep a column.
	   Sparks in the same effect are not named fire, and they were the sheet.
	   Lights along the same jet are what still wash the wall. */
	if (!view_flame && FX_FlameStreamOn() && FX_FlameStream(p) && p->q.texname &&
		!FX_SmokeImage(p->q.texname))
	{
		int li;

		/* Sparks in this effect are the white sheet. The flame cards stay. */
		if (Q_strcasestr(p->q.texname, "spark"))
		{
			p->alpha = 0;
			p->die = fx_now;
			return;
		}

		/* The effect name dies with the run, and the gap is that restart.
		   Remember the stream so the cards we keep are still the stream. */
		{
			int idx = (int)(p - fx_parts);

			if ((idx >= 0) && (idx < FX_MAX_PARTICLES) && !fx_smoke_name[idx])
			{
				fx_smoke_name[idx] = "fthrow";
			}
		}

		/* Wide cards stacked into a yellow ball. A narrow tongue. */
		if (p->d1 < 8.0f)
		{
			p->d1 = 8.0f;
		}

		if (p->d2 < 26.0f)
		{
			p->d2 = 26.0f;
		}

		if (p->d1 > 10.0f)
		{
			p->d1 = 10.0f;
		}

		if (p->d2 > 30.0f)
		{
			p->d2 = 30.0f;
		}

		/* A rising card is the upright blob. The throw is the one that lies down from the side. */
		{
			float horiz = sqrtf(p->vel[0] * p->vel[0] + p->vel[1] * p->vel[1]);

			if (fabsf(p->vel[2]) >= horiz)
			{
				p->alpha = 0;
				p->die = fx_now;
				return;
			}
		}

		/* Keep a few cards across the gap. The rest of a burst would stack. */
		{
			int n = 0;
			int i;

			for (i = 0; i < FX_MAX_PARTICLES; i++)
			{
				fx_part_t *o = &fx_parts[i];

				if ((o == p) || (o->die <= fx_now) || (o->alpha < 2))
				{
					continue;
				}

				if (!FX_FlameStream(o) || !o->q.texname || FX_SmokeImage(o->q.texname))
				{
					continue;
				}

				if (Q_strcasestr(o->q.texname, "spark"))
				{
					continue;
				}

				/* Only earlier cards count, or every card sees the others and all die. */
				if (o < p)
				{
					n++;
				}
			}

			if (n >= 6)
			{
				p->alpha = 0;
				p->die = fx_now;
				return;
			}

			/* Emitter cards are one-frame: drawn once, then deleted, which is the gap. */
			p->oneframe = false;
			fx_oneframe_drawn[(int)(p - fx_parts)] = false;
			p->clocked = false;
		}

		for (li = 0; li < MAX_DLIGHTS; li++)
		{
			vec3_t gap;

			if (cl_dlights[li].radius <= 0.0f)
			{
				continue;
			}

			VectorSubtract(cl_dlights[li].origin, p->pos, gap);

			if (VectorLength(gap) < 200.0f)
			{
				cl_dlights[li].radius = 0.0f;
				cl_dlights[li].die = cl.time - 1.0f;
			}
		}

		if (p->kind == FXK_BILLBOARD)
		{
			if (p->d1 > 10.0f)
			{
				p->d1 = 10.0f;
			}

			if (p->d2 > 30.0f)
			{
				p->d2 = 30.0f;
			}

			if (p->alpha > 150)
			{
				p->alpha = 150;
			}
		}

		p->die = fx_now + 0.60f;
		if (p->alpha < 140)
		{
			p->alpha = 140;
		}

		return;
	}

	/* The rocket's gb_smoke01 burst is an emitter card. A line copy has no fx.
	   Kill the burst before it can step or be logged. Level smoke has no
	   rockettrail in the name, so it stays. */
	if (FX_SmokeOn() && (p->fx >= 0) && FX_SmokeImage(p->q.texname))
	{
		const char *nm = FX_SmokeEffectName(p);

		if (nm && Q_strcasestr(nm, "rockettrail"))
		{
			p->die = fx_now;
			p->alpha = 0;
			return;
		}
	}

	if (FX_SmokeOn() && FX_SmokeMatch(p))
	{
		FX_SmokeStep(p, step);
		FX_Trails(p, true);
		return;
	}

	if (p->vel[0] || p->vel[1] || p->vel[2])
	{
		if (p->attached)
		{
			VectorMA(p->local, step, p->vel, p->local);
		}
		else if (p->physics)
		{
			if (FX_CollideMove(p, p->pos, p->vel, step, (p->pflags & FXF_REMOVE_ON_HIT) != 0) == 2)
			{
				return;
			}
		}
		else
		{
			VectorMA(p->pos, step, p->vel, p->pos);
		}
	}

	FX_Accelerate(p, p->vel, p->accel, step, p->decel);

	if (p->avel)
	{
		p->angle += step * p->avel;
		p->angle = fmodf(p->angle, FX_TWO_PI);

		if (p->angle < 0)
		{
			p->angle += FX_TWO_PI;
		}
	}

	p->d1 += step * p->r1;
	p->d2 += step * p->r2;

	if ((p->d1 < 0) || (p->d2 < 0))
	{
		if (p->d1 < 0)
		{
			p->d1 = 0;
		}

		if (p->d2 < 0)
		{
			p->d2 = 0;
		}

		p->die = fx_now;
	}

	if (p->clocked)
	{
		float life = p->die - p->spawn;
		float age = fx_now + step - p->spawn;
		float left;

		if (life < 0.001f)
		{
			life = 0.001f;
		}

		left = 1.0f - age / life;

		if (left < 0.0f)
		{
			left = 0.0f;
		}

		/* Recomputed from age. Adding step * arate into an int drops the
		   fraction every frame and finishes the fade early. */
		p->alpha = (int)(p->a0 * left + 0.5f);
	}
	else
	{
		FX_AlphaColour(p, step);
	}

	if (p->pflags & FXF_FLICKER)
	{
		p->angle = FX_flrand(0, 6.28f);
	}

	FX_FlameLog(p, step, dt);
	FX_Trails(p, true);
}

static void
FX_RunLine(fx_part_t *p, float dt)
{
	float T;
	/* Lines were never clocked. Only the flamethrower stream, and only with the switch on. */
	float step = (FX_FlameClockOn() && FX_FlameStream(p)) ? fx_clock_dt : dt;

	/* The stream's line is the red streak on the wall. The tongue is the cards. */
	if (FX_FlameStreamOn() && FX_FlameStream(p))
	{
		p->alpha = 0;
		p->die = fx_now;
		return;
	}
	int i;

	FX_Accelerate(p, p->vel, p->accel, step, p->decel);

	if (!p->stopped)
	{
		VectorMA(p->endvel, step, p->endaccel, p->endvel);
	}

	if (p->attached)
	{
		/* attached lines (SPEC-AMEND-005 I5.16): with "Apply Physics" the start point is
		   still box-traced in world space along the step and a hit kills the line; the
		   attachment update then recomputes both ends from the effect's axes, so the
		   velocity has no lasting effect */
		if (p->physics)
		{
			vec3_t pos;

			VectorCopy(p->pos, pos);

			if (FX_CollideMove(p, pos, p->vel, step, false) != 0)
			{
				p->die = fx_now;
				return;
			}
		}
	}
	else
	{
		if (p->physics)
		{
			if (FX_CollideMove(p, p->pos, p->vel, step, false) != 0)
			{
				p->die = fx_now; /* any hit kills a line */
				return;
			}
		}
		else
		{
			VectorMA(p->pos, step, p->vel, p->pos);
		}

		VectorMA(p->end, step, p->endvel, p->end);
	}

	p->d1 += step * p->r1;
	p->d2 += step * p->r2;

	if (p->d1 < 0)
	{
		p->d1 = 0;
		p->die = fx_now;
	}

	FX_AlphaColour(p, step);
	FX_FlameLog(p, step, dt);

	if (p->lookahead > 0)
	{
		T = p->lookahead;

		for (i = 0; i < 3; i++)
		{
			if (p->attached)
			{
				p->endlocal[i] = p->local[i] + p->vel[i] * T + 0.5f * p->accel[i] * T * T;
			}
			else
			{
				p->end[i] = p->pos[i] + p->vel[i] * T + 0.5f * p->accel[i] * T * T;
			}
		}
	}

	FX_Trails(p, true);
}

static void
FX_RunGhoul(fx_part_t *p, float dt)
{
	int moved;

	FX_Accelerate(p, p->vel, p->accel, dt, p->decel);

	if (p->physics)
	{
		moved = FX_CollideMove(p, p->pos, p->vel, dt, false);

		if (moved == 2)
		{
			return;
		}

		VectorScale(p->gavel, 0.9f, p->gavel);

		if (!p->vel[0] && !p->vel[1] && !p->vel[2])
		{
			VectorClear(p->accel);
			VectorClear(p->gavel);
			p->physics = false;
		}
	}
	else if (p->attached)
	{
		VectorMA(p->local, dt, p->vel, p->local);
	}
	else
	{
		VectorMA(p->pos, dt, p->vel, p->pos);
	}

	VectorMA(p->gangles, dt, p->gavel, p->gangles);

	if (p->gscalerate)
	{
		p->gscale += dt * p->gscalerate;
	}

	if (p->arate)
	{
		FX_AlphaColour(p, dt);
	}

	FX_Trails(p, false);
}

static void
FX_RunTimer(fx_part_t *p)
{
	float f;

	if (fx_now < p->tnext)
	{
		return;
	}

	f = (p->die > p->spawn) ? (p->die - fx_now) / (p->die - p->spawn) : 0;

	if (f < 0)
	{
		f = 0;
	}

	/* the next firing uses the millisecond interval as seconds (original quirk) */
	p->tnext = fx_now + p->tinterval * FX_flrand(1.0f - p->tjitter, 1.0f + p->tjitter);

	if (p->timercb)
	{
		p->timercb(p, f);
	}
}

static void
FX_UpdateAttached(fx_part_t *p)
{
	fx_run_t *r;
	int i;

	if ((p->fx < 0) || (p->fx >= FX_MAX_RUNNING))
	{
		return;
	}

	r = &fx_running[p->fx];

	if (!r->inuse)
	{
		return;
	}

	for (i = 0; i < 3; i++)
	{
		p->pos[i] = r->p.origin[i] + p->local[0] * r->p.fwd[i] + p->local[1] * r->p.right[i] +
			p->local[2] * r->p.up[i];
	}

	if (p->kind == FXK_LINE)
	{
		for (i = 0; i < 3; i++)
		{
			p->end[i] = r->p.origin[i] + p->endlocal[0] * r->p.fwd[i] +
				p->endlocal[1] * r->p.right[i] + p->endlocal[2] * r->p.up[i];
		}
	}
}

/* Narrow corpse diagnostic: use the existing renderer-equivalent bolt
   transform, but first require that the named root bolt is in this pose. */
int FXGB_PosedRootPart(int handle, const char *name);

static qboolean
FX_CorpsePoint(int ent, const char *name, vec3_t point)
{
	const entity_state_t *s = FX_EntityCurrent(ent);
	vec3_t f, r, u;
	int part;
	if (!s || !(s->renderfx & SOF_RF_GHOUL))
		return false;
	part = FXGB_PosedRootPart(s->frame & 0xFFFF, name);
	return part && FXG_BoltFrame(ent, 0, part, false, point, f, r, u, false) &&
		isfinite(point[0]) && isfinite(point[1]) && isfinite(point[2]);
}

static void
FX_CorpseStateTrace(const fx_part_t *p, const char *phase)
{
	Com_Printf("OMCORPSESTATE %s serial %d spawn %.6f die %.6f alpha %d "
		"size %.6f %.6f rate %.6f %.6f rgba %d %d %d flags %x "
		"vel %.6f %.6f %.6f accel %.6f %.6f %.6f "
		"endvel %.6f %.6f %.6f endaccel %.6f %.6f %.6f\n",
		phase, p->serial, p->spawn, p->die, p->alpha, p->d1, p->d2, p->r1, p->r2,
		p->rgb[0], p->rgb[1], p->rgb[2], p->q.flags,
		p->vel[0], p->vel[1], p->vel[2], p->accel[0], p->accel[1], p->accel[2],
		p->endvel[0], p->endvel[1], p->endvel[2], p->endaccel[0], p->endaccel[1], p->endaccel[2]);
}

/* Placement only, once at birth before the first normal integration. Keep
   the authored offsets and line vector, not a standing/bounding-box proxy. */
static void
FX_CorpseBirth(fx_part_t *p)
{
	const fx_run_t *r;
	static cvar_t *trace, *place;
	static const char *names[] = { "gbolt_chest_f", "gbolt_chest_b",
		"gbolt_gut_f", "gbolt_gut_b", "gbolt_groin", "sbolt_mouth", "__om_absent_corpse_bolt__" };
	vec3_t point[7], before, delta;
	qboolean valid[7];
	int k, chosen = -1;
	if ((p->kind != FXK_LINE) || p->attached || (p->spawn != fx_now) ||
		(p->fx < 0) || (p->fx >= FX_MAX_RUNNING))
		return;
	r = &fx_running[p->fx];
	if (!r->inuse || !r->def || (r->source != FXS_GAME) || (r->p.mode != FXA_ENTITY) ||
		Q_stricmp(r->def->name, "environ/onfireburst"))
		return;
	if (!trace)
		trace = Cvar_Get("om_corpsefxtrace", "0", 0);
	if (!place)
		place = Cvar_Get("r_om_corpseplace", "0", 0);
	if ((trace->value <= 0) && (place->value <= 0))
		return;
	for (k = 0; k < (trace->value > 0 ? 7 : 4); k++)
	{
		VectorClear(point[k]);
		valid[k] = FX_CorpsePoint(r->p.ent, names[k], point[k]);
		if (trace->value > 0)
			Com_Printf("OMCORPSEPOINT t %.6f run %d ent %d serial %d point %s valid %d "
				"xyz %.4f %.4f %.4f root %.4f %.4f %.4f birth %.4f %.4f %.4f\n",
				fx_now, r->serial, r->p.ent, p->serial, names[k], valid[k],
				point[k][0], point[k][1], point[k][2], r->p.origin[0], r->p.origin[1], r->p.origin[2],
				p->pos[0], p->pos[1], p->pos[2]);
	}
	VectorCopy(p->pos, before);
	if (trace->value > 0)
		FX_CorpseStateTrace(p, "before");
	if (valid[0] && valid[1] && valid[2] && valid[3])
	{
		/* The two siblings of the authored burst share the two torso points.
		   No RNG consumption; pick the upward surface of the actual pose. */
		k = (p->serial & 1) ? 0 : 2;
		chosen = point[k][2] >= point[k + 1][2] ? k : k + 1;
		if (place->value > 0)
		{
			VectorSubtract(point[chosen], r->p.origin, delta);
			VectorAdd(p->pos, delta, p->pos);
			VectorAdd(p->end, delta, p->end);
		}
	}
	/* Missing pose/point: leave the original birth untouched. */
	if (trace->value > 0)
	{
		FX_CorpseStateTrace(p, "after");
		Com_Printf("OMCORPSEMOVE t %.6f serial %d on %d chosen %d "
			"before %.4f %.4f %.4f after %.4f %.4f %.4f\n",
			fx_now, p->serial, place->value > 0, chosen,
			before[0], before[1], before[2], p->pos[0], p->pos[1], p->pos[2]);
	}
}

void
FX_RunParticles(float dt)
{
	int i;
	fx_part_t *p;

	FX_FOR_LIVE(i)
	{
		p = &fx_parts[i];

		switch (p->kind)
		{
			case FXK_BILLBOARD:
				FX_RunBillboard(p, dt);
				break;

			case FXK_LINE:
				FX_CorpseBirth(p);
				FX_RunLine(p, dt);
				break;

			case FXK_GHOUL:
				FX_RunGhoul(p, dt);
				break;

			case FXK_TIMER:
				FX_RunTimer(p);
				break;

			default:
				break;
		}
	}

	FX_SmokeLights();
	FX_SmokeDump();

	FX_FOR_LIVE(i)
	{
		p = &fx_parts[i];

		if ((p->kind != FXK_FREE) && p->attached)
		{
			FX_UpdateAttached(p);
		}
	}
}

/* ---- hand-off ---------------------------------------------------------------- */

/* Frame order of the original (SPEC-AMEND-005 I5.2): submission (which records are drawn,
   chain boxes, weights and counts), then the effects steps, then RenderFrame, which reads
   the referenced live records. OpenMerc copies the state into each record's quad, so after
   the steps the referenced records are filled again: a record that died during the steps is
   still drawn with its final state, and an emitter particle appended during the steps to a
   chain that already had a drawn particle is linked into that chain (box, weight and count
   keep their pre-step values). Free particles created during the steps are first drawn in
   the next frame. */
static void FX_FillQuad(fx_part_t *p);

void
FX_RefreshScene(void)
{
	int i, idx;
	fx_part_t *p, *prev;
	sof_quadchain_t *c;

	for (i = 0; i < fx_num_scene_quads; i++)
	{
		const char *q = (const char *)fx_scene_quads[i];

		if ((q >= (const char *)fx_parts) && (q < (const char *)(fx_parts + FX_MAX_PARTICLES)))
		{
			p = (fx_part_t *)fx_scene_quads[i]; /* the quad is the record's first member */

			if (p->kind != FXK_FREE)
			{
				FX_FillQuad(p);
			}
		}
	}

	for (i = 0; i < fx_num_scene_chains; i++)
	{
		c = fx_scene_chains[i];

		if (!c->first)
		{
			continue;
		}

		prev = NULL;

		for (idx = (int)((fx_part_t *)c->first - fx_parts); idx >= 0; idx = fx_parts[idx].next)
		{
			p = &fx_parts[idx];

			if ((p->kind == FXK_FREE) || (p->kind == FXK_GHOUL) || p->noimage || fx_viewjet_card[idx].retired)
			{
				continue;
			}

			FX_FillQuad(p);

			if (fx_gbfiretrace && fx_gbfiretrace->value && FX_GBFireRun(p))
			{
				const fx_run_t *r = FX_GBFireRun(p);
				Com_Printf("OMGBFIRE t %.4f run %u part %d source %.1f %.1f %.1f age %.4f left %.4f alpha %d\n",
					fx_now, r->serial, idx, r->p.origin[0], r->p.origin[1], r->p.origin[2],
					fx_now - p->spawn, p->die - fx_now, p->alpha);
			}

			if (prev)
			{
				prev->q.next = &p->q;
			}

			prev = p;
			/* This source's one body was selected before the step. Keep that
			   exact final-state card, even when its deadline crossed in the step;
			   do not append hidden successors or reselect every expired card. */
			if (FX_GBFireRun(p))
			{
				p->q.next = NULL;
				break;
			}
		}
	}
}

void
FX_BeginScene(void)
{
	fx_num_scene_quads = 0;
	fx_num_scene_chains = 0;
}

qboolean
FX_SceneAddQuad(sof_alphaquad_t *q)
{
	if (fx_num_scene_quads >= SOF_MAX_ALPHAQUADS)
	{
		return false;
	}

	fx_scene_quads[fx_num_scene_quads++] = q;
	return true;
}

qboolean
FX_SceneAddChain(sof_quadchain_t *c)
{
	if (fx_num_scene_chains >= SOF_MAX_QUADCHAINS)
	{
		return false;
	}

	fx_scene_chains[fx_num_scene_chains++] = c;
	return true;
}

int
CLFX_SceneAlphaQuads(sof_alphaquad_t ***list)
{
	*list = fx_scene_quads;
	return fx_num_scene_quads;
}

int
CLFX_SceneQuadChains(sof_quadchain_t ***list)
{
	*list = fx_scene_chains;
	return fx_num_scene_chains;
}

/* The effect file's name, not the shared sprite. sparkpart.m32 is both a campfire
   and a spark, gb_smoke01 is both smoke and a dust cloud. A cold token in the
   effect name wins, then a hot or smoke token, then the same test on the sprite. */
static int
FX_NameHeat(const char *name)
{
	if (!name || !name[0])
	{
		return OM_FXHEAT_NONE;
	}

	if (Q_strcasestr(name, "muzzle") || Q_strcasestr(name, "flash") || Q_strcasestr(name, "spark") ||
		Q_strcasestr(name, "tracer") || Q_strcasestr(name, "blood") || Q_strcasestr(name, "dust") ||
		Q_strcasestr(name, "debris") || Q_strcasestr(name, "snow") || Q_strcasestr(name, "water") ||
		Q_strcasestr(name, "splash") || Q_strcasestr(name, "powder") || Q_strcasestr(name, "paper") ||
		Q_strcasestr(name, "shard") || Q_strcasestr(name, "chunk") || Q_strcasestr(name, "gore"))
	{
		return OM_FXHEAT_COLD;
	}

	if (Q_strcasestr(name, "fire") || Q_strcasestr(name, "flame") || Q_strcasestr(name, "flare") ||
		Q_strcasestr(name, "burn") || Q_strcasestr(name, "lava") || Q_strcasestr(name, "ember") ||
		Q_strcasestr(name, "phos") || Q_strcasestr(name, "magma"))
	{
		return OM_FXHEAT_HOT;
	}

	if (Q_strcasestr(name, "smoke") || Q_strcasestr(name, "fume") || Q_strcasestr(name, "steam"))
	{
		return OM_FXHEAT_SMOKE;
	}

	return OM_FXHEAT_NONE;
}

static int
FX_EffectHeat(const fx_part_t *p)
{
	int k = OM_FXHEAT_NONE;

	if ((p->fx >= 0) && (p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse && fx_running[p->fx].def)
	{
		k = FX_NameHeat(fx_running[p->fx].def->name);
	}

	if (!k)
	{
		k = FX_NameHeat(p->q.texname);
	}

	return k;
}

static void
FX_FillQuad(fx_part_t *p)
{
	sof_alphaquad_t *q = &p->q;
	qboolean view_flame = FX_LocalFlameNote(p) && Cvar_VariableValue("r_om_viewflame");

	VectorCopy(p->pos, q->origin);

	if (p->kind == FXK_LINE)
	{
		VectorCopy(p->end, q->v0c);
		q->f18 = p->d1;
		q->f1c = 0;
	}
	else
	{
		q->v0c[0] = p->d1;
		q->v0c[1] = p->d2;
		q->v0c[2] = 0;
		q->f18 = cosf(p->angle);
		q->f1c = sinf(p->angle);
	}

	q->color[0] = p->rgb[0];
	q->color[1] = p->rgb[1];
	q->color[2] = p->rgb[2];
	q->color[3] = (byte)p->alpha;
	/* A stock card shrinks to nothing and stays bright, so the church fills with
	   little dots. Fade only those spent cards. Tongues and a full-size card stay.
	   Heat off does not come through here. */
	if ((p->prim != FX_TONGUE_PRIM) && (p->fx >= 0) && (p->fx < FX_MAX_RUNNING) &&
		fx_running[p->fx].inuse && fx_running[p->fx].def)
	{
		static cvar_t *fx_heat;
		const char *nm = fx_running[p->fx].def->name;
		float lim = 0.0f;

		if (!fx_heat)
		{
			fx_heat = Cvar_Get("r_om_fxheat", "-1", CVAR_ARCHIVE);
		}

		if (fx_heat->value > 0.0f)
		{
			if (Q_strcasestr(nm, "firelarge"))
			{
				lim = 8.0f;
			}
			else if (Q_strcasestr(nm, "firesmall") || Q_strcasestr(nm, "gbfire"))
			{
				lim = 2.2f;
			}
		}

		if ((lim > 0.0f) && (p->d1 < lim))
		{
			q->color[3] = (byte)(p->alpha * (p->d1 / lim));
		}
	}
	q->next = NULL;

	/* B3: this card's own motion, and whether the effect itself is hot. A quad that
	   never passed through here has no magic, so leftover bytes are not a velocity. */
	if ((p->prim == FX_TONGUE_PRIM) && (q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 12))
	{
		q->flags |= AQ_ADDITIVE; /* restore the original blend when firevol is switched off */
	}
	q->engine[0] = OM_FXHEAT_MAGIC;
	q->engine[1] = (unsigned char)FX_EffectHeat(p);
	q->engine[2] = q->engine[3] = 0;

	if ((p->prim != FX_TONGUE_PRIM) && (p->kind == FXK_BILLBOARD) && FX_FireVolForParticle(p) &&
		q->texname && Q_strcasestr(q->texname, "sparkpart") && (p->fx >= 0) &&
		(p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse && fx_running[p->fx].def &&
		(Q_strcasestr(fx_running[p->fx].def->name, "firesmall") ||
		 Q_strcasestr(fx_running[p->fx].def->name, "firelarge")))
	{
		q->engine[3] = 13; /* authored fire spark, not a generic spark/explosion */
		q->engine[2] = (unsigned char)((p - fx_parts) % 251); /* stable fold phase */
	}

	if ((p->prim == FX_TONGUE_PRIM) && FX_FireVolForParticle(p) && (p->fx >= 0) &&
		(p->fx < FX_MAX_RUNNING) && fx_running[p->fx].inuse && fx_running[p->fx].def &&
		(Q_strcasestr(fx_running[p->fx].def->name, "firesmall") ||
		 Q_strcasestr(fx_running[p->fx].def->name, "firelarge")))
	{
		q->engine[3] = 12; /* procedural tongue; keep the source's spark cards */
		q->flags = (unsigned short)((q->flags & ~(AQ_ADDITIVE | AQ_DARKEN | AQ_VOLUME)) | AQ_NOVOLUME);
		q->normal[0] = (float)(p - fx_parts) * 0.618034f;
	}

	if (view_flame && (p->kind == FXK_BILLBOARD) && FX_SmokeImage(q->texname))
	{
		/* Let the authored puff drift and die instead of pinning every puff
		   on the same spot in front of the flame. */
		q->origin[2] += 13.0f;
		q->v0c[0] = Q_clamp(q->v0c[0] * 2.5f, 1.0f, 8.0f);
		q->v0c[1] = Q_clamp(q->v0c[1] * 2.5f, 1.0f, 8.0f);
		q->engine[3] = 11;
		q->flags = (unsigned short)((q->flags & ~(AQ_ADDITIVE | AQ_DARKEN | AQ_VOLUME)) | AQ_NOVOLUME);
	}
	else if (FX_FlameStreamOn() && FX_FlameStream(p) && p->q.texname && FX_SmokeImage(p->q.texname))
	{
		/* Sit on the jet, not on this puff's own height. That height was above the side camera. */
		q->engine[3] = 4;
		if (fx_jet_org_set)
		{
			VectorCopy(fx_jet_org, q->origin);
			VectorMA(q->origin, 6.0f, fx_jet_dir, q->origin);
			q->origin[0] += 4.0f * sinf(fx_now * 2.0f);
			q->origin[1] += 3.0f * cosf(fx_now * 1.5f);
			q->origin[2] += 22.0f;
		}
		else
		{
			q->origin[2] += 8.0f;
		}
		q->flags = (unsigned short)((q->flags & ~(AQ_ADDITIVE | AQ_DARKEN | AQ_VOLUME)) | AQ_NOVOLUME);
		q->v0c[0] = 16.0f;
		q->v0c[1] = 16.0f;
	}

	if (FX_FireVolForParticle(p) && p->q.texname && FX_SmokeImage(p->q.texname))
	{
		const char *nm = FX_SmokeEffectName(p);

		if (nm && (Q_strcasestr(nm, "gbfire") || Q_strcasestr(nm, "firesmall") ||
			Q_strcasestr(nm, "firelarge")))
		{
			q->engine[3] = 3;
		}
	}

	/* gb_fire02 is a real flame on an opaque black square. The black
	   hides the wall and the dark orange never reads. Flag it; the
	   renderer paints the bright pixels and drops the square. */
	if (FX_FireVolForParticle(p) && (p->kind == FXK_BILLBOARD) && p->q.texname &&
		Q_strcasestr(p->q.texname, "gb_fire") && (p->fx >= 0) && (p->fx < FX_MAX_RUNNING) &&
		fx_running[p->fx].inuse && fx_running[p->fx].def &&
		Q_strcasestr(fx_running[p->fx].def->name, "gbfire"))
	{
		/* Wall only. The stream uses 7 and must not pick up this oval. */
		q->engine[3] = 9;
		p->oneframe = false;
		fx_oneframe_drawn[(int)(p - fx_parts)] = false;
		q->flags = (unsigned short)((q->flags & ~(AQ_ORIENTED | AQ_NOVOLUME)) | AQ_VOLUME | AQ_ADDITIVE);
		q->origin[2] += 10.0f;

		/* Authored size runs from a speck to a blob, and a shrinking
		   axis sets die to now. Freeze the tongue where it spawned. A clocked
		   card rebuilds alpha from a0, so the drawn alpha alone does not hold. */
		q->v0c[0] = 18.0f;
		q->v0c[1] = 24.0f;
		p->d1 = 18.0f;
		p->d2 = 24.0f;
	}

	if (!view_flame && FX_FlameStreamOn() && FX_FlameStream(p) && (p->kind == FXK_BILLBOARD) &&
		p->q.texname && !FX_SmokeImage(p->q.texname))
	{
		/* A full-card disk covered the door. This one is only the bright core. */
		q->engine[3] = 9;
		q->flags = (unsigned short)((q->flags & ~(AQ_ORIENTED | AQ_NOVOLUME)) | AQ_VOLUME | AQ_ADDITIVE);
		VectorCopy(p->vel, q->normal);
		{
			float horiz = sqrtf(p->vel[0] * p->vel[0] + p->vel[1] * p->vel[1]);

			/* A rising card became a second vertical blob. Only the throw is a row. */
			if (VectorNormalize(q->normal) > 10.0f)
			{
				/* 2 is the rising card: it drew a second vertical blob. */
				q->engine[2] = (horiz > fabsf(p->vel[2])) ? 1 : 2;
			}
		}

		q->v0c[0] = 8.0f;
		q->v0c[1] = 12.0f;
		VectorCopy(q->origin, fx_jet_org);
		VectorCopy(q->normal, fx_jet_dir);
		fx_jet_org_set = 1;

	}

	/* The jet's line is a white beam. The round cards stay as they are. */
	if (!view_flame && FX_FlameStreamOn() && FX_FlameStream(p) && (p->kind == FXK_LINE) &&
		p->q.texname && !FX_SmokeImage(p->q.texname))
	{
		if (q->color[0] > 80)
		{
			q->color[0] = 80;
		}

		if (q->color[1] > 22)
		{
			q->color[1] = 22;
		}

		if (q->color[2] > 4)
		{
			q->color[2] = 4;
		}
	}

	memcpy(q->engine + 4, p->vel, 3 * sizeof(float));
	/* Dev-only attribution of the submitted image to its actual effect/run. */
	if (fx_trace && (fx_trace->value >= 4))
	{
		static int frame = -1;
		static float next;
		static qboolean sample;
		const fx_run_t *r = ((p->fx >= 0) && (p->fx < FX_MAX_RUNNING)) ? &fx_running[p->fx] : NULL;
		if (frame != cls.framecount)
		{
			frame = cls.framecount;
			sample = (fx_trace->value >= 5) || (fx_now >= next);
			if (sample)
				next = fx_now + 0.1f;
		}
		if (sample)
			FX_TraceLog("OMFIRESOURCE frame %d t %.6f q %p serial %d run %u name %s source %d mode %d ent %d prim %d tex %s tag %d flags %04x org %.4f %.4f %.4f size %.4f %.4f age %.4f life %.4f alpha %d\n",
				cls.framecount, fx_now, (void *)q, p->serial, r && r->inuse ? r->serial : 0,
				r && r->inuse && r->def ? r->def->name : "-", r ? (int)r->source : -1,
				r ? (int)r->p.mode : -1, r ? r->p.ent : 0, p->prim, q->texname ? q->texname : "-",
				q->engine[3], q->flags, q->origin[0], q->origin[1], q->origin[2], q->v0c[0], q->v0c[1],
				fx_now - p->spawn, p->die - p->spawn, p->alpha);
	}
}

static qboolean
FX_ViewJetCardReplaced(fx_part_t *p)
{
	int idx = (int)(p - fx_parts);
	qboolean replaced;
	if (fx_viewjet_card[idx].retired)
		return true;
	replaced = ((p->kind == FXK_BILLBOARD) || (p->kind == FXK_LINE)) && p->q.texname &&
		!FX_SmokeImage(p->q.texname) && (p->fx >= 0) && (p->fx < FX_MAX_RUNNING) &&
		FX_ViewJetReplaces(&fx_running[p->fx]);
	/* Exactly the keeper's flame eligibility, never smoke/sparks or another run. */
	if (replaced && (p->kind == FXK_BILLBOARD) &&
		(Q_strcasestr(p->q.texname, "flameball") || Q_strcasestr(p->q.texname, "gb_fire03") ||
		 Q_strcasestr(p->q.texname, "gb_flame")))
	{
		const fx_run_t *r = &fx_running[p->fx];
		if ((r->source == FXS_GAME) && (r->p.ent == cl.playernum + 1) &&
			!Q_stricmp(r->def->name, "weapons/playermz/fthrow2"))
		{
			/* A real view-jet draw consumed this card. Keep it hidden through
			   release/switch/cvar changes and let its original lifetime end. */
			fx_viewjet_card[idx].retired = true;
			p->die = Q_min(p->die, fx_viewjet_card[idx].deadline);
			if (fx_trace && (fx_trace->value >= 3))
				FX_TraceLog("OMVIEWCARD retire t %.4f serial %d run %u age %.4f life %.4f alpha %d prim %d %s\n",
					fx_now, p->serial, r->serial, fx_now - p->spawn, p->die - p->spawn, p->alpha,
					p->prim, p->q.texname);
		}
	}
	return replaced;
}

void
FX_SubmitParticles(void)
{
	int i;
	fx_part_t *p;

	/* One Frame particles drawn in the previous frame die now (a freed record's mark went with it) */
	FX_FOR_LIVE(i)
	{
		if (fx_oneframe_drawn[i])
		{
			fx_oneframe_drawn[i] = false;
			p = &fx_parts[i];

			if ((p->kind != FXK_FREE) && p->oneframe)
			{
				FX_FreeParticle(p);
			}
		}
	}

	/* The burst draws every new card before the sim can thin it. Keep four,
	   and make those bright enough to see in the gap. */
	{
		int n = 0;

		FX_FOR_LIVE(i)
		{
			p = &fx_parts[i];

			if (!p->q.texname || (!Q_strcasestr(p->q.texname, "flameball") &&
				!Q_strcasestr(p->q.texname, "gb_fire03") &&
				!Q_strcasestr(p->q.texname, "gb_flame")))
			{
				continue;
			}

			{
				float horiz = sqrtf(p->vel[0] * p->vel[0] + p->vel[1] * p->vel[1]);

				if (fabsf(p->vel[2]) >= horiz)
				{
					p->alpha = 0;
					p->die = fx_now;
					continue;
				}
			}

			if (n >= 1)
			{
				p->alpha = 0;
				p->die = fx_now;
				continue;
			}

			n++;
			if (FX_ViewJetCardReplaced(p) && fx_viewjet_card[i].retired)
				continue; /* keep the existing selection, never renew a replaced card */
			p->oneframe = false;
			fx_oneframe_drawn[i] = false;

			if (p->alpha < 160)
			{
				p->alpha = 160;
			}

			if (p->d1 < 8.0f)
			{
				p->d1 = 8.0f;
			}

			if (p->d2 < 8.0f)
			{
				p->d2 = 8.0f;
			}

			p->die = fx_now + 0.40f;
		}
	}

	FX_FOR_LIVE(i)
	{
		p = &fx_parts[i];

		if ((p->kind == FXK_FREE) || (p->kind == FXK_TIMER))
		{
			continue;
		}

		/* Emitter chains draw their own cards. A standing-fire tongue is owned
		   by the run (the effect name, not "sparkpart", decides the heat) and
		   is drawn here as its own card. */
		if ((p->fx >= 0) && (p->prim != FX_TONGUE_PRIM))
		{
			continue;
		}

		if ((p->die <= fx_now) || p->noimage)
		{
			continue;
		}

		if (p->kind == FXK_GHOUL)
		{
			FXG_AddParticleEntity(p); /* a renderer entity */
			continue;
		}

		if (FX_ViewJetCardReplaced(p))
		{
			continue;
		}

		FX_FillQuad(p);

		if (FX_SceneAddQuad(&p->q) && p->oneframe)
		{
			fx_oneframe_drawn[i] = true;
		}
	}
}

void
FX_SubmitChains(void)
{
	int i, j, idx, next;
	fx_run_t *r;
	fx_slot_t *s;
	fx_part_t *p, *first, *prev;
	sof_quadchain_t *c;
	float w;
	qboolean firstline;
	if (!fx_gbfiretrace)
		fx_gbfiretrace = Cvar_Get("om_gbfiretrace", "0", 0);
	if (fx_gbfiretrace->value)
		Com_Printf("OMGBFRAME t %.4f\n", fx_now);

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		r = &fx_running[i];

		if (!r->inuse)
		{
			continue;
		}

		for (j = 0; j < r->def->eft.count; j++)
		{
			s = &r->slot[j];

			if ((r->def->eft.prims[j].type != FXP_EMITTER) || (s->head < 0))
			{
				continue;
			}

			c = &s->chain;
			memset(c, 0, sizeof(*c));
			c->owner = r;
			first = prev = NULL;
			firstline = true;

			for (idx = s->head; idx >= 0; idx = next)
			{
				p = &fx_parts[idx];
				next = p->next;

				if (p->oneframe && fx_oneframe_drawn[idx])
				{
					fx_oneframe_drawn[idx] = false;
					FX_FreeParticle(p);
					continue;
				}

				if (p->die <= fx_now)
				{
					FX_FreeParticle(p);
					continue;
				}

				/* The stream stays a tongue. The switch only lifts its smoke.
				   A volume fan on these cards was a white ball and hid the column. */
				if ((p->kind == FXK_BILLBOARD) && FX_FlameStream(p) &&
					!FX_SmokeImage(p->q.texname))
				{
					p->q.flags &= ~AQ_VOLUME;
				}

				/* Standing fire. Smoke on the same effect keeps its own card. */
				if ((p->kind == FXK_BILLBOARD) && FX_LevelFire(p))
				{
					if (FX_FireVolForParticle(p))
					{
						p->q.flags |= AQ_VOLUME;
					}
					else
					{
						p->q.flags &= ~AQ_VOLUME;
					}
				}

				if ((p->q.flags & AQ_HIDDEN) && !(p->pflags & FXF_PHYSICS))
				{
					FX_FreeParticle(p); /* dropped by the renderer's level of detail */
					continue;
				}

				if (p->kind == FXK_GHOUL)
				{
					if (!first)
					{
						first = p; /* a chain headed by a Ghoul particle is not added */
					}

					FXG_AddParticleEntity(p); /* a renderer entity */
					continue;
				}

					if (p->noimage)
				{
					continue;
				}

				/* The smoke line stays alive and keeps its image so it can drop
				   copies. It is not drawn. A fire line still is. */
				if (FX_SmokeOn() && (p->kind == FXK_LINE) && FX_SmokeImage(p->q.texname))
				{
					continue;
				}

				if (FX_ViewJetCardReplaced(p))
				{
					continue;
				}

				if (FX_GBFireHidden(p))
					continue;
				FX_FillQuad(p);

				if (!first)
				{
					first = p;
					VectorCopy(p->pos, c->mins);
					VectorCopy(p->pos, c->maxs);
				}

				if (first->kind == FXK_GHOUL)
				{
					continue;
				}

				AddPointToBounds(p->pos, c->mins, c->maxs);

				if (p->kind == FXK_LINE)
				{
					AddPointToBounds(p->end, c->mins, c->maxs);
					(void)firstline;
					firstline = false;
				}

				if (prev)
				{
					prev->q.next = &p->q;
				}
				else
				{
					c->first = &p->q;
				}

				prev = p;
				c->count++;

				if ((p->die - fx_now >= 0.05f) && !(p->q.flags & AQ_HIDDEN))
				{
					if (p->kind == FXK_LINE)
					{
						w = 5.0f * p->d1;
					}
					else if (p->q.flags & AQ_ORIENTED)
					{
						w = p->d1 * p->d2 * 0.5f;
					}
					else
					{
						w = p->d1 * p->d2;
					}

					c->weight += w;
				}

				if (p->oneframe)
				{
					fx_oneframe_drawn[idx] = true;
				}
			}

			if (c->first && first && (first->kind != FXK_GHOUL))
			{
				fx_stat_chains++;
				fx_stat_chainquads += c->count;
				FX_SceneAddChain(c);
			}
		}
	}
}
