/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Client effects system: effect tables (configstring and by-name), running
 * effects (start, attachment refresh, one-shot primitives, end), the effects
 * clock, entity effect slots, svc_effect, camera shake, the effect editor
 * commands and the public life-cycle hooks.
 *
 * Implements: SPEC-400 (Cvars and commands, Effect parameters, Timebase,
 * Effect tables and lookup, Starting an effect, Updating a running effect,
 * Entity effect slots, View weapon, Camera shake, Editor), SPEC-AMEND-001 B
 * (svc_effect flag 0x20), SPEC-201 s.5 (svc_effect payload), SPEC-202 s.2
 * (events and effect slots of the entity state)
 */

#include "fx_local.h"
#include "../../common/header/om_fxcfg.h"
#include "../header/sofclient.h" /* CL_SoF_GameFov (ENG2) */
#include "../header/cl_ghoul.h" /* CL_Ghoul_GameClock (D1) */
#include "../../common/header/sof/refapi.h" /* OM_WaterImpact (GFX-modern) */

static fx_def_t fx_cs_defs[FX_MAX_DEFS];
static fx_def_t fx_named[FX_MAX_NAMED];
static int fx_num_named;
static fx_def_t fx_editdef;
static qboolean fx_editloaded;
static float fx_editnext;
static qboolean fx_inited;
static cvar_t *fx_enable;
static cvar_t *fx_viewflame;

fx_run_t fx_running[FX_MAX_RUNNING];
float fx_now;
float fx_shake, fx_shake_decay;

static float fx_slot_next[1024][4];
/* OpenMerc: the instance last started by each entity effect slot (index + 1, 0 = none) and its serial */
static short fx_slot_run[1024][4];
static unsigned fx_slot_serial[1024][4];
static unsigned fx_run_serial;
static cvar_t *fx_slotstack;
int fx_pool_drop_world, fx_pool_drop_own, fx_pool_evicted, fx_pool_slot_capped;
static float fx_framerate = 30;
static int fx_last_realtime;

/* ---- entity-state extension (events, effect slots) ------------------------ */

typedef struct
{
	byte ev[3];
	byte parm[3];
	short slots[12];
} fx_stateext_t;

static fx_stateext_t fx_ext_ring[MAX_PARSE_ENTITIES];
static fx_stateext_t fx_ext_base[1024];

static fx_stateext_t *
FX_Ext(const entity_state_t *s)
{
	if (!s)
	{
		return NULL;
	}

	if ((s >= cl_parse_entities) && (s < cl_parse_entities + MAX_PARSE_ENTITIES))
	{
		return &fx_ext_ring[s - cl_parse_entities];
	}

	if (cl_entities && (s->number > 0) && (s->number < 1024) && (s->number < cl_numentities) &&
		(s == &cl_entities[s->number].baseline))
	{
		return &fx_ext_base[s->number];
	}

	return NULL;
}

void
CLFX_DeltaBegin(const entity_state_t *from, entity_state_t *to)
{
	fx_stateext_t *t = FX_Ext(to), *f = FX_Ext(from);

	if (!t)
	{
		return;
	}

	if (f)
	{
		if (f != t)
		{
			*t = *f;
		}
	}
	else
	{
		memset(t, 0, sizeof(*t));
	}

	/* events are never inherited (SPEC-202 2.2, receiver rule) */
	t->ev[0] = t->ev[1] = t->ev[2] = 0;
}

void
CLFX_DeltaEvent(entity_state_t *to, int i, int event, int parm)
{
	fx_stateext_t *t = FX_Ext(to);

	if (!t || (i < 0) || (i > 2))
	{
		return;
	}

	t->ev[i] = (byte)(event & 0x7F);
	t->parm[i] = (byte)parm;
}

void
CLFX_DeltaSlot(entity_state_t *to, int i, int value)
{
	fx_stateext_t *t = FX_Ext(to);

	if (!t || (i < 0) || (i > 11))
	{
		return;
	}

	t->slots[i] = (short)value;
}

const short *
CLFX_StateSlots(const entity_state_t *s)
{
	fx_stateext_t *e = FX_Ext(s);

	return e ? e->slots : NULL;
}

/* entity events of a new frame (SPEC-401 Dispatch item 2) */
void
CLFX_FrameParsed(void)
{
	int i, j, n;
	entity_state_t *s;
	fx_stateext_t *e;

	for (i = 0; i < cl.frame.num_entities; i++)
	{
		n = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		s = &cl_parse_entities[n];
		e = &fx_ext_ring[n];

		/* gm_sentry: one casing per firing snapshot, not per rendered frame.
		   Zero rounds is the last shot; 201/202 are placement ghosts. */
		if (s->renderfx == SOF_RF_SENTRY && s->modelindex == 1 && s->frame <= 200 &&
			(s->skinnum & (16384 | 2048)) == (16384 | 2048) && CLFX_Wanted())
		{
			FX_SentryBrass(s);
		}

		for (j = 0; j < 3; j++)
		{
			if (e->ev[j])
			{
				FX_EntityEvent(s->number, e->ev[j], e->parm[j]);
			}
		}
	}
}

void
CLFX_CulledEvent(int event, int parm, int dist, const vec3_t dir)
{
	/* every 1.07f event handler needs an entity: culled events do nothing
	   (SPEC-401 Dispatch item 2, SPEC-201 s.24) */
	FX_TraceLog("culledEvent %d parm %d dist %d dir (%.2f %.2f %.2f): nothing\n", event, parm,
			dist * 4, dir[0], dir[1], dir[2]);
}

/* ---- definitions ----------------------------------------------------------- */

static void
FX_RegisterDef(fx_def_t *d)
{
	int i;
	fx_eft_prim_t *p;
	char name[MAX_QPATH];

	for (i = 0; i < d->eft.count; i++)
	{
		p = &d->eft.prims[i];
		d->sfx[i] = NULL;
		d->model[i] = NULL;

		if (p->type == FXP_SOUND)
		{
			if (p->u.sound.name[0])
			{
				d->sfx[i] = S_RegisterSound(p->u.sound.name);
			}
		}
		else if (p->type == FXP_EMITTER)
		{
			if ((p->u.emitter.p.ptype == FXPT_GHOUL) || (p->u.emitter.p.ptype == FXPT_DEBRIS))
			{
				Q_strlcpy(name, p->u.emitter.p.graphic, sizeof(name));
				d->model[i] = FXG_RegisterModel(NULL, name);
			}
			else if (p->u.emitter.p.graphic[0])
			{
				FX_RegisterSpriteName(p->u.emitter.p.graphic);
			}
		}
		else if (p->type == FXP_DECAL)
		{
			FX_RegisterSpriteName(p->u.decal.name);
		}
	}
}

static qboolean
FX_LoadDef(fx_def_t *d, const char *name)
{
	char path[MAX_OSPATH], err[128];
	byte *buf;
	int len, left;

	memset(d, 0, sizeof(*d));
	Q_strlcpy(d->name, name, sizeof(d->name));

	/* openMERC GFX-modern: the renderer's rain (r_om_rain) replaces the maps' own rain effects (arm1 environ/gb_rain:
	   a column of streaks by one wall) */
	{
		static cvar_t *rain;
		char low[MAX_QPATH];
		const char *r;

		if (!rain)
		{
			rain = Cvar_Get("r_om_rain", "1", CVAR_ARCHIVE);
		}

		Q_strlcpy(low, name, sizeof(low));
		Q_strlwr(low);
		r = strstr(low, "rain");

		/* "rain" starting a word ("gb_rain"), not "bloodrain" (a gore effect) or "train" */
		if (rain->value >= 1 && r && ((r == low) || !isalpha((unsigned char)r[-1])))
		{
			return false;
		}
	}

	Com_sprintf(path, sizeof(path), "effects/%s.eft", name);
	len = FS_LoadFile(path, (void **)&buf);

	if (!buf)
	{
		Com_Printf("FX_System: Unable to find file %s\n", path);
		return false;
	}

	if (FX_ParseEft(buf, len, &d->eft, err, sizeof(err), &left))
	{
		/* invalid files are empty definitions (SPEC-400 .eft layout) */
		Com_DPrintf("FX_System: %s is invalid: %s\n", path, err);
		memset(&d->eft, 0, sizeof(d->eft));
		FS_FreeFile(buf);
		return false;
	}

	FS_FreeFile(buf);
	d->loaded = true;
	FX_RegisterDef(d);
	return true;
}

fx_def_t *
FX_ConfigEffect(int slot)
{
	if ((slot <= 0) || (slot >= FX_MAX_DEFS))
	{
		return NULL;
	}

	return &fx_cs_defs[slot];
}

fx_def_t *
FX_FindEffect(const char *name)
{
	int i;
	fx_def_t *d;

	if (!name || !name[0])
	{
		return NULL;
	}

	for (i = 1; i < FX_MAX_DEFS; i++)
	{
		if (fx_cs_defs[i].loaded && !Q_stricmp(fx_cs_defs[i].name, name))
		{
			return &fx_cs_defs[i];
		}
	}

	for (i = 0; i < fx_num_named; i++)
	{
		if (fx_named[i].loaded && !Q_stricmp(fx_named[i].name, name))
		{
			return &fx_named[i];
		}
	}

	if (fx_num_named >= FX_MAX_NAMED)
	{
		return NULL; /* table full: the request is ignored */
	}

	d = &fx_named[fx_num_named++];

	if (!FX_LoadDef(d, name))
	{
		d->name[0] = 0; /* the entry is used up and the name forgotten */
	}

	return d;
}

void
CLFX_EffectConfigString(int slot, const char *name)
{
	if ((slot <= 0) || (slot >= FX_MAX_DEFS))
	{
		return;
	}

	if (!cl.refresh_prepped)
	{
		return; /* loaded by the precache */
	}

	if (!name || !name[0])
	{
		memset(&fx_cs_defs[slot], 0, sizeof(fx_cs_defs[slot]));
		return;
	}

	FX_LoadDef(&fx_cs_defs[slot], name);
}

void
CLFX_RegisterSounds(void)
{
	int i;

	FX_ClearSoundList();

	for (i = 1; i < FX_MAX_DEFS; i++)
	{
		if (fx_cs_defs[i].loaded)
		{
			FX_RegisterDef(&fx_cs_defs[i]);
		}
	}

	for (i = 0; i < fx_num_named; i++)
	{
		if (fx_named[i].loaded)
		{
			FX_RegisterDef(&fx_named[i]);
		}
	}

	if (fx_editloaded)
	{
		FX_RegisterDef(&fx_editdef);
	}
}

/* ---- running effects -------------------------------------------------------- */

void
FX_DefaultParams(fx_params_t *p)
{
	memset(p, 0, sizeof(*p));
	VectorSet(p->fwd, 1, 0, 0);
	VectorSet(p->right, 0, 1, 0);
	VectorSet(p->up, 0, 0, 1);
	p->mode = FXA_POSITION;
	p->part = -1;
}

void
FX_ClearRunning(void)
{
	memset(fx_running, 0, sizeof(fx_running));
}

/* OpenMerc: effects of the local player's own entity (view-weapon notes, own muzzle
   flash and shells, effects attached to the own entity) are never refused */
static qboolean
FX_IsPriority(const fx_params_t *p)
{
	return (p->mode == FXA_VIEWBOLT) ||
		(((p->mode == FXA_ENTITY) || (p->mode == FXA_BOLT)) && (p->ent > 0) && FX_IsLocalPlayer(p->ent));
}

/* frees a running effect before its slot is reused: its particles live on unowned
   (they keep their own life time, as particles of a detached effect do) */
static void
FX_ReleaseRun(fx_run_t *r)
{
	int j, idx, next;

	if (!r->inuse)
	{
		return;
	}

	/* tongues are not on an emitter list; a reused slot must not inherit them */
	FX_ClearTongues((int)(r - fx_running));

	for (j = 0; (j < FX_MAX_PRIMS) && r->def && (j < r->def->eft.count); j++)
	{
		for (idx = r->slot[j].head; (idx >= 0) && (idx < FX_MAX_PARTICLES); idx = next)
		{
			next = fx_parts[idx].next;
			fx_parts[idx].fx = -1;
			fx_parts[idx].prim = -1;
			fx_parts[idx].next = -1;
		}

		r->slot[j].head = -1;
		r->slot[j].live = 0;
	}

	r->inuse = false;
}

/* the running world effect to replace when the pool is full: the farthest from the
   view (the oldest on a tie); a world request takes it only when it is at least
   1024 units nearer than that effect. -1 = none. */
static int
FX_EvictCandidate(const fx_params_t *p, qboolean priority)
{
	int i, best = -1;
	float d, bestd = -1, bests = 0;
	vec3_t v;

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		if (!fx_running[i].inuse || fx_running[i].priority)
		{
			continue;
		}

		VectorSubtract(fx_running[i].p.origin, cl.refdef.vieworg, v);
		d = VectorLength(v);

		if ((d > bestd) || ((d == bestd) && (fx_running[i].start < bests)))
		{
			best = i;
			bestd = d;
			bests = fx_running[i].start;
		}
	}

	if ((best >= 0) && !priority)
	{
		if ((p->mode == FXA_ENTITY) || (p->mode == FXA_BOLT))
		{
			FX_EntityLerpOrigin(p->ent, v);
		}
		else
		{
			VectorCopy(p->origin, v);
		}

		VectorSubtract(v, cl.refdef.vieworg, v);

		if (VectorLength(v) + 1024.0f > bestd)
		{
			return -1;
		}
	}

	return best;
}

int
FX_StartEffect(fx_def_t *def, const fx_params_t *p, int source)
{
	int i, seg;
	fx_run_t *r;
	const fx_eft_prim_t *pr;
	qboolean priority;

	if (fx_edit && fx_edit->value && fx_editloaded)
	{
		seg = (int)fx_editsegment->value;

		if (!seg || (seg == source))
		{
			def = &fx_editdef;
		}
	}

	if (!def || !def->loaded || (def->eft.count <= 0))
	{
		return -1; /* an empty definition plays nothing */
	}

	/* GFX-modern: a splash (bullets in water, environ/bulletsplash) rings the water around it (the renderer's
	   OM_WaterImpact; a fountain is no impact) */
	if (Q_strcasestr(def->name, "splash") && !Q_strcasestr(def->name, "fountain"))
	{
		extern void *reflib_handle;
		extern unsigned reflib_gen;
		static OM_WaterImpact_t impact;
		static unsigned gen;

		if (gen != reflib_gen)
		{
			gen = reflib_gen;
			impact = reflib_handle ?
				(OM_WaterImpact_t)Sys_GetProcAddress(reflib_handle, OM_SOFREF_WATERIMPACT_NAME) : NULL;
		}

		if (impact)
		{
			impact(p->origin, 1.0f);
		}
	}

	priority = FX_IsPriority(p);

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		if (!fx_running[i].inuse)
		{
			break;
		}
	}

	if (i == FX_MAX_RUNNING)
	{
		/* all 256 in use. 1.07f ignores the request (SPEC-400); OpenMerc deviation
		   (docs/DEVIATIONS.md): the local player's own effects are never refused, and a
		   world effect much nearer than the farthest running one replaces it */
		i = FX_EvictCandidate(p, priority);

		if (i < 0)
		{
			if (priority)
			{
				fx_pool_drop_own++;
				Com_DPrintf("fx: pool full, own effect '%s' dropped\n", def->name);
			}
			else
			{
				fx_pool_drop_world++;
			}

			if (fx_trace && fx_trace->value)
			{
				Com_Printf("fx: pool full, '%s' ent %d dropped%s\n", def->name, p->ent,
						priority ? " (OWN)" : "");
			}

			return -1;
		}

		if (fx_trace && fx_trace->value)
		{
			Com_Printf("fx: pool full, '%s' ent %d evicted for '%s' ent %d%s\n", fx_running[i].def->name,
					fx_running[i].p.ent, def->name, p->ent, priority ? " (own)" : "");
		}

		FX_ReleaseRun(&fx_running[i]);
		fx_pool_evicted++;
	}

	r = &fx_running[i];
	memset(r, 0, sizeof(*r));
	r->inuse = true;
	r->def = def;
	r->source = source;
	r->priority = priority;
	r->serial = ++fx_run_serial;
	r->p = *p;
	r->start = fx_now;
	r->refresh = true;

	for (i = 0; i < def->eft.count; i++)
	{
		pr = &def->eft.prims[i];
		r->slot[i].head = -1;
		r->slot[i].trigger = fx_now + FX_Range(&pr->trigger);

		if (pr->type == FXP_EMITTER)
		{
			r->slot[i].end = r->slot[i].trigger + FX_Range(&pr->u.emitter.duration);
			r->slot[i].next = r->slot[i].trigger;
		}
	}

	FX_TraceLog("  effect '%s' started (slot %d, source %d) at (%.0f %.0f %.0f)\n",
			def->name, (int)(r - fx_running), source, p->origin[0], p->origin[1], p->origin[2]);

	return (int)(r - fx_running);
}

int
FX_StartNamed(const char *name, const fx_params_t *p, int source)
{
	return FX_StartEffect(FX_FindEffect(name), p, source);
}

int
CLFX_StartNamedEffect(const char *name, const vec3_t origin, const vec3_t forward)
{
	fx_params_t p;

	FX_DefaultParams(&p);
	VectorCopy(origin, p.origin);

	if (forward)
	{
		FX_AxesFromDir(forward, p.fwd, p.right, p.up);
	}

	return FX_StartNamed(name, &p, FXS_GAME);
}

static void
FX_Detach(fx_run_t *r, const char *why)
{
	/* OpenMerc test trace (SPEC-AMEND-011 gate 6): a detached effect never fires its sound */
	if (!r->detached && fx_trace && fx_trace->value && r->def)
	{
		Com_Printf("fx: detach '%s' ent %d: %s\n", r->def->name, r->p.ent, why);
	}

	r->detached = true;
}

static void
FX_RefreshAttachment(fx_run_t *r)
{
	fx_params_t *p = &r->p;
	const entity_state_t *s;
	vec3_t angles, end;
	fx_part_t *part;
	trace_t tr;
	int hit;

	switch (p->mode)
	{
		case FXA_POSITION:
			return; /* position mode never changes */

		case FXA_VIEWBOLT:
		{
			/* OpenMerc: the shooter's own effects at the view weapon's bolt (the muzzle), aimed at the point
			   under the crosshair: line emitters and beams end there (pos2) instead of at the world origin */
			vec3_t vf, vr, vu, dir;

			AngleVectors(cl.refdef.viewangles, vf, vr, vu);
			VectorMA(cl.refdef.vieworg, 1024, vf, end);
			FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
			VectorCopy(tr.endpos, p->pos2);
			p->has_pos2 = true;

			if (!FXG_ViewBoltFrame(p->boltname, p->origin, p->fwd, p->right, p->up))
			{
				VectorCopy(cl.refdef.vieworg, p->origin); /* no view model bolt: the view, as before */
			}

			VectorSubtract(p->pos2, p->origin, dir);

			if (VectorNormalize(dir) > 1)
			{
				FX_AxesFromDir(dir, p->fwd, p->right, p->up);
			}
			else
			{
				VectorCopy(vf, p->fwd);
				VectorCopy(vr, p->right);
				VectorCopy(vu, p->up);
			}

			return;
		}

		case FXA_ENTITY:
		case FXA_BOLT:
			if (!FX_EntityInFrame(p->ent))
			{
				FX_Detach(r, "entity not in frame");
				return;
			}

			s = FX_EntityCurrent(p->ent);

			if (s && (s->effects & 0x4000))
			{
				FX_Detach(r, "effects bit 0x4000");
				return;
			}

			if ((p->mode == FXA_BOLT) &&
				FXG_BoltFrame(p->ent, p->ghoul_inst, p->bolt, p->bolt == 0, p->origin, p->fwd,
					p->right, p->up, p->bolt_reversed))
			{
				break;
			}

			/* entity following (and bolts while the Ghoul system cannot
			   resolve them: the entity origin) */
			if (FX_IsLocalPlayer(p->ent))
			{
				VectorCopy(cl.refdef.vieworg, p->origin);
				VectorCopy(cl.refdef.viewangles, angles);
			}
			else
			{
				FX_EntityLerpOrigin(p->ent, p->origin);
				FX_EntityLerpAngles(p->ent, angles);
			}

			AngleVectors(angles, p->fwd, p->right, p->up);
			break;

		case FXA_PARTICLE:
			if ((p->part < 0) || (p->part >= FX_MAX_PARTICLES))
			{
				FX_Detach(r, "particle slot out of range");
				return;
			}

			part = &fx_parts[p->part];

			if ((part->kind == FXK_FREE) || (part->serial != p->part_serial))
			{
				FX_Detach(r, "particle gone");
				return;
			}

			VectorCopy(part->pos, p->origin);

			if (VectorLength(part->vel) > 0)
			{
				FX_AxesFromDir(part->vel, p->fwd, p->right, p->up);
			}

			break;
	}

	if (p->trace_pos2)
	{
		VectorMA(p->origin, 1024, p->fwd, end);
		FX_Trace(p->origin, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
		VectorCopy(tr.endpos, p->pos2);
		p->has_pos2 = true;
	}
}

static void
FX_FireSound(fx_run_t *r, int i, const fx_eft_sound_t *s)
{
	float vol = FX_Range(&s->volume), atten = FX_Range(&s->atten);

	FX_TraceLog("  sound %s vol %.2f atten %.2f at (%.1f %.1f %.1f) view (%.1f %.1f %.1f)\n", s->name, vol, atten, r->p.origin[0], r->p.origin[1], r->p.origin[2], cl.refdef.vieworg[0], cl.refdef.vieworg[1], cl.refdef.vieworg[2]);
	/* SPEC-400 type 1: positional, no entity (-1, as the original starts it; entity 0 is the world) */
	FX_PlaySfx(r->def->sfx[i], r->p.origin, vol, atten, -1, 0, 0);
}

/* Barrel preview: attached native firesmall1 only, not corpse/weapon fire.
   The entity key survives overlapping authored effect runs at the same source. */
static qboolean
FX_BarrelLightSource(const fx_run_t *r)
{
	return r->def && !Q_stricmp(r->def->name, "environ/firesmall1") &&
		(r->p.mode == FXA_ENTITY || r->p.mode == FXA_BOLT) &&
		r->p.ent > 0 && r->p.ent < 1024;
}

static qboolean
FX_BarrelLightOn(void)
{
	static cvar_t *light, *fv, *preset;
	if (!light)
	{
		light = Cvar_Get("r_om_barrellight", "0", 0);
		fv = Cvar_Get("r_om_firevol", "0", 0);
		preset = Cvar_Get("r_om_preset", "0", 0);
	}
	return light->value > 0 && fv->value > 0 &&
		((int)preset->value == 0 || (int)preset->value == 2 || (int)preset->value == 3);
}

static void
FX_FireLight(fx_run_t *r, const fx_eft_light_t *l)
{
	int red = (int)FX_Range(&l->rgb[0]);
	int green = (int)FX_Range(&l->rgb[1]);
	int blue = (int)FX_Range(&l->rgb[2]);
	float radius = OM_FxLightRadius(FX_Range(&l->radius), 0, 0.0f);
	float life = FX_Range(&l->life);

	FX_TraceLog("  light (%d %d %d) radius %.0f life %.3f\n", red, green, blue, radius, life);

	/* The stream's own light is a white puddle on the table. Keep a small
	   glow so the column stays the picture. Off, the file radius is unchanged. */
	if (r->def && r->def->name[0] &&
		(Q_strcasestr(r->def->name, "fthrow") || Q_strcasestr(r->def->name, "flamegun")))
	{
		static cvar_t *fs;

		if (!fs)
		{
			fs = Cvar_Get("r_om_flamestream", "0", 0);
		}

		if (fs->value != 0.0f)
		{
			radius = 0.0f;
		}
	}

	/* Replace only this source's authored primitive, never all key-zero lights. */
	if (FX_BarrelLightSource(r) && FX_BarrelLightOn())
		return;

	CL_SoF_AddLight(0, r->p.origin, red, green, blue, radius, OM_FxLightLifeMs(life), 0);
}

static void
FX_FireDecal(fx_run_t *r, const fx_eft_decal_t *d)
{
	vec3_t dir, start, end;
	trace_t tr;
	int hit;
	fx_impact_t im;

	switch (d->orientation)
	{
		case 1:
			VectorSet(dir, 0, 0, -1);
			break;

		case 2:
			VectorNegate(r->p.fwd, dir);
			break;

		default:
			VectorCopy(r->p.fwd, dir);
			break;
	}

	/* the trace starts 2 units back: an origin on the surface itself (a game trace end point, rounded to
	   1/8 unit on the wire) would start inside the brush and pass through it (issue #8) */
	VectorMA(r->p.origin, -2, dir, start);
	VectorMA(r->p.origin, 512, dir, end);
	FX_Trace(start, NULL, NULL, end, FXTR_SOLID, &tr, &hit);

	if (hit && tr.startsolid)
	{
		/* the effect starts inside an entity's box - the blood pool under its own corpse
		   (gore/bloodpool, issue #8): the decal goes on the world below it */
		FX_Trace(start, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
	}

	if ((tr.fraction >= 1.0f) || hit || tr.allsolid)
	{
		return; /* nothing, or an entity, was hit */
	}

	memset(&im, 0, sizeof(im));
	im.kind = 0;
	VectorCopy(tr.endpos, im.point);
	VectorCopy(tr.plane.normal, im.normal);
	im.ent = -1;
	im.material = FX_TraceMaterial(&tr);
	im.surfflags = tr.surface ? tr.surface->flags : 0;
	im.leaf = CM_PointLeafnum(im.point);

	FX_AddDecal(&im, d->name, 255, 255, 255, 250, d->start_size, d->end_size, d->accel, d->time, 0);
}

static void
FX_FireFeedback(fx_run_t *r, const fx_eft_feedback_t *f)
{
	float s = FX_Range(&f->shake), d;
	vec3_t v;

	if (s > 0.05f)
	{
		VectorSubtract(r->p.origin, cl.refdef.vieworg, v);
		d = VectorLength(v);
		fx_shake += FX_Range(&f->shake) * 200.0f * (600.0f - d) / 600.0f;

		if (fx_shake > 200)
		{
			fx_shake = 200;
		}

		fx_shake_decay = 80;
		FX_TraceLog("  shake -> %.1f\n", fx_shake);
	}

	/* force feedback (f->ff_id): no device support */
}

static void FX_SeatBody(fx_run_t *r);

static qboolean
FX_UpdateOne(fx_run_t *r)
{
	int i;
	qboolean pending = false, emitting = false, attached_live = false, alive = false;
	const fx_eft_prim_t *pr;
	fx_slot_t *s;
	float d;

	if (r->refresh)
	{
		FX_RefreshAttachment(r);
		FX_SeatBody(r);
	}

	for (i = 0; i < r->def->eft.count; i++)
	{
		pr = &r->def->eft.prims[i];
		s = &r->slot[i];

		if (pr->type == FXP_EMITTER)
		{
			if (!s->done)
			{
				if (r->detached)
				{
					s->done = true; /* detached emitters stop emitting */
				}
				else if (fx_now >= s->next)
				{
					if (s->next <= s->end)
					{
						float t = 1.0f;

						if (s->end > s->trigger)
						{
							t = 1.0f - (fx_now - s->trigger) / (s->end - s->trigger);
						}

						FX_EmitterBurst(r, i, t);
						d = FX_Range(&pr->u.emitter.delay);

						if (d < 0.01f)
						{
							s->done = true; /* exactly one burst */
						}

						s->next = fx_now + FX_Range(&pr->u.emitter.delay);
					}
					else if ((fx_now > s->end) && (s->live <= 0))
					{
						/* finished only at a step where the next burst time has been
						   reached, the end time has passed and none of its particles
						   live; while the next burst time lies ahead the emitter stays
						   active (SPEC-AMEND-005 I5.18) */
						s->done = true;
					}
				}
			}

			if (!s->done)
			{
				emitting = true;
			}

			if (s->live > 0)
			{
				alive = true;

				if (pr->u.emitter.flags & FXE_ATTACHED)
				{
					attached_live = true;
				}
			}

			continue;
		}

		if (s->done)
		{
			continue;
		}

		if (r->detached)
		{
			s->done = true; /* never fires */
			continue;
		}

		if (fx_now > s->trigger)
		{
			switch (pr->type)
			{
				case FXP_SOUND:
					FX_FireSound(r, i, &pr->u.sound);
					break;

				case FXP_LIGHT:
					FX_FireLight(r, &pr->u.light);
					break;

				case FXP_DECAL:
					FX_FireDecal(r, &pr->u.decal);
					break;

				case FXP_FEEDBACK:
					FX_FireFeedback(r, &pr->u.feedback);
					break;
			}

			s->done = true;
		}
		else
		{
			pending = true;
		}
	}

	r->refresh = pending || emitting || attached_live;

	return pending || emitting || alive;
}

/* Standing fire only. A flamethrower stream and an explosion stay the stock
   effect: those names are refused before the table. Sizes are half-extents. */
typedef struct
{
	const char *token;
	int count;
	float h0, h1, w0, w1;
	float life0, life1;
	float rise0, rise1;
	float ring;
	float light;
	int licks;                    /* of count: short tongues above the boil */
	float lh0, lh1, lw0, lw1;
} fx_flameprof_t;

static const fx_flameprof_t fx_flames[] = {
	/* Barrel mouth is ~22 across (radius ~11) and the drum ~30 tall. Heights,
	   life and rise stay the layered boil. Width and the ring are the only
	   change: a card's outer edge stays inside the lip. h/w are half-extents.
	   count includes licks. */
	{ "firesmall", 9, 4.5f, 7.5f, 5.0f, 6.6f, 0.32f, 0.55f, 2.5f, 6.0f, 5.0f, 165.0f,
		4, 10.0f, 14.5f, 3.0f, 4.6f },
	{ "firelarge", 5, 8.0f, 14.0f, 7.0f, 11.0f, 0.35f, 0.65f, 4.0f, 9.0f, 8.0f, 180.0f,
		0, 0, 0, 0, 0 },
	{ "gbfire", 6, 5.0f, 8.0f, 5.0f, 8.0f, 0.30f, 0.55f, 2.0f, 6.0f, 6.0f, 160.0f,
		2, 9.0f, 13.0f, 3.0f, 5.0f },
	{ "quickfireburst", 4, 6.0f, 11.0f, 6.0f, 10.0f, 0.25f, 0.45f, 4.0f, 10.0f, 3.5f, 150.0f,
		0, 0, 0, 0, 0 },
	{ "onfireburst", 4, 7.0f, 12.0f, 7.0f, 11.0f, 0.28f, 0.50f, 4.0f, 11.0f, 4.0f, 160.0f,
		0, 0, 0, 0, 0 },
};

static cvar_t *fx_heat;
static cvar_t *fx_bodyfire;

static qboolean
FX_HeatOn(void)
{
	if (!fx_heat)
	{
		fx_heat = Cvar_Get("r_om_fxheat", "-1", CVAR_ARCHIVE);
	}

	return fx_heat->value > 0.0f;
}

/* 0: the corpse flame stays on the edict origin, above the mesh. 1: on the body. */
static qboolean
FX_BodyFireOn(void)
{
	if (!fx_bodyfire)
	{
		fx_bodyfire = Cvar_Get("r_om_bodyfire", "1", 0);
	}

	return fx_bodyfire->value != 0.0f;
}

/* The death pose hangs below the edict origin, and the standing flame then
   lifts again, so the fire sits in the air over the corpse. A floor within
   arm's reach is the body. A fall that is still high is left alone. */
static void
FX_SeatBody(fx_run_t *r)
{
	vec3_t start, end;
	trace_t tr;
	int hit;
	float drop;

	if (!FX_BodyFireOn() || !r->def || !r->def->name[0] || !Q_strcasestr(r->def->name, "onfireburst"))
	{
		return;
	}

	VectorCopy(r->p.origin, start);
	VectorCopy(start, end);
	end[2] -= 72.0f;
	FX_Trace(start, NULL, NULL, end, FXTR_WORLD, &tr, &hit);

	if (tr.startsolid || tr.allsolid || (tr.fraction >= 1.0f))
	{
		return;
	}

	drop = start[2] - tr.endpos[2];

	if ((drop < 8.0f) || (drop > 64.0f))
	{
		return;
	}

	r->p.origin[2] = tr.endpos[2] + 12.0f;
}

static const fx_flameprof_t *
FX_FlameProf(const char *name)
{
	int i;

	if (!name || !name[0])
	{
		return NULL;
	}

	if (Q_strcasestr(name, "thrower") || Q_strcasestr(name, "explod") ||
		Q_strcasestr(name, "blast") || Q_strcasestr(name, "muzzle"))
	{
		return NULL;
	}

	for (i = 0; i < (int)(sizeof(fx_flames) / sizeof(fx_flames[0])); i++)
	{
		if (Q_strcasestr(name, fx_flames[i].token))
		{
			return &fx_flames[i];
		}
	}

	return NULL;
}

static int
FX_CountTongues(int fx)
{
	int i, n = 0;

	for (i = 0; i < FX_MAX_PARTICLES; i++)
	{
		fx_part_t *p = &fx_parts[i];

		if ((p->kind != FXK_FREE) && (p->fx == fx) && (p->prim == FX_TONGUE_PRIM))
		{
			n++;
		}
	}

	return n;
}

void
FX_ClearTongues(int fx)
{
	int i;

	if ((fx < 0) || (fx >= FX_MAX_RUNNING))
	{
		return;
	}

	for (i = 0; i < FX_MAX_PARTICLES; i++)
	{
		fx_part_t *p = &fx_parts[i];

		if ((p->kind != FXK_FREE) && (p->fx == fx) && (p->prim == FX_TONGUE_PRIM))
		{
			FX_FreeParticle(p);
		}
	}
}

/* lick: a tongue standing at the rim. Otherwise a fat lobe in the mouth.
   slot/nslots spaces them around the opening so they cannot pile into one nose. */
/* The native rollback must restore the whole existing gbfire path, including
   B3 tongues/glow, not leave the old proxy's suppression in effect. */
static qboolean
FX_GBFireNativeRun(const fx_run_t *r)
{
	static cvar_t *native;
	if (!native)
		native = Cvar_Get("r_om_gbfire_native", "0", 0);
	return native->value && r && r->def && Q_strcasestr(r->def->name, "gbfire");
}

static void
FX_SpawnTongue(fx_run_t *r, const fx_flameprof_t *pr, float agefrac, int lick, int slot, int nslots)
{
	fx_puff_t pf;
	fx_part_t *p;
	float life, age, halfh, halfw, rise, ring, ang, drift, left, lift;
	int a;

	life = FX_flrand(pr->life0, pr->life1);

	if (life < 0.2f)
	{
		life = 0.2f;
	}

	if (agefrac < 0.0f)
	{
		agefrac = 0.0f;
	}

	if (agefrac > 0.70f)
	{
		agefrac = 0.70f;
	}

	age = life * agefrac;

	if (lick)
	{
		halfh = FX_flrand(pr->lh0, pr->lh1);
		halfw = FX_flrand(pr->lw0, pr->lw1);
		ring = FX_flrand(pr->ring * 0.72f, pr->ring);
		lift = halfh * 0.45f + 1.5f;
	}
	else
	{
		halfh = FX_flrand(pr->h0, pr->h1);
		halfw = FX_flrand(pr->w0, pr->w1);
		ring = FX_flrand(pr->ring * 0.42f, pr->ring * 0.82f);
		lift = halfh * 0.40f + 1.0f;
	}

	rise = FX_flrand(pr->rise0, pr->rise1);

	if (nslots > 1)
	{
		ang = ((float)slot + 0.5f) * 6.283185f / (float)nslots + FX_flrand(-0.28f, 0.28f);
	}
	else
	{
		ang = FX_flrand(0.0f, 6.283185f);
	}

	if (lick)
	{
		ang += 0.70f; /* between the fat lobes, not on top of them */
	}

	/* The stock card is the core. These lobes have to stick out past it
	   or the fire stays one flat oval. */
	{
		static cvar_t *fv;

		if (!fv)
		{
			fv = Cvar_Get("r_om_firevol", "0", 0);
		}

		if ((fv->value != 0.0f) && !FX_GBFireNativeRun(r) && !Q_strcasestr(r->def->name, "firesmall") &&
			!Q_strcasestr(r->def->name, "firelarge"))
		{
			if (lick)
			{
				halfh *= 1.8f;
				halfw *= 1.2f;
			}
			else
			{
				halfh *= 1.4f;
				halfw *= 1.7f;
			}
		}
	}

	drift = FX_flrand(2.0f, 6.0f);

	FX_PuffInit(&pf);
	pf.sprite = 10; /* fx_sprite_names: sparkpart, the round card the flame shade cuts */
	pf.h = halfh;
	pf.w = halfw;
	pf.r = pf.g = pf.b = 255.0f;
	pf.a = 220;
	pf.life_ms = life * 1000.0f;
	pf.blend = 1;
	pf.novolume = true;
	pf.rot = FX_flrand(-0.18f, 0.18f);
	pf.avel = FX_flrand(-0.25f, 0.25f);

	/* Stacked full-white tongues clip to a white blob. The outer lobes stay
	   dark orange; the tall ones stay the bright core. Off, the old white. */
	{
		static cvar_t *fv;

		if (!fv)
		{
			fv = Cvar_Get("r_om_firevol", "0", 0);
		}

		if ((fv->value != 0.0f) && !FX_GBFireNativeRun(r))
		{
			if (lick)
			{
				pf.r = 255.0f;
				pf.g = 140.0f;
				pf.b = 16.0f;
			}
			else
			{
				pf.r = 150.0f;
				pf.g = 28.0f;
				pf.b = 4.0f;
			}
		}
	}

	p = FX_Puff(r->p.origin, &pf);

	if (!p)
	{
		return;
	}

	p->fx = (int)(r - fx_running);
	p->prim = FX_TONGUE_PRIM;
	/* World up, not the bolt frame. A barrel bolt's up is not vertical, and a
	   tongue stored in that frame climbs out sideways. */
	p->attached = false;
	/* Almost no growth. A fast stretch turned the boil into a spear. */
	p->r1 = FX_flrand(-0.6f, 1.0f);
	p->r2 = FX_flrand(-1.6f, -0.2f);
	p->pos[0] = r->p.origin[0] + cosf(ang) * ring;
	p->pos[1] = r->p.origin[1] + sinf(ang) * ring;
	p->pos[2] = r->p.origin[2] + lift + rise * age;
	p->vel[0] = cosf(ang) * drift * 0.35f;
	p->vel[1] = sinf(ang) * drift * 0.35f;
	p->vel[2] = rise;
	p->spawn = fx_now - age;
	p->die = p->spawn + life;
	left = life - age;

	if (left < 0.05f)
	{
		left = 0.05f;
	}

	a = (int)((lick ? 140.0f : 165.0f) * (left / life));

	{
		static cvar_t *fv;

		if (!fv)
		{
			fv = Cvar_Get("r_om_firevol", "0", 0);
		}

		if ((fv->value != 0.0f) && !FX_GBFireNativeRun(r))
		{
			a = (int)((lick ? 110.0f : 70.0f) * (left / life));
		}
	}

	if (a < 45)
	{
		a = 45;
	}

	p->alpha = a;
	p->arate = -(float)a / left;
}

static void
FX_FireGlow(fx_run_t *r, float radius)
{
	vec3_t org;
	float wob;
	int slot = (int)(r - fx_running);

	if (FX_BarrelLightSource(r))
	{
		static cvar_t *trace;
		qboolean on = FX_BarrelLightOn() && !r->detached;
		float pulse = 0.86f + 0.08f * sinf(fx_now * 7.0f) + 0.06f * sinf(fx_now * 11.0f);
		float rad = on ? 112.0f : 0.0f;
		int key = 0x464C8000 + r->p.ent;
		VectorCopy(r->p.origin, org);
		org[2] += 16.0f;
		if (on)
		{
			CL_SoF_AddLight(key, org, (int)(235.0f * pulse), (int)(125.0f * pulse),
				(int)(35.0f * pulse), rad, 250.0f, rad * 4.0f);
			/* A persistent refresh must not postpone itself every frame.
			   Reacquire only this exact key to release its one-shot hold. */
			CL_AllocDlight(key);
		}
		else
		{
			int i;
			/* Do not allocate a zero light on the untouched default path. */
			for (i = 0; i < MAX_DLIGHTS; i++)
				if (cl_dlights[i].key == key)
				{
					cl_dlights[i].radius = 0;
					cl_dlights[i].die = 0;
				}
		}
		if (!trace)
			trace = Cvar_Get("om_barrellighttrace", "0", 0);
		if (trace->value > 0)
			Com_Printf("OMBARRELLIGHT t %.6f ent %d key %d on %d radius %.3f rgb %d %d %d org %.3f %.3f %.3f tail 250\n",
				fx_now, r->p.ent, key, on, rad, (int)(235.0f * pulse), (int)(125.0f * pulse),
				(int)(35.0f * pulse), org[0], org[1], org[2]);
		if (on)
			return;
	}

	VectorCopy(r->p.origin, org);
	org[2] += 16.0f; /* above the lip; a bolt's own up is not world up */
	wob = 0.70f + 0.30f * sinf(fx_now * 9.0f + (float)slot * 1.7f);
	/* Key stays on this run. Key 0 would allocate a new light every step. */
	CL_SoF_AddLight(0x464C0000 + slot + 1, org, (int)(255.0f * wob), (int)(88.0f * wob),
			(int)(18.0f * wob), radius, 250.0f, 0);
}

void
FX_StandingFire(fx_run_t *r)
{
	const fx_flameprof_t *pr;
	static cvar_t *skip;
	qboolean spark_fire, volume;
	int slot, n, room, add, k;

	if (!r || !r->inuse || !r->def)
	{
		return;
	}

	slot = (int)(r - fx_running);
	pr = FX_FlameProf(r->def->name);

	if (!skip)
	{
		skip = Cvar_Get("r_om_firevol", "0", 0);
	}
	volume = skip->value && !FX_GBFireNativeRun(r);
	spark_fire = volume && (Q_strcasestr(r->def->name, "firesmall") ||
		Q_strcasestr(r->def->name, "firelarge"));
	if (spark_fire)
	{
		/* Repeated spark bursts at one source overlap. Only the oldest live
		   burst supplies the flame body; all the authored sparks still run. */
		int i;
		for (i = 0; i < FX_MAX_RUNNING; i++)
		{
			const fx_run_t *other = &fx_running[i];
			vec3_t delta;
			if (!other->inuse || other->detached || (other->def != r->def) ||
				(other->start > r->start) || ((other->start == r->start) && (i >= slot)))
				continue;
			VectorSubtract(other->p.origin, r->p.origin, delta);
			if (DotProduct(delta, delta) < 1.0f)
			{
				FX_ClearTongues(slot);
				return;
			}
		}
	}

	if (!pr || r->detached || (!FX_HeatOn() && !spark_fire))
	{
		if (pr)
		{
			FX_ClearTongues(slot);
		}

		return;
	}

	/* gbfire already has its accepted flame. Spark-only small/large sources
	   need their tongues as well as (not instead of) the authored sparks. */
	if (volume && !spark_fire)
	{
		FX_ClearTongues(slot);
	}

	n = FX_CountTongues(slot);
	room = pr->count - n;

	if ((room > 0) && (!volume || spark_fire))
	{
		int wantLick = pr->licks;
		int wantFat = pr->count - wantLick;
		int nfat = 0, nlick = 0, i;
		float lickAt = (wantLick > 0) ? (pr->lh0 - 0.25f) : 1.0e9f;

		if (wantFat < 0)
		{
			wantFat = 0;
		}

		for (i = 0; i < FX_MAX_PARTICLES; i++)
		{
			fx_part_t *p = &fx_parts[i];

			if ((p->kind == FXK_FREE) || (p->fx != slot) || (p->prim != FX_TONGUE_PRIM))
			{
				continue;
			}

			if (p->d1 >= lickAt)
			{
				nlick++;
			}
			else
			{
				nfat++;
			}
		}

		/* A new fire fills at once, already at mixed ages, lobes around the
		   mouth and tongues on the rim. Later, one of each kind is born as
		   another dies, so the boil turns over instead of stacking. */
		if (n == 0)
		{
			for (k = 0; k < wantFat; k++)
			{
				float u = ((float)k + FX_flrand(0.0f, 0.40f)) / (float)(wantFat > 0 ? wantFat : 1);

				if (u > 0.70f)
				{
					u = 0.70f;
				}

				FX_SpawnTongue(r, pr, u, 0, k, wantFat);
			}

			for (k = 0; k < wantLick; k++)
			{
				float u = ((float)k + FX_flrand(0.0f, 0.40f)) / (float)wantLick;

				if (u > 0.70f)
				{
					u = 0.70f;
				}

				FX_SpawnTongue(r, pr, u, 1, k, wantLick);
			}
		}
		else
		{
			add = 0;

			if ((nfat < wantFat) && (add < 2))
			{
				FX_SpawnTongue(r, pr, 0.0f, 0, FX_irand(0, wantFat > 1 ? wantFat - 1 : 0), wantFat);
				add++;
			}

			if ((nlick < wantLick) && (add < 2))
			{
				FX_SpawnTongue(r, pr, 0.0f, 1, FX_irand(0, wantLick - 1), wantLick);
				add++;
			}
		}
	}

	{
		static cvar_t *fv;
		float rad = pr->light;

		if (!fv)
		{
			fv = Cvar_Get("r_om_firevol", "0", 0);
		}

		/* The standing glow is 160 and turns the tongue into a white blob.
		   Any pool repaints the dark ring orange, so the fan is the only light. */
		if ((fv->value != 0.0f) && !FX_GBFireNativeRun(r))
		{
			rad = 0.0f;
		}

		FX_FireGlow(r, rad);
	}
}

void
FX_UpdateRunning(void)
{
	int i;
	fx_run_t *r;

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		r = &fx_running[i];

		if (!r->inuse)
		{
			continue;
		}

		if (!FX_UpdateOne(r))
		{
			FX_ClearTongues(i);
			r->inuse = false; /* every primitive fired or skipped, every emitter done */
		}
		else
		{
			FX_StandingFire(r);
		}
	}
}

/* ---- svc_effect (SPEC-201 s.5, SPEC-400 Effect parameters) -------------------- */

void
CLFX_ParseEffect(void)
{
	int index, flags, ext = 0, i;
	fx_params_t p;
	vec3_t dir;

	FX_DefaultParams(&p);
	index = MSG_ReadByte(&net_message);
	flags = MSG_ReadByte(&net_message);

	if (flags & 0x01)
	{
		FX_ReadPos(p.origin);
	}
	else if (flags & 0x02)
	{
		p.ent = MSG_ReadShort(&net_message);
		p.mode = FXA_ENTITY;
	}
	else if (flags & 0x04)
	{
		p.ent = MSG_ReadShort(&net_message);

		if (flags & 0x08)
		{
			p.ghoul_inst = MSG_ReadShort(&net_message);
		}

		p.bolt = MSG_ReadShort(&net_message);
		p.mode = FXA_BOLT;
		p.bolt_reversed = (flags & 0x40) != 0;
	}

	if (flags & 0x20)
	{
		p.trace_pos2 = true;
	}

	if (flags & 0x80)
	{
		ext = MSG_ReadByte(&net_message);

		if (ext & 0x01)
		{
			p.scale = MSG_ReadShort(&net_message) / 128.0f;
		}

		if (ext & 0x02)
		{
			p.count = MSG_ReadByte(&net_message);
		}

		if (ext & 0x04)
		{
			FX_ReadPos(p.pos2);
			p.has_pos2 = true;
		}

		if (ext & 0x08)
		{
			FX_ReadScaledPos(dir, 1.0f / 2048.0f);
			FX_AxesFromDir(dir, p.fwd, p.right, p.up);
		}

		if (ext & 0x10)
		{
			FX_ReadPos(p.rmin);
			p.has_rmin = true;
		}

		if (ext & 0x20)
		{
			FX_ReadPos(p.rmax);
			p.has_rmax = true;
		}

		if (ext & 0x40)
		{
			(void)MSG_ReadShort(&net_message); /* stored, unused */
		}

		if (ext & 0x80)
		{
			(void)MSG_ReadByte(&net_message); /* stored, unused */
		}
	}

	i = FX_ConfigEffect(index) ? index : 0;
	FX_TraceLog("svc_effect %d '%s' flags 0x%02x mode %d ent %d bolt %d scale %.2f count %d\n",
			index, i ? fx_cs_defs[i].name : "?", flags, p.mode, p.ent, p.bolt, p.scale, p.count);

	if (fx_trace && (fx_trace->value >= 2))
	{
		FX_TraceLog("  ext 0x%02x origin (%.1f %.1f %.1f) fwd (%.3f %.3f %.3f)%s pos2 (%.1f %.1f %.1f)\n", ext,
				p.origin[0], p.origin[1], p.origin[2], p.fwd[0], p.fwd[1], p.fwd[2], p.has_pos2 ? "" : " no",
				p.pos2[0], p.pos2[1], p.pos2[2]);
	}

	FX_ShotEvent('e', index);
	FX_StartEffect(FX_ConfigEffect(index), &p, FXS_GAME);
}

/* ---- entity effect slots (SPEC-400 Entity effect slots) ------------------------ */

/* the instance last started by entity effect slot k of entity num still runs `def`
   and is still emitting or has primitives pending (OpenMerc) */
/* an instance still emits while a primitive is still to fire or an emitter has bursts left; an emitter whose last
   burst is out only waits for its particles to die, and holding a slot for that (0.6-0.8 s for environ/firelarge2,
   one burst per 0.05 s instance) thinned fires to a puff a second */
static qboolean
FX_RunEmitting(const fx_run_t *r)
{
	int j;

	for (j = 0; j < r->def->eft.count; j++)
	{
		const fx_slot_t *s = &r->slot[j];

		if (s->done)
		{
			continue;
		}

		if ((r->def->eft.prims[j].type != FXP_EMITTER) || (s->next <= s->end))
		{
			return true;
		}
	}

	return false;
}

static qboolean
FX_SlotBusy(int num, int k, const fx_def_t *def)
{
	int run = fx_slot_run[num][k] - 1;
	const fx_run_t *r;

	if ((run < 0) || (run >= FX_MAX_RUNNING))
	{
		return false;
	}

	r = &fx_running[run];

	if (!r->inuse || (r->serial != fx_slot_serial[num][k]) || (r->def != def) || r->detached ||
		(r->p.ent != num))
	{
		return false;
	}

	return FX_RunEmitting(r);
}

/* om_fxplay ... loop (test aid, tools/fxgal): the effect started again at its point the way a level's effect slot
   starts it (FX_EntitySlots): after the effect's repeat delay, once the instance before has fired everything. A fire,
   smoke or steam of a level is a chain of short instances; one start alone is a single puff */
#define FX_PLAYLOOPS 8

static struct
{
	fx_def_t *def;
	fx_params_t p;
	int run;
	unsigned serial;
	float next;
} fx_playloop[FX_PLAYLOOPS];

static int fx_num_playloops;

static void
FX_PlayLoopStart(int i)
{
	int run = FX_StartEffect(fx_playloop[i].def, &fx_playloop[i].p, FXS_GAME);

	fx_playloop[i].run = run;
	fx_playloop[i].serial = (run >= 0) ? fx_running[run].serial : 0;
	fx_playloop[i].next = fx_now + FX_Range(&fx_playloop[i].def->eft.repeat);
}

static void
FX_PlayLoops(void)
{
	int i;

	for (i = 0; i < fx_num_playloops; i++)
	{
		const fx_run_t *r;

		if (fx_now < fx_playloop[i].next)
		{
			continue;
		}

		r = (fx_playloop[i].run >= 0) ? &fx_running[fx_playloop[i].run] : NULL;

		if (r && r->inuse && (r->serial == fx_playloop[i].serial) && (r->def == fx_playloop[i].def) &&
			FX_RunEmitting(r))
		{
			fx_playloop[i].next = fx_now + FX_Range(&fx_playloop[i].def->eft.repeat);
			continue;
		}

		FX_PlayLoopStart(i);
	}
}

static void
FX_EntitySlots(void)
{
	int i, k, n, idx, run;
	entity_state_t *s;
	const short *slots;
	fx_def_t *def;
	fx_params_t p;
	vec3_t angles;

	for (i = 0; i < cl.frame.num_entities; i++)
	{
		n = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		s = &cl_parse_entities[n];

		if ((s->effects & 0x8001) || (s->number <= 0) || (s->number >= 1024))
		{
			continue;
		}

		slots = fx_ext_ring[n].slots;

		for (k = 0; k < 4; k++)
		{
			idx = (unsigned short)slots[k * 3];

			if (!idx || (fx_now < fx_slot_next[s->number][k]))
			{
				continue;
			}

			def = FX_ConfigEffect(idx);

			/* OpenMerc deviation (docs/DEVIATIONS.md): 1.07f restarts a slot every rand(repeat
			   delay) even while the instance it started is still running, so long effects with a
			   short repeat delay (environ/onfireburst: 0.05 s, emitters live 11-13 s) pile up
			   hundreds of copies and fill the running-effect pool. A slot here starts its next
			   instance only once its previous one has stopped emitting and fired every
			   primitive (om_fxslotstack 1: the 1.07f rule). */
			if (!fx_slotstack->value && FX_SlotBusy(s->number, k, def))
			{
				fx_pool_slot_capped++;
				fx_slot_next[s->number][k] = fx_now +
					((def && def->loaded) ? FX_Range(&def->eft.repeat) : 0);
				continue;
			}

			FX_DefaultParams(&p);
			FX_EntityLerpOrigin(s->number, p.origin);
			FX_EntityLerpAngles(s->number, angles);
			AngleVectors(angles, p.fwd, p.right, p.up);
			p.ent = s->number;
			p.bolt = (unsigned short)slots[k * 3 + 1];
			p.mode = p.bolt ? FXA_BOLT : FXA_ENTITY;
			p.ghoul_inst = s->frame & 0xFFFF;

			if (slots[k * 3 + 2])
			{
				p.scale = slots[k * 3 + 2] / 16.0f;
			}

			run = FX_StartEffect(def, &p, FXS_GAME);
			fx_slot_run[s->number][k] = (short)(run + 1);
			fx_slot_serial[s->number][k] = (run >= 0) ? fx_running[run].serial : 0;
			fx_slot_next[s->number][k] = fx_now +
				((def && def->loaded) ? FX_Range(&def->eft.repeat) : 0);
		}
	}
}

/* ---- camera shake (SPEC-400 Camera shake) ----------------------------------------- */

void
CLFX_AddViewShake(float amount, float decay)
{
	fx_shake += amount;

	if (fx_shake > 200)
	{
		fx_shake = 200;
	}

	fx_shake_decay = decay;
}

void
CLFX_ApplyCameraShake(vec3_t vieworg, vec3_t viewangles)
{
	if (fx_shake <= 0.02f)
	{
		return;
	}

	viewangles[PITCH] += fx_shake * 0.04f * (float)(FX_crand() % 100 - 50) / 100.0f;
	viewangles[YAW] += fx_shake * 0.04f * (float)(FX_crand() % 100 - 50) / 100.0f;
	vieworg[0] += fx_shake * 0.01f * (float)(FX_crand() % 5 - 2);
	vieworg[1] += fx_shake * 0.01f * (float)(FX_crand() % 5 - 2);
	fx_shake -= fx_shake_decay * cls.rframetime;
}

/* Server-fitted shop marker. Submit directly so a new wave leaves no
   particles behind, even at very low or very high render rates. */
static void
FX_SubmitShopRing(void)
{
	enum { SEGMENTS = 64 };
	static sof_alphaquad_t rim[SEGMENTS]; /* scene retains pointers until draw */
	sof_alphaquad_t q;
	vec3_t across, along;
	const char *s = CL_SoF_ConfigString(3550);
	float radius;

	if (!s || strncmp(s, "shop ", 5))
		return;
	memset(&q, 0, sizeof(q));
	if (sscanf(s + 5, "%f %f %f %f %f %f %f", &q.origin[0], &q.origin[1], &q.origin[2],
	           &q.normal[0], &q.normal[1], &q.normal[2], &radius) != 7 ||
	    !(radius >= 16 && radius <= 80) || !(q.normal[2] >= 0.7f) ||
	    !(VectorLength(q.normal) <= 1.01f) || !(VectorLength(q.origin) < 65536))
		return;
	VectorNormalize(q.normal);
	VectorMA(q.origin, 0.25f, q.normal, q.origin);
	VectorSet(across, q.normal[2], 0, -q.normal[0]);
	VectorNormalize(across);
	CrossProduct(q.normal, across, along);
	q.v0c[0] = q.v0c[1] = radius * 0.145f;
	q.f18 = 1;
	q.flags = AQ_BILLBOARD | AQ_ORIENTED | AQ_ADDITIVE | AQ_NOVOLUME;
	q.texname = FX_SpriteName(35);
	q.color[0] = 40;
	q.color[1] = 255;
	q.color[2] = 135;
	q.color[3] = (byte)(150 + 104 * cosf(cl.time * 0.0062831853f));
	q.leaf = q.fogcache = -1;
	for (int i = 0; i < SEGMENTS; i++)
	{
		float a = i * (6.2831853f / SEGMENTS);
		rim[i] = q;
		VectorMA(q.origin, radius * cosf(a), across, rim[i].origin);
		VectorMA(rim[i].origin, radius * sinf(a), along, rim[i].origin);
		if (!FX_SceneAddQuad(&rim[i]))
			return;
	}
	if (fx_trace && fx_trace->value)
		FX_TraceLog("SHOP_RING t %d z %.2f radius %.0f alpha %d rim %d\n", cl.time, q.origin[2], radius, q.color[3], SEGMENTS);
}

/* Two depth-tested chevrons on the flat landing behind the NYC red flag.
 * Only the approach is marked, never individual targets. No persistent FX. */
static void
FX_SubmitIntercept(void)
{
	static sof_alphaquad_t marks[26];
	const char *s = CL_SoF_ConfigString(3554);
	int side;
	if (!s || sscanf(s, "radio 1 %d", &side) != 1 || (side != -1 && side != 1))
		return;
	sof_alphaquad_t q = {0};
	VectorSet(q.normal, 0, 0, 1);
	q.v0c[0] = q.v0c[1] = 4;
	q.f18 = 1;
	q.flags = AQ_BILLBOARD | AQ_ORIENTED | AQ_ADDITIVE | AQ_NOVOLUME;
	q.texname = FX_SpriteName(35);
	q.color[0] = 255;
	q.color[1] = 170;
	q.color[2] = 44;
	q.leaf = q.fogcache = -1;
	for (int i = 0; i < 26; ++i)
	{
		int x = (i % 13) - 6;
		float y = (i / 13) * 14 - 2 * abs(x);
		q.color[3] = i < 13 ? 130 : 200;
		VectorSet(q.origin, 128 + 1.6f * x + side * 0.6f * y,
		          2010 + 0.8f * y - side * 1.2f * x, 132.3f);
		marks[i] = q;
		if (!FX_SceneAddQuad(&marks[i])) return;
	}
}

/* ---- view weapon (SPEC-400 View weapon) --------------------------------------------- */

static float fx_zoom_last = -1.0e9f; /* client game-time estimate of the last zoom sound */
static int fx_viewjet_shot = -1, fx_viewjet_first, fx_viewjet_gun;
static char fx_viewjet_bolt[32];
static qboolean fx_viewjet_drawn;
static sof_alphaquad_t fx_viewjet_quad;

static qboolean
FX_ViewJetBurst(const char *name)
{
	static const char prefix[] = "weapons/playermz/fthrow";
	const char *tail;

	if (Q_strncasecmp(name, prefix, sizeof(prefix) - 1))
	{
		return false;
	}

	tail = name + sizeof(prefix) - 1;
	/* rand and idle are pilot light notes, not firing. */
	return !Q_stricmp(tail, "main") || ((tail[0] >= '1') && (tail[0] <= '3') && !tail[1]);
}

qboolean
FX_ViewJetReplaces(const fx_run_t *r)
{
	return fx_viewjet_drawn && r && r->inuse && r->def && (r->p.mode == FXA_VIEWBOLT) &&
		FX_ViewJetBurst(r->def->name);
}

static void
FX_SubmitViewJet(void)
{
	const sofps_t *ps = CL_SoF_CurrentPS();
	int age = cl.time - fx_viewjet_shot, hit;
	vec3_t muzzle, fwd, right, up, end, axis;
	trace_t tr;
	float reach, span, opacity, growth;

	fx_viewjet_drawn = false;
	if ((fx_viewjet_shot < 0) || (age < 0) || (age >= 350) || !ps || (ps->gun_id != fx_viewjet_gun) ||
		ps->remote_type || (cl.frame.playerstate.pmove.pm_type == PM_DEAD) || (cl.frame.playerstate.stats[1] <= 0) ||
		!cl_gun->value || !fx_viewflame->value ||
		!FXG_ViewBoltFrame(fx_viewjet_bolt, muzzle, fwd, right, up))
	{
		return;
	}

	FX_Trace(cl.refdef.vieworg, NULL, NULL, muzzle, FXTR_WORLD, &tr, &hit);
	if (tr.startsolid || (tr.fraction < 1.0f))
	{
		return; /* the depth-hacked gun can put its bolt through a wall */
	}

	reach = Cvar_VariableValue("deathmatch") ? 325.0f : 280.0f;
	AngleVectors(cl.refdef.viewangles, fwd, NULL, NULL);
	VectorMA(cl.refdef.vieworg, reach, fwd, end);
	FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
	VectorSubtract(tr.endpos, muzzle, axis);
	span = VectorNormalize(axis);
	if ((span < 3.0f) || (DotProduct(axis, fwd) < 0.1f))
	{
		return;
	}

	VectorMA(muzzle, span, axis, end);
	FX_Trace(muzzle, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
	if (tr.startsolid || (span * tr.fraction < 3.0f))
	{
		return;
	}

	/* Adjacent fire notes from the view animation arrive 200 ms apart.
	   Cross that gap, then cool one way when no next note arrives. */
	opacity = Q_clamp((350.0f - age) / 140.0f, 0.0f, 1.0f);
	growth = Q_clamp((cl.time - fx_viewjet_first + 12.0f) / 85.0f, 0.0f, 1.0f);
	memset(&fx_viewjet_quad, 0, sizeof(fx_viewjet_quad));
	VectorCopy(muzzle, fx_viewjet_quad.origin);
	span *= tr.fraction * growth;
	VectorMA(muzzle, span, axis, fx_viewjet_quad.v0c);
	fx_viewjet_quad.flags = SOF_AQ_BEAM;
	fx_viewjet_quad.leaf = -1; /* the axis spans leaves; draw against scene depth */
	fx_viewjet_quad.f18 = 8.0f; /* soft folds fit here; the muzzle core stays narrow */
	fx_viewjet_quad.color[3] = (byte)(255.0f * opacity);
	fx_viewjet_quad.engine[0] = OM_FXHEAT_MAGIC;
	fx_viewjet_quad.engine[3] = 10; /* view-jet beam tag (DrawAlphaQuad in gl3_fx.c) */
	fx_viewjet_drawn = FX_SceneAddQuad(&fx_viewjet_quad);

	if (fx_trace && (fx_trace->value >= 3) && fx_viewjet_drawn)
	{
		FX_TraceLog("OMVIEWJET t %d age %d alpha %d start %.1f %.1f %.1f end %.1f %.1f %.1f span %.1f\n",
			cl.time, age, fx_viewjet_quad.color[3], muzzle[0], muzzle[1], muzzle[2],
			fx_viewjet_quad.v0c[0], fx_viewjet_quad.v0c[1], fx_viewjet_quad.v0c[2], span);
	}
}

void
CLFX_ViewWeaponNote(const char *note, qboolean shown, float fov)
{
	char name[MAX_QPATH], bolt[MAX_QPATH];
	fx_params_t p;

	if (!note || !shown || (fov != 95.0f))
	{
		return;
	}

	name[0] = 0;
	Q_strlcpy(bolt, "flash", sizeof(bolt));

	if (sscanf(note, "%63s %63s", name, bolt) < 1)
	{
		return;
	}

	if (strstr(name, "exhaust"))
	{
		Q_strlcpy(bolt, "exhause_l", sizeof(bolt));
	}

	if (FX_ViewJetBurst(name) && Cvar_VariableValue("r_om_viewflame"))
	{
		const sofps_t *ps = CL_SoF_CurrentPS();

		if (ps && ps->gun_id)
		{
			if ((fx_viewjet_shot < 0) || (cl.time < fx_viewjet_shot) || (cl.time - fx_viewjet_shot >= 350) ||
				(ps->gun_id != fx_viewjet_gun))
			{
				fx_viewjet_first = cl.time;
			}
			fx_viewjet_shot = cl.time;
			fx_viewjet_gun = ps->gun_id;
			Q_strlcpy(fx_viewjet_bolt, bolt, sizeof(fx_viewjet_bolt));
		}
	}

	/* attached to the bolt of the view model (OpenMerc: FXA_VIEWBOLT; it used to follow the eye, and line
	   effects without an end point ran to the world origin - the owner's "broken" MPG) */
	FX_DefaultParams(&p);
	p.mode = FXA_VIEWBOLT;
	p.ent = cl.playernum + 1;
	Q_strlcpy(p.boltname, bolt, sizeof(p.boltname));
	/* OpenMerc test trace (SPEC-AMEND-011 gates 3 and 6): the own entity must be in the frame, bit 0x4000 clear */
	if (fx_trace && fx_trace->value)
	{
		const entity_state_t *s = FX_EntityCurrent(p.ent);

		Com_Printf("fx: view note '%s' bolt '%s' own ent %d in frame %d effects 0x%x (server frame %d)\n", name, bolt, p.ent,
				FX_EntityInFrame(p.ent), s ? (unsigned)s->effects : 0u, cl.frame.serverframe);
	}

	FX_StartNamed(name, &p, FXS_GAME);
}

void
CLFX_PredictedFire(int code)
{
	trace_t tr;
	int hit, mat, snd = -1;
	vec3_t end;
	float chance = 0, lo = 0, hi = 0;
	fx_params_t p;

	if (fx_noflash && fx_noflash->value)
	{
		return;
	}

	if ((code < 0) || (code > 10))
	{
		return; /* alternate codes (weapon id + 11) do nothing */
	}

	if ((code == 5) && (CL_SoF_GameFov() != 95.0f))
	{
		FX_DefaultParams(&p);
		p.mode = FXA_ENTITY;
		p.ent = cl.playernum + 1;
		FX_StartNamed("weapons/playermz/sniper_alt", &p, FXS_GAME);
	}

	VectorCopy(cl.refdef.vieworg, end);
	end[2] -= 256;
	FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);

	if (tr.fraction >= 1.0f)
	{
		return;
	}

	mat = FX_TraceMaterial(&tr);

	if (mat >= FX_NUM_MATERIALS)
	{
		return;
	}

	switch (code)
	{
		case 1: case 2: case 3: case 4:
			chance = 0.5f; lo = 0.4f; hi = 0.6f;
			break;
		case 5: case 8:
			chance = 1.0f; lo = 0.4f; hi = 0.7f;
			break;
		case 7:
			chance = 0.75f; lo = 0.4f; hi = 0.8f;
			break;
		default:
			return;
	}

	if (FX_flrand(0, 1) >= chance)
	{
		return;
	}

	if ((fx_materials[mat].impact == 37) || (fx_materials[mat].impact == 39))
	{
		if ((code == 5) || (code == 8))
		{
			snd = FX_irand(111, 113);
		}
		else if (code == 7)
		{
			snd = FX_irand(108, 110);
		}
		else
		{
			snd = FX_irand(97, 98);
		}
	}
	else if (fx_materials[mat].impact == 44)
	{
		if ((code == 5) || (code == 8))
		{
			snd = FX_irand(111, 113);
		}
		else if (code == 7)
		{
			snd = FX_irand(108, 110);
		}
		else
		{
			snd = FX_irand(94, 96);
		}
	}

	if (snd >= 0)
	{
		FX_PlaySound(snd, tr.endpos, 1.0f, 2.0f, -1, 0, FX_flrand(lo, hi));
	}
}

void
CLFX_ZoomChanged(void)
{
	/* SPEC-AMEND-009 D1: on the client game-time estimate, more than 0.18 s since
	   the last play, or that clock moved back by more than 1 s (new level, load) */
	float now = CL_Ghoul_GameClock();

	if (!((now - fx_zoom_last > 0.18f) || (fx_zoom_last - now > 1.0f)))
	{
		return;
	}

	fx_zoom_last = now;
	/* local sound: listener entity, channel 0, volume 0.6, attenuation 1 */
	S_StartSound(NULL, cl.playernum + 1, 0, S_RegisterSound("Weapons/Sniper/Zoom.wav"),
			0.6f, 1.0f, 0);
}

/* ---- entity drawing helpers (SPEC-400 Entity effects bits) ------------------------- */

void
CLFX_EntityAngles(const entity_state_t *s, const vec3_t net_angles, vec3_t out)
{
	const short *v = CLFX_StateSlots(s);
	int i;

	VectorCopy(net_angles, out);

	if (!v || !(s->effects & 0x0001) || v[4])
	{
		return; /* instance-rotating branch (v4 != 0) needs Ghoul instances */
	}

	for (i = 0; i < 3; i++)
	{
		out[i] = anglemod(net_angles[i] + v[1 + i] * (float)cl.time / 512.0f);
	}
}

qboolean
CLFX_EntityTint(const entity_state_t *s, float tint[4])
{
	const short *v = CLFX_StateSlots(s);
	float t = cl.time * 0.001f, sn;
	int start, d;

	tint[0] = tint[1] = tint[2] = tint[3] = 1;

	if (s->effects & 0x0800)
	{
		sn = sinf(5 * t);
		tint[0] = 0.6f - 0.3f * sn;
		tint[1] = 0.8f - 0.3f * sn;
		tint[2] = 1;
		tint[3] = 0.6f + 0.2f * sn;
		return true;
	}

	if ((s->effects & 0x8000) && v)
	{
		start = (unsigned short)v[0] + 65536 * (unsigned short)v[1];
		d = v[2];

		if (d > 0)
		{
			tint[3] = (cl.time < start + d) ? 1.0f - (float)(cl.time - start) / d : 0.0f;
		}
		else if (d < 0)
		{
			tint[3] = (cl.time < start - d) ? (float)(cl.time - start) / -d : 1.0f;
		}

		if (tint[3] < 0)
		{
			tint[3] = 0;
		}

		if (tint[3] > 1)
		{
			tint[3] = 1;
		}

		return true;
	}

	return false;
}

/* ---- editor (SPEC-400 Editor) ------------------------------------------------------- */

static void
FX_Load_f(void)
{
	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: fx_load <EffectFileName>\n");
		return;
	}

	fx_editloaded = FX_LoadDef(&fx_editdef, Cmd_Argv(1));

	if (fx_editloaded)
	{
		Com_Printf("loaded effects/%s.eft (%d primitives)\n", Cmd_Argv(1), fx_editdef.eft.count);
	}
}

/* OpenMerc test aid: om_fxplay <effect> [distance] [up] [air|floor|wall] [loop] starts effects/<effect>.eft:
   - air (default): at distance units (default 150) in front of the eye, raised by up, facing the eye;
   - floor: on the ground distance units ahead (along the floor, stopped short of a wall), raised by up, facing the eye
     level - a fire or a smoke column standing where a level would put it;
   - wall: where the view meets the world, up units off the surface, facing out of it - an impact, sparks, a scorch;
   - loop: started again and again at that point as a level's effect slot does (FX_PlayLoops), until om_fxclear or a
     new map - the fires, smoke and steam of the levels, which one start shows as a single puff.
   Repeatable effects for the renderer's tests and the effect gallery (tools/fxgal) without firing a weapon */
static void
FX_Play_f(void)
{
	vec3_t f, r, u, o, back, end;
	trace_t tr;
	const char *place = (Cmd_Argc() > 4) ? Cmd_Argv(4) : "air";
	float dist = (Cmd_Argc() > 2) ? (float)atof(Cmd_Argv(2)) : 150.0f;
	float up = (Cmd_Argc() > 3) ? (float)atof(Cmd_Argv(3)) : 0.0f;
	int hit;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: om_fxplay <effect> [distance] [up] [air|floor|wall] [loop]\n");
		return;
	}

	/* an effect the level does not use was never registered by the precache: its sprites, models and sounds are
	   loaded here (loaded on demand by name, it played with no picture) */
	{
		fx_def_t *d = FX_FindEffect(Cmd_Argv(1));

		if (d && d->loaded)
		{
			FX_RegisterDef(d);
		}
	}

	AngleVectors(cl.refdef.viewangles, f, r, u);

	if (!Q_stricmp(place, "wall"))
	{
		VectorMA(cl.refdef.vieworg, 4096, f, end);
		FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);

		if (tr.fraction >= 1.0f)
		{
			Com_Printf("om_fxplay: no wall in view\n");
			return;
		}

		VectorMA(tr.endpos, up, tr.plane.normal, o);
		VectorCopy(tr.plane.normal, back);
	}
	else if (!Q_stricmp(place, "floor"))
	{
		/* along the ground: the view's heading without its pitch */
		f[2] = 0;

		if (VectorNormalize(f) < 0.001f)
		{
			Com_Printf("om_fxplay: looking straight up or down, no heading for floor\n");
			return;
		}

		VectorMA(cl.refdef.vieworg, dist, f, end);
		FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);
		VectorMA(tr.endpos, (tr.fraction < 1.0f) ? -16.0f : 0.0f, f, o); /* short of a wall */
		VectorCopy(o, end);
		end[2] -= 2048;
		FX_Trace(o, NULL, NULL, end, FXTR_WORLD, &tr, &hit);

		if (tr.fraction >= 1.0f)
		{
			Com_Printf("om_fxplay: no floor below the point\n");
			return;
		}

		VectorCopy(tr.endpos, o);
		o[2] += up;
		VectorScale(f, -1, back);
	}
	else
	{
		VectorMA(cl.refdef.vieworg, dist, f, o);
		o[2] += up;
		VectorScale(f, -1, back);
	}

	if ((Cmd_Argc() > 5) && !Q_stricmp(Cmd_Argv(5), "loop"))
	{
		fx_def_t *d = FX_FindEffect(Cmd_Argv(1));
		int i = fx_num_playloops;

		if (!d || !d->loaded || (d->eft.count <= 0))
		{
			Com_Printf("om_fxplay: %s did not start\n", Cmd_Argv(1));
			return;
		}

		if (i == FX_PLAYLOOPS)
		{
			Com_Printf("om_fxplay: %d loops already (om_fxclear ends them)\n", FX_PLAYLOOPS);
			return;
		}

		fx_num_playloops++;
		fx_playloop[i].def = d;
		FX_DefaultParams(&fx_playloop[i].p);
		VectorCopy(o, fx_playloop[i].p.origin);
		FX_AxesFromDir(back, fx_playloop[i].p.fwd, fx_playloop[i].p.right, fx_playloop[i].p.up);
		FX_PlayLoopStart(i);
	}
	else if (CLFX_StartNamedEffect(Cmd_Argv(1), o, back) < 0)
	{
		Com_Printf("om_fxplay: %s did not start\n", Cmd_Argv(1));
	}
	else if (fx_trace && fx_trace->value)
	{
		Com_Printf("om_fxplay: %s at %.0f %.0f %.0f facing %.2f %.2f %.2f\n", Cmd_Argv(1), o[0], o[1], o[2], back[0],
				back[1], back[2]);
	}
}

/* om_fxclear: every running effect, particle, piece of debris and mark gone, as at a map change (the level's own
   effects start again from their entities) - the effect gallery's clean slate between two effects */
static void
FX_Clear_f(void)
{
	CLFX_ClearState();
}

/* om_decal <sprite> [size] [alpha] [r g b]: a mark of textures/sprites/<sprite> where the view meets the world
   (test aid: repeatable blood, holes and scorches without shooting) */
static void
FX_Decal_f(void)
{
	vec3_t f, end;
	trace_t tr;
	fx_impact_t im;
	char path[MAX_QPATH];
	int hit;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: om_decal <sprite> [size] [alpha] [r g b]\n");
		return;
	}

	AngleVectors(cl.refdef.viewangles, f, NULL, NULL);
	VectorMA(cl.refdef.vieworg, 2048, f, end);
	FX_Trace(cl.refdef.vieworg, NULL, NULL, end, FXTR_WORLD, &tr, &hit);

	if (tr.fraction >= 1.0f)
	{
		Com_Printf("om_decal: no wall in view\n");
		return;
	}

	memset(&im, 0, sizeof(im));
	im.kind = 0;
	VectorCopy(tr.endpos, im.point);
	VectorCopy(tr.plane.normal, im.normal);
	im.ent = -1;
	im.material = -1;
	im.surfflags = tr.surface ? tr.surface->flags : 0;
	im.leaf = CM_PointLeafnum(im.point);
	im.hole = -1;
	Com_sprintf(path, sizeof(path), "textures/sprites/%s", Cmd_Argv(1));
	FX_AddDecal(&im, path, (Cmd_Argc() > 6) ? atoi(Cmd_Argv(4)) : 255, (Cmd_Argc() > 6) ? atoi(Cmd_Argv(5)) : 255,
		(Cmd_Argc() > 6) ? atoi(Cmd_Argv(6)) : 255, (Cmd_Argc() > 3) ? (float)atof(Cmd_Argv(3)) : 250.0f,
		(Cmd_Argc() > 2) ? (float)atof(Cmd_Argv(2)) : 16.0f, -1, 0, 0, 0);
}

static void
FX_Save_f(void)
{
	char path[MAX_OSPATH];
	static unsigned char buf[16384];
	int n;
	FILE *f;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: fx_save <EffectFileName>\n");
		return;
	}

	if (!fx_editloaded)
	{
		Com_Printf("fx_save: no effect is being edited\n");
		return;
	}

	n = FX_WriteEft(&fx_editdef.eft, buf, sizeof(buf));

	if (n < 0)
	{
		Com_Printf("fx_save: effect too large\n");
		return;
	}

	Com_sprintf(path, sizeof(path), "%s/base/effects/%s.eft", fx_editdir->string, Cmd_Argv(1));
	FS_CreatePath(path);
	f = Q_fopen(path, "wb");

	if (!f || (fwrite(buf, 1, n, f) != (size_t)n))
	{
		Com_Printf("fx_save: could not write %s\n", path);

		if (f)
		{
			fclose(f);
		}

		return;
	}

	fclose(f);
	Com_Printf("wrote %s (%d bytes)\n", path, n);
}

static void
FX_EditorStep(void)
{
	fx_params_t p;

	if (!fx_edit->value || !fx_editloaded)
	{
		return;
	}

	FX_DefaultParams(&p);
	VectorSet(p.origin, 0, 0, 32);

	if (fx_run->value)
	{
		Cvar_Set("fx_run", "0");
		FX_StartEffect(&fx_editdef, &p, FXS_EDITOR);
		fx_editnext = fx_now + FX_Range(&fx_editdef.eft.repeat);
	}
	else if ((fx_editdef.eft.repeat_mode == 1) && (fx_editnext > 0) && (fx_now >= fx_editnext))
	{
		FX_StartEffect(&fx_editdef, &p, FXS_EDITOR);
		fx_editnext = fx_now + FX_Range(&fx_editdef.eft.repeat);
	}

	if ((int)fx_editsegment->value < 0 || (int)fx_editsegment->value > 4)
	{
		Cvar_SetValue("fx_editsegment", (float)(((int)fx_editsegment->value % 5 + 5) % 5));
	}
}

/* ---- life cycle ------------------------------------------------------------------------ */

/* OpenMerc: running-effect pool statistics since the level start */
static void
FX_Pool_f(void)
{
	int i, running = 0, own = 0;

	for (i = 0; i < FX_MAX_RUNNING; i++)
	{
		running += fx_running[i].inuse;
		own += fx_running[i].inuse && fx_running[i].priority;
	}

	Com_Printf("fxpool: running %d/%d (own %d); since level start: dropped world %d, dropped own %d, "
			"evicted %d, slot restarts skipped %d\n", running, FX_MAX_RUNNING, own, fx_pool_drop_world,
			fx_pool_drop_own, fx_pool_evicted, fx_pool_slot_capped);
}

void
CLFX_Init(void)
{
	if (fx_inited)
	{
		return;
	}

	fx_inited = true;

	fx_sim_time = Cvar_Get("fx_sim_time", "60", 0);
	cl_max_quads = Cvar_Get("cl_max_quads", "1024", CVAR_ARCHIVE); /* OpenMerc: 256 */
	/* OpenMerc: how long severed limbs stay (the game reads it; registered here so the video menu shows it before a
	   map is loaded) */
	Cvar_Get("g_limbtime", "120", CVAR_ARCHIVE);
	cl_max_debris = Cvar_Get("cl_max_debris", "128", CVAR_ARCHIVE);
	fx_maxdebrisonscreen = Cvar_Get("fx_maxdebrisonscreen", "64", 0); /* OpenMerc: 16 in 1999 */
	cl_freezequads = Cvar_Get("cl_freezequads", "0", 0);
	freezeworld = Cvar_Get("freezeworld", "0", 0);
	fx_noflash = Cvar_Get("fx_noflash", "0", 0);
	fx_edit = Cvar_Get("fx_edit", "0", 0);
	fx_editsegment = Cvar_Get("fx_editsegment", "0", 0);
	fx_editdir = Cvar_Get("fx_editdir", "p:", CVAR_ARCHIVE);
	fx_run = Cvar_Get("fx_run", "0", 0);
	fx_partadd = Cvar_Get("fx_partadd", "0", 0);
	fx_partsub = Cvar_Get("fx_partsub", "0", 0);
	fx_partadjust = Cvar_Get("fx_partadjust", "0", 0);
	fx_graphic = Cvar_Get("fx_graphic", "0", 0);
	fx_sound = Cvar_Get("fx_sound", "null", 0);
	fx_collide = Cvar_Get("fx_collide", "0", 0);
	fx_trail = Cvar_Get("fx_trail", "0", 0);
	sc_framerate = Cvar_Get("sc_framerate", "30", 0);
	/* OpenMerc additions (not in 1.07f): verification log, interim drawing */
	fx_trace = Cvar_Get("om_fxtrace", "0", 0);
	fx_interim = Cvar_Get("om_fxinterim", "1", 0);
	fx_enable = Cvar_Get("om_fx", "1", 0);
	fx_viewflame = Cvar_Get("r_om_viewflame", "0", CVAR_ARCHIVE);
	fx_slotstack = Cvar_Get("om_fxslotstack", "0", 0);
	FX_ShotInit();

	Cmd_AddCommand("fx_save", FX_Save_f);
	Cmd_AddCommand("fx_load", FX_Load_f);
	Cmd_AddCommand("om_fxselftest", FX_SelfTest_f); /* OpenMerc test vectors */
	Cmd_AddCommand("om_fxhit", FX_Hit_f); /* the same TE 6 hit, placed in front of the view */
	Cmd_AddCommand("om_fxpool", FX_Pool_f);
	Cmd_AddCommand("om_fxmeatdemo", FX_MeatDemo_f);
	Cmd_AddCommand("om_fxplay", FX_Play_f);
	Cmd_AddCommand("om_decal", FX_Decal_f);
	Cmd_AddCommand("om_fxclear", FX_Clear_f);
}

qboolean
CLFX_Wanted(void)
{
	CLFX_Init();
	return fx_enable->value != 0;
}

void
CLFX_Shutdown(void)
{
	if (!fx_inited)
	{
		return;
	}

	Cmd_RemoveCommand("fx_save");
	Cmd_RemoveCommand("fx_load");
	Cmd_RemoveCommand("om_fxselftest");
	Cmd_RemoveCommand("om_fxhit");
	Cmd_RemoveCommand("om_fxpool");
	Cmd_RemoveCommand("om_fxmeatdemo");
	Cmd_RemoveCommand("om_fxplay");
	Cmd_RemoveCommand("om_decal");
	Cmd_RemoveCommand("om_fxclear");
	fx_inited = false;
}

void
CLFX_ClearState(void)
{
	fx_viewjet_shot = -1;
	fx_viewjet_drawn = false;
	CLFX_Init();
	FX_ClearRunning();
	FX_ClearParticles();
	CLFX_MineLaserReset();
	FX_ClearDecals();
	FX_ClearDebris();
	FX_ClearTempState();
	memset(fx_slot_next, 0, sizeof(fx_slot_next));
	memset(fx_slot_run, 0, sizeof(fx_slot_run));
	memset(fx_slot_serial, 0, sizeof(fx_slot_serial));
	fx_num_playloops = 0;
	fx_pool_drop_world = fx_pool_drop_own = fx_pool_evicted = fx_pool_slot_capped = 0;
	fx_shake = 0;
	fx_shake_decay = 0;
	fx_now = cl.time * 0.001f;
	FX_AutoTracer_Clear();
}

void
CLFX_Precache(void)
{
	int i;
	const char *name;

	CLFX_Init();

	/* the precache clears every definition and every running effect first */
	memset(fx_cs_defs, 0, sizeof(fx_cs_defs));
	memset(fx_named, 0, sizeof(fx_named));
	fx_num_named = 0;
	CLFX_ClearState();
	FX_ClearSoundList();

	for (i = 1; i < FX_MAX_DEFS; i++)
	{
		name = CL_SoF_ConfigString(FX_CS_EFFECTS + i);

		if (name && name[0])
		{
			FX_LoadDef(&fx_cs_defs[i], name);
		}
	}

	FX_RegisterSprites();
	FX_PreloadDebris();
}

/* ---- per rendered frame (SPEC-400 Timebase) ----------------------------------------------- */

static void
FX_Step(float dt)
{
	FX_UpdateRunning();

	if (!FX_Frozen())
	{
		FX_RunDecals(dt);
		FX_RunDebris(dt);
		FX_RunParticles(dt);
	}
}

/* at most 0.2 s of catch-up per frame; every step integrates a full step,
   the clock is clamped to the client time (SPEC-400 Timebase item 2) */
float fx_clock_dt;

int
FX_AdvanceClock(float *now, float ctime, float dt, void (*step)(float))
{
	int steps = 0;

	if (*now < ctime - 0.2f)
	{
		*now = ctime - 0.2f;
	}

	/* 0.1 ms tolerance: in single precision k * dt sums fall just short of the
	   client time (10 + 3/60 < 10.05f) and would run one step too many */
	while (*now < ctime - 0.0001f)
	{
		float keep = ctime - *now;

		/* The step below is still a full dt (1.07f). fx_clock_dt is only the
		   slice the clock will keep, for cards that asked to follow fx time. */
		if (keep > dt)
		{
			keep = dt;
		}

		fx_clock_dt = keep;

		if (step)
		{
			step(dt);
		}

		*now += dt;
		steps++;

		if (*now > ctime)
		{
			*now = ctime;
		}
	}

	return steps;
}

static int fx_stats_time, fx_stat_frames, fx_stat_steps;

void
CLFX_Frame(void)
{
	float ctime, dt, rate;
	int steps = 0;

	CLFX_Init();

	if (cls.state != ca_active)
	{
		return;
	}

	ctime = cl.time * 0.001f;
	rate = fx_sim_time->value;

	if (rate < 1)
	{
		rate = 1;
	}

	dt = 1.0f / rate;

	/* smoothed frame rate for the effect detail factor (SPEC-310 s.12 item 10) */
	if (cls.rframetime > 0)
	{
		float f = 1.0f / cls.rframetime;

		if (f < 5)
		{
			f = 5;
		}

		fx_framerate = 0.9f * fx_framerate + 0.1f * f;
	}

	(void)fx_last_realtime;

	/* the clock went backwards by a lot (new level): restart it */
	if (fx_now > ctime + 1.0f)
	{
		fx_now = ctime;
	}

	CLFX_ApplyCameraShake(cl.refdef.vieworg, cl.refdef.viewangles);

	if (!FX_Frozen())
	{
		FX_FreeDeadParticles();
	}

	FX_EntitySlots();
	FX_PlayLoops();
	FX_EditorStep();

	/* the original's order (SPEC-AMEND-005 I5.2): submission, the effects steps, then the
	   renderer reads the referenced records (RenderFrame from the view code) */
	FX_BeginScene();
	FX_SubmitDecals(NULL, 0, 0);
	FX_SubmitDebris();
	FX_SubmitViewJet();
	FX_SubmitParticles();
	FX_SubmitChains();
	FX_SubmitShopRing();
	FX_SubmitIntercept();
	CL_SoF_HoldNewLights(true);

	steps = FX_AdvanceClock(&fx_now, ctime, dt, FX_Step);
	fx_stat_steps += steps;
	fx_stat_frames++;

	CL_SoF_HoldNewLights(false);
	FX_RefreshScene();
	FX_InterimDraw();
	FX_ShotFrame();

	/* om_fxtrace 2: once a second what lives and what is handed to the renderer */
	if (fx_trace && (fx_trace->value >= 2) && (cls.realtime - fx_stats_time >= 1000))
	{
		int i, kinds[5] = {0, 0, 0, 0, 0}, emitted = 0, running = 0;
		sof_alphaquad_t **ql;
		sof_quadchain_t **cl_;

		fx_stats_time = cls.realtime;

		for (i = 0; i < FX_MAX_PARTICLES; i++)
		{
			kinds[fx_parts[i].kind]++;
			emitted += (fx_parts[i].kind != FXK_FREE) && (fx_parts[i].fx >= 0);
		}

		for (i = 0; i < FX_MAX_RUNNING; i++)
		{
			running += fx_running[i].inuse;
		}

		FX_TraceLog("FXSTATS t %.2f particles %d (billboard %d, line %d, ghoul %d, timer %d; from emitters %d), "
				"running effects %d, scene quads %d, chains %d; last second: chains %d with %d quads, emitter "
				"particles freed by age %d, by alpha < 2 %d, without image %d; frames %d, effects steps %d\n", fx_now,
				FX_MAX_PARTICLES - kinds[FXK_FREE], kinds[FXK_BILLBOARD], kinds[FXK_LINE], kinds[FXK_GHOUL],
				kinds[FXK_TIMER], emitted, running, CLFX_SceneAlphaQuads(&ql), CLFX_SceneQuadChains(&cl_),
				fx_stat_chains, fx_stat_chainquads, fx_stat_freed[0], fx_stat_freed[1], fx_stat_freed[2],
				fx_stat_frames, fx_stat_steps);
		fx_stat_frames = fx_stat_steps = 0;
		FX_TraceDebris();
		fx_stat_chains = fx_stat_chainquads = 0;
		fx_stat_freed[0] = fx_stat_freed[1] = fx_stat_freed[2] = 0;
	}
}

float
FX_FrameRate(void)
{
	return fx_framerate;
}

float
FX_DetailFactor(void)
{
	float k = fx_framerate / (sc_framerate->value > 0 ? sc_framerate->value : 30);

	return k > 1 ? 1 : k;
}
