/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc client: the Ghoul client system. The client owns the engine's client Ghoul system (SPEC-010 A)
 * and
 *  - feeds it the server's model registry and instance states: every svc_ghoulreliable payload to system
 *    method 24, every svc_ghoulunreliable payload to method 25 with the number and game time of the svc_frame
 *    of the same packet; methods 23 and 7 when the client has finished loading, method 8 when its state is
 *    cleared (SPEC-010 Lifetimes, SPEC-013 section 5, SPEC-201/203);
 *  - keeps the game clock (SPEC-202 section 5): the estimate of the server's game time that the renderer
 *    receives as its animation clock (SPEC-002 frame record 0x48-0x50) and the Ghoul instances are drawn at;
 *  - hands the system to the renderer through the third argument of the SPEC-002 Init slot of the running
 *    renderer's SoF table (OM_GetSoFRefExports), and detaches it (Init with NULL) before the renderer goes away;
 *  - turns the Ghoul entities of a frame into renderer entities (SPEC-002 entity: flag 0x400000, frame = the
 *    entity state's instance handle) and adds the view weapon of player-state field 1 with the client-side
 *    sway transform (SPEC-310 section 13);
 *  - draws the menu models for the menu runtime (SPEC-803 section 1, Rendering; cl_ghoulsys.cpp).
 *
 * Packet-entity values as SPEC-AMEND-006 I1c.2 states them (also used by cl_sof.c for non-Ghoul entities):
 * angles interpolated, with a secondary model index pitch and roll negated and the yaw plus the yaw offset
 * quantised; auto-rotating ones keep pitch and roll and take the real-time auto-rotate yaw (I1c.7); the
 * viewer's own Ghoul model gets flag 0x2 and the view origin the previous frame left; the view weapon is a
 * zeroed entity with origin = view origin, angles = view angles with pitch and roll negated, frame = handle,
 * flags 0x400015.
 *
 * Implements: SPEC-010, SPEC-013 (client side), SPEC-002 (Init slot, entities, game clock fields),
 * SPEC-202 (section 5), SPEC-310 (section 13), SPEC-803 (section 1), SPEC-AMEND-006 (I1c.1, 2, 6, 7)
 */

#include "header/client.h"
#include "header/sofclient.h"
#include "header/cl_ghoul.h"
#include "../common/header/sof/refapi.h"

extern void *reflib_handle; /* vid.c */

#define CLG_RF_VIEWERMODEL 0x00000002
#define CLG_EF_ROTATE 0x2000
#define CLG_VIEWWEAPON_FLAGS 0x00400015  /* ghoul, minimum light, weapon model, depth hack */

static cvar_t *om_clghoul;           /* OpenMerc test switch: 0 = placeholders instead of Ghoul drawing */
static cvar_t *om_entdump;           /* OpenMerc test aid: print the Ghoul entities of the next frame */
static cvar_t *ghl_specular;
static cvar_t *ghl_light_method;
static cvar_t *ghl_no_texture_stack;

static const sofrefexport_t *clg_re; /* SoF table of the running renderer */
static qboolean clg_attached;        /* the renderer holds the client system */

/* game clock (SPEC-202 section 5, SPEC-AMEND-006 I1c.1) */
static qboolean clg_clockset;
static float clg_clock, clg_oldclock;
static float clg_rec48, clg_rec4c, clg_rec50; /* frame-record values, written when the view is rebuilt */
static qboolean clg_recset;
static cvar_t *clg_freezeworld;
static vec3_t clg_prevview;                   /* view origin the previous rendered frame left (nudged) */
static qboolean clg_prevviewset;

/* svc_frame of the packet being parsed (svc 27 is decoded against it) */
static int clg_frame;
static float clg_frametime;

/* view-weapon sway (SPEC-310 13.5): the instance's own transform and what we stored on it */
static struct
{
	qboolean valid;
	int handle;
	float base[16];
	float last[16];
} clg_vw;

static qboolean clg_dumping;
static cvar_t *ghl_om_maxtexsize;
void OMGhoul_RagFraction(void *inst, int frame, float fraction, int debug);
void OMGhoul_SetMaxTextureSize(int size); /* ghoul_system.cpp (fb5) */
void OMGhoul_SetViewFlameLight(void *inst); /* ghoul_draw.cpp */
void OMGhoul_SetInfectedGait(void *inst, int gait, int debug, float lowStep, float runTime, int motion, int launch, int plantClock, int claws, int weight, int coil, int strikeClock, int pushOff, int upright, int armDrive, int zActor, float bank, int zLegs, int zWalk, int zRung, int zCombo,
                             float (*grip)(const float *, const float *, float *), int zLimp, int zLimpClock, int zOutrigger,
                             float (*ledge)(const float *, const float *, float *), int zVault,
                             int (*sole)(const float *, float *), int zSettle, int zClimbClock, int zRelease, int zFollow,
                             float guardTime, int zFlinch, int zRush, int zAccent, int zRebound, float chestTime, int zCommit, int zNod, int zTilt);
void OMGhoul_InfectedLook(void *inst, int actor, int frame, float prev, float aim, float lerp, float *yaw, int alert, int brace);
void OMGhoul_InfectedAir(void *inst, int frame, float dz, float lerp, int crestFrame, int catchJump);
void OMGhoul_InfectedWall(void *inst, int frame, float lerp, const float *origin, float yaw,
                          float (*probe)(const float *, const float *));
void OMGhoul_InfectedGaze(void *inst, int actor, int target, const float *eyes, int ready, int windup,
                          int recover, int shortReturn);
void OMGhoul_InfectedCut(void *inst, int frame, const float *prev, const float *now, const float *prey,
                         float prevYaw, float facing, float lerp, float *yaw, int cut, int pivot);

/* ---- start-up --------------------------------------------------------------- */

static void
CL_Ghoul_Info_f(void)
{
	const sofps_t *x = CL_SoF_CurrentPS();

	Com_Printf("Ghoul client system %p, renderer %s, game clock %.4f (svc_frame %d, %.4f)\n", CLG_System(),
			clg_attached ? "attached" : "not attached", clg_clock, clg_frame, clg_frametime);
	Com_Printf("view weapon handle %d: %s\n", x->gun_id,
			x->gun_id ? (CLG_FindInstance(x->gun_id) ? "instance" : "no instance") : "none");
}

void
CL_Ghoul_Init(void)
{
	om_clghoul = Cvar_Get("om_clghoul", "1", 0);
	om_entdump = Cvar_Get("om_entdump", "0", 0);
	Cvar_Get("om_survival_common_low_step", "0", 0);
#if defined(__linux__) && !defined(__ANDROID__)
	Cvar_Get("om_ragdoll_campaign", "1", 0);
	Cvar_Get("om_ragdoll_arms", "1", 0);
#endif
	Cvar_Get("om_ragdoll_debug", "0", 0);
	Cvar_Get("om_survival_common_upright", "0", 0);
	Cvar_Get("om_survival_common_arm_drive", "0", 0);
	Cvar_Get("om_survival_common_zmotion", "0", 0);
	Cvar_Get("om_survival_common_zlegs", "0", 0);
	Cvar_Get("om_survival_common_zwalk", "0", 0);
	Cvar_Get("om_survival_common_zsole", "0", 0);
	Cvar_Get("om_survival_common_zsettle", "0", 0);
	Cvar_Get("om_survival_common_zrung", "0", 0);
	Cvar_Get("om_survival_common_zclimb_clock", "0", 0);
	Cvar_Get("om_survival_common_zrelease", "0", 0);
	Cvar_Get("om_survival_common_zfollow", "0", 0);
	Cvar_Get("om_survival_common_zgrip", "0", 0);
	Cvar_Get("om_survival_common_zledge", "0", 0);
	Cvar_Get("om_survival_common_zflank", "0", 0);
	Cvar_Get("om_survival_common_zvault", "0", 0);
	Cvar_Get("om_survival_common_zwall", "0", 0);
	Cvar_Get("om_survival_common_zlimp", "0", 0);
	Cvar_Get("om_survival_common_zlimp_clock", "0", 0);
	Cvar_Get("om_survival_common_zoutrigger", "0", 0);
	Cvar_Get("om_survival_common_zguard", "0", 0);
	Cvar_Get("om_survival_common_zflinch", "0", 0);
	Cvar_Get("om_survival_common_zrush", "0", 0);
	Cvar_Get("om_survival_common_zaccent", "0", 0);
	Cvar_Get("om_survival_common_zrebound", "0", 0);
	Cvar_Get("om_survival_common_zchest", "0", 0);
	Cvar_Get("om_survival_common_zcrest", "0", 0);
	Cvar_Get("om_survival_common_zcombo", "0", 0);
	Cvar_Get("om_survival_common_zcommit", "0", 0);
	Cvar_Get("om_survival_common_znod", "0", 0);
	Cvar_Get("om_survival_common_ztilt", "0", 0);
	Cvar_Get("om_survival_common_zready", "0", 0);
	Cvar_Get("om_survival_common_zrecover", "0", 0);
	Cvar_Get("om_survival_common_zshort", "0", 0);
	Cvar_Get("om_survival_common_zwindup", "0", 0);
	Cvar_Get("om_survival_common_zair", "0", 0);
	Cvar_Get("om_survival_common_zcatch", "0", 0);
	Cvar_Get("om_survival_common_zalert", "0", 0);
	Cvar_Get("om_survival_common_zbrace", "0", 0);
	Cvar_Get("om_survival_common_step_grip", "0", 0);
	Cvar_Get("om_survival_common_weight", "0", 0);
	Cvar_Get("om_survival_common_run_clock", "0", 0);
	Cvar_Get("om_survival_common_claws", "0", 0);
	Cvar_Get("om_survival_common_coil", "0", 0);
	Cvar_Get("om_survival_common_strike_clock", "0", 0);
	Cvar_Get("om_survival_common_push_off", "0", 0);
	Cvar_Get("om_survival_common_cut_turn", "0", 0);
	Cvar_Get("om_survival_common_pivot", "0", 0);
	Cvar_Get("om_survival_common_head_snap", "0", 0);
	/* SPEC-010 Constants: the renderer's Ghoul cvars (same defaults and flags) */
	ghl_specular = Cvar_Get("ghl_specular", "1", CVAR_ARCHIVE);
	ghl_light_method = Cvar_Get("ghl_light_method", "3", CVAR_ARCHIVE);
	ghl_no_texture_stack = Cvar_Get("ghl_no_texture_stack", "0", CVAR_ARCHIVE);
	clg_freezeworld = Cvar_Get("freezeworld", "0", 0);
	/* fb5: Ghoul skin upload cap; 256 = the SoF rule, larger keeps HD-pack skins (sofhd2024 4x) */
	ghl_om_maxtexsize = Cvar_Get("ghl_om_maxtexsize", "2048", CVAR_ARCHIVE);
	Cmd_AddCommand("om_ghoulinfo", CL_Ghoul_Info_f);
	(void)CLG_System(); /* the library is up before the renderer asks for the system */
}

void SV_Ghoul_Shutdown(void); /* sv_ghoul.cpp (I1b): OMGhoul_Shutdown and the server's text cache */

/* process exit (SPEC-010 Lifetimes): every object of the three systems is destroyed and the caches are
   emptied while the engine still runs (the filesystem frees the model files). Leaving it to the static
   destructors at exit() crashed: the library's file cache outlives its decoded-chunk cache there. */
void
CL_Ghoul_Shutdown(void)
{
	clg_attached = false;
	clg_re = NULL;
	SV_Ghoul_Shutdown();
}

void *
CL_Ghoul_System(void)
{
	return CLG_System();
}

int
CL_Ghoul_Active(void)
{
	return clg_attached && om_clghoul && om_clghoul->value;
}

/* ---- renderer hand-off (SPEC-002 Init slot, SPEC-010 Lifetimes) ----------------- */

void
CL_Ghoul_RendererStarted(void)
{
	OM_GetSoFRefExports_t fn;

	clg_re = NULL;
	clg_attached = false;
	clg_vw.valid = false;

	if (!reflib_handle)
	{
		return;
	}

	fn = (OM_GetSoFRefExports_t)Sys_GetProcAddress(reflib_handle, OM_SOFREF_EXPORTS_NAME);
	clg_re = fn ? fn() : NULL;

	if (!clg_re || !clg_re->Init)
	{
		clg_re = NULL;
		return;
	}

	OMGhoul_SetMaxTextureSize(ghl_om_maxtexsize ? (int)ghl_om_maxtexsize->value : 256);

	/* the renderer runs system methods 38, 39, 37, 1, 2 and keeps the pointer */
	if (clg_re->Init(NULL, NULL, CLG_System()) == -1)
	{
		Com_Printf("Ghoul: the renderer refused the client system\n");
		clg_re = NULL;
		return;
	}

	clg_attached = true;
}

void
CL_Ghoul_RendererStopping(void)
{
	/* method 3 (release every Ghoul texture) runs while the GL context still exists */
	if (clg_attached && clg_re && clg_re->Init)
	{
		clg_re->Init(NULL, NULL, NULL);
	}

	clg_attached = false;
	clg_re = NULL;
	clg_vw.valid = false;
}

/* ---- network (SPEC-013 section 5, SPEC-201 svc 26/27, SPEC-203) ---------------- */

void
CL_Ghoul_FrameParsed(int serverframe, float gametime)
{
	clg_frame = serverframe;
	clg_frametime = gametime;

	/* SPEC-202 5, SPEC-AMEND-006 I1c.1 rule 1: for every svc_frame (valid or not), within 0.5 s the
	   estimate moves 5 % toward the received time, else it jumps */
	if (!clg_clockset || (fabsf(clg_clock - gametime) > 0.5f))
	{
		clg_clock = gametime;
		clg_clockset = true;
	}
	else
	{
		clg_clock = 0.95f * clg_clock + 0.05f * gametime;
	}
}

void
CL_Ghoul_ParseReliable(const unsigned char *data, int len)
{
	/* SPEC-AMEND-006 I1c.6: the specular flag the objects are prepared with, both cvars read now and
	   tested > 0 (the game module's test; the renderer's own method-2 call keeps > 0.5) */
	int specular = (ghl_specular->value > 0) && (ghl_light_method->value > 0);

	CLG_ReadReliable(data, len, specular);
}

void
CL_Ghoul_ParseUnreliable(const unsigned char *data, int len)
{
	CLG_ReadUnreliable(clg_frame, data, len, clg_frametime);
}

void
CL_Ghoul_LoadingDone(void)
{
	CLG_StartAccepting(); /* method 23: apply the model data stored so far */
	CLG_Purge();          /* method 7 */
}

void
CL_Ghoul_ClearState(void)
{
	OMGhoul_SetViewFlameLight(NULL);
	CLG_Reset(); /* method 8: objects, instances, strings, network data */
	clg_clockset = false;
	clg_clock = clg_oldclock = 0;
	clg_recset = false;
	clg_rec48 = clg_rec4c = clg_rec50 = 0;
	clg_frame = 0;
	clg_frametime = 0;
	clg_vw.valid = false;
}

/* ---- game clock -------------------------------------------------------------- */

/* SPEC-AMEND-006 I1c.1 rules 2 and 3: once per client frame the estimate grows by the frame's unclamped
   duration, except while `paused` or `freezeworld` is set or the client is not active */
void
CL_Ghoul_RunFrame(float frametime)
{
	clg_oldclock = clg_clock;

	if (clg_clockset && (frametime > 0) && !cl_paused->value &&
		!(clg_freezeworld && clg_freezeworld->value) && (cls.state == ca_active))
	{
		clg_clock += frametime;
	}

	clg_dumping = om_entdump && om_entdump->value;

	if (clg_dumping)
	{
		Cvar_Set("om_entdump", "0");
		Com_Printf("om_entdump: real %d ms client time %.3f clock %.5f (svc_frame %d, game time %.3f; frame time "
				"%.4f, state %d, paused %g, freezeworld %s)\n", Sys_Milliseconds(), cl.time * 0.001f, clg_clock,
				clg_frame, clg_frametime, frametime, cls.state, cl_paused->value,
				clg_freezeworld ? clg_freezeworld->string : "-");
	}
}

/* SPEC-AMEND-006 I1c.1 rule 4 and I1c.2: called when the view is rebuilt (CL_AddEntities, before the view
   is computed): the frame-record values take the estimate, and the view origin the previous rendered frame
   left (after its 1/16 nudge) is kept for the viewer's own entity */
void
CL_Ghoul_ViewRebuild(void)
{
	float now = CL_Ghoul_GameClock();

	clg_rec48 = clg_recset ? clg_rec50 : now;
	clg_rec50 = now;
	clg_rec4c = clg_rec50 - clg_rec48;
	clg_recset = true;

	VectorCopy(cl.refdef.vieworg, clg_prevview);
	clg_prevviewset = true;

	if (clg_dumping)
	{
		Com_Printf("om_entdump: frame record game %.5f/%.5f/%.5f\n", clg_rec48, clg_rec4c, clg_rec50);
	}
}

float
CL_Ghoul_GameClock(void)
{
	return clg_clockset ? clg_clock : cl.time * 0.001f;
}

/* the frame-record values (SPEC-002 0x48, 0x4c, 0x50) as the last view rebuild set them */
void
CL_Ghoul_FrameRecordClock(float *old, float *delta, float *now)
{
	if (!clg_recset)
	{
		*now = *old = CL_Ghoul_GameClock();
		*delta = 0;
		return;
	}

	*old = clg_rec48;
	*delta = clg_rec4c;
	*now = clg_rec50;
}

/* SPEC-AMEND-006 I1c.7: the auto-rotate yaw - the real-time millisecond clock in centiseconds, quantised to
   1/65536 of a turn (100 degrees per real second, also while paused) */
float
CL_Ghoul_AutoRotateYaw(void)
{
	unsigned c = (unsigned)Sys_Milliseconds() / 10;
	unsigned q = (unsigned)(((unsigned long long)((double)c * 65536.0 / 360.0)) & 65535);

	return q * (360.0f / 65536.0f);
}

/* ---- entities ------------------------------------------------------------------ */

static void
CL_Ghoul_Dump(const char *what, const entity_t *e)
{
	Com_Printf("  %s org(%g %g %g) ang(%g %g %g) frame %d flags %08x alpha %g\n", what, e->origin[0],
			e->origin[1], e->origin[2], e->angles[0], e->angles[1], e->angles[2], e->frame, e->flags,
			e->alpha);
}

/* SPEC-AMEND-006 I1c.2 steps 1, 2 and 5, for every packet entity (cl_sof.c): angles, frame, old frame,
   back-lerp and alpha as the original client fills its entity record */
void
CL_Ghoul_EntityValues(entity_t *ent, const entity_state_t *s)
{
	const centity_t *cent = &cl_entities[s->number];
	int i, f;

	if (s->effects & CLG_EF_ROTATE)
	{
		/* pitch and roll interpolated, not negated; the real-time auto-rotate yaw (I1c.7) */
		ent->angles[0] = LerpAngle(cent->prev.angles[0], cent->current.angles[0], cl.lerpfrac);
		ent->angles[1] = CL_Ghoul_AutoRotateYaw();
		ent->angles[2] = LerpAngle(cent->prev.angles[2], cent->current.angles[2], cl.lerpfrac);
	}
	else
	{
		for (i = 0; i < 3; i++)
		{
			ent->angles[i] = LerpAngle(cent->prev.angles[i], cent->current.angles[i], cl.lerpfrac);
		}

		/* with a secondary model index (every spawned game entity): pitch and roll negated, the yaw plus
		   the state's yaw offset (an angle byte, kept raw in modelindex3 by cl_sof.c), quantised to 1/65536 of
		   a turn by truncation toward zero, in [0, 360) */
		if (s->modelindex2)
		{
			double yaw = ent->angles[1] + (signed char)(s->modelindex3 & 0xFF) * (360.0 / 256.0);
			long long q = (long long)(yaw * (65536.0 / 360.0));

			ent->angles[0] = -ent->angles[0];
			ent->angles[1] = (float)((q & 65535) * (360.0 / 65536.0));
			ent->angles[2] = -ent->angles[2];
		}
	}

	/* the frame, or the Quake II auto-animation of effect bits 0x1078 (client time) */
	if (s->effects & 0x1078)
	{
		int a = (int)(2 * (long long)cl.time / 1000);

		if (s->effects & 0x20)
		{
			f = a;
		}
		else if (s->effects & 0x40)
		{
			f = cl.time / 100;
		}
		else
		{
			f = a & 1;

			if (s->effects & 0x10)
			{
				f += 2;
			}

			if (s->effects & 0x1000)
			{
				f /= 2;
			}
		}
	}
	else
	{
		f = s->frame;
	}

	ent->frame = f;
	ent->oldframe = cent->prev.frame;
	ent->backlerp = 1.0f - cl.lerpfrac;
	ent->alpha = 1.0f;
	ent->flags = s->renderfx; /* step 6: the state's render flags (renderer: SPEC-002 flag table) */
}

/* Static walls only. A small sweep catches thin jambs; ignore stairs,
   invisible clip brushes, ladders and surfaces facing the runner. */
static float CL_Ghoul_Shoulder(const float *start, const float *end)
{
	vec3_t mins = {-4, -4, -3}, maxs = {4, 4, 3}, dir;
	trace_t tr = CM_BoxTrace(start, end, mins, maxs, 0, MASK_SOLID);
	if (tr.startsolid || tr.allsolid || tr.fraction >= 1 || (tr.contents & CONTENTS_LADDER) ||
	    fabsf(tr.plane.normal[2]) > .25f)
		return 1;
	VectorSubtract(end, start, dir);
	return DotProduct(dir, tr.plane.normal) < -.7f * VectorLength(dir) ? tr.fraction : 1;
}

/* Only a level, static walking surface. Never pull a foot onto a stair
   or a moving platform just because it passed close to the toe. */
static int CL_Ghoul_Sole(const float *point, float *height)
{
	vec3_t start, end;
	VectorCopy(point, start);
	VectorCopy(point, end);
	start[2] += 8;
	end[2] -= 16;
	trace_t tr = CM_BoxTrace(start, end, vec3_origin, vec3_origin, 0, MASK_PLAYERSOLID);
	if (tr.startsolid || tr.allsolid || tr.fraction >= 1 || tr.plane.normal[2] < .9999f ||
	    (tr.contents & CONTENTS_LADDER))
		return 0;
	*height = tr.endpos[2];
	return 1;
}

/* Only static ladder faces. Never plant on another climber, a hatch
   ceiling or an unrelated wall behind the ladder. */
static float CL_Ghoul_LadderGrip(const float *start, const float *end, float *normal)
{
	trace_t tr = CM_BoxTrace(start, end, vec3_origin, vec3_origin, 0, MASK_PLAYERSOLID);
	if (tr.startsolid || tr.allsolid || tr.fraction >= 1 || !(tr.contents & CONTENTS_LADDER) ||
	    fabsf(tr.plane.normal[2]) > .2f)
		return 0;
	VectorCopy(tr.plane.normal, normal);
	return tr.fraction;
}

/* Find the flat deck and its near vertical face, never a ladder brush.
   Probe each hand separately: at a corner one can miss the support. */
static float CL_Ghoul_Ledge(const float *start, const float *end, float *top)
{
	vec3_t a, b;
	VectorCopy(end, a);
	VectorCopy(end, b);
	a[2] += 48;
	b[2] -= 44;
	trace_t deck = CM_BoxTrace(a, b, vec3_origin, vec3_origin, 0, MASK_PLAYERSOLID);
	if (deck.startsolid || deck.allsolid || deck.fraction >= 1 || deck.plane.normal[2] < .98f ||
	    (deck.contents & CONTENTS_LADDER))
		return 0;
	VectorCopy(start, a);
	a[2] = b[2] = deck.endpos[2] - 4;
	trace_t face = CM_BoxTrace(a, b, vec3_origin, vec3_origin, 0, MASK_PLAYERSOLID);
	if (face.startsolid || face.allsolid || face.fraction >= 1 || fabsf(face.plane.normal[2]) > .1f ||
	    (face.contents & CONTENTS_LADDER))
		return 0;
	/* A hand can see the deck beside a narrow ladder even while the
	   chest is against its rungs. Test the approach below the lip too. */
	vec3_t mins = {-16, -16, -32}, maxs = {16, 16, 4};
	if (Cvar_VariableValue("om_survival_common_zflank")) {
		/* The 28-unit probe starts 9 units to either side of the chest.
		   Include the chest footprint in the ladder veto, not the grip. */
		maxs[0] += fabsf(b[1] - a[1]) * (9.f / 28.f);
		maxs[1] += fabsf(b[0] - a[0]) * (9.f / 28.f);
		mins[0] = -maxs[0];
		mins[1] = -maxs[1];
	}
	trace_t ladder = CM_BoxTrace(a, b, mins, maxs, 0, CONTENTS_LADDER);
	if (ladder.startsolid || ladder.allsolid || ladder.fraction < 1)
		return 0;
	*top = deck.endpos[2];
	return face.fraction;
}

int
CL_Ghoul_AddEntity(entity_t *ent, const entity_state_t *s, int own)
{
	int i;

	if (!CL_Ghoul_Active() || !s)
	{
		return false;
	}

	/* angles, frame (= the instance handle, SPEC-002 entity 0x34), old frame, back-lerp and alpha were set by
	   CL_Ghoul_EntityValues; model, skin and box are not written for Ghoul entities */
	ent->model = NULL;
	ent->skin = NULL;
	ent->skinnum = 0;
	ent->flags = s->renderfx | SOF_RF_GHOUL; /* I1c.2 step 6: the state's render flags */
	/* RF_SURVIVAL_GAIT is per actor, not per skin. Clear it on handle reuse too. */
	int gait = (s->renderfx >> 26) & 3;
	float lowStep = 0;
	if ((gait == 1 && Cvar_VariableValue("om_survival_common_low_step")) ||
	    (gait > 1 && Cvar_VariableValue("om_survival_common_step_grip")))
	{
		/* Forward travel per 100 ms snapshot, before the model yaw offset.
		   Fade in at pursuit speed; skip steps and large discontinuities. */
		vec3_t delta;
		VectorSubtract(s->origin, cl_entities[s->number].prev.origin, delta);
		float yaw = s->angles[1] * ((float)M_PI / 180.0f);
		float travel = delta[0] * cosf(yaw) + delta[1] * sinf(yaw);
		if (travel > 18 && travel < 30 && fabsf(delta[2]) < 1)
			lowStep = fminf(1, fminf(travel - 18, 30 - travel) / 3);
	}
	/* Match the sprint pose to the two 100 ms snapshots used for ent->origin.
	   The free-running Ghoul clock can resync backwards after a render stall. */
	float runTime = -1.0f;
	if (gait && cl.frame.valid && clg_clockset && !cl.attractloop && !cl_paused->value &&
	    !(clg_freezeworld && clg_freezeworld->value) && Cvar_VariableValue("om_survival_common_run_clock"))
		runTime = clg_frametime - 0.1f * (1.0f - cl.lerpfrac);
	void *inst = CLG_FindInstance(s->frame);
	OMGhoul_RagFraction(inst,clg_frame,cl.lerpfrac,Cvar_VariableValue("om_ragdoll_debug") != 0);
	int zActor = gait && !own && runTime >= 0 && Cvar_VariableValue("om_survival_common_zmotion") ? s->number : 0;
	float bank = 0;
	if (zActor) {
		/* A steering impulse, zero at both snapshot ends. Ignore teleports and reversals. */
		const entity_state_t *prev = &cl_entities[s->number].prev;
		float yaw = remainderf(s->angles[1] - prev->angles[1], 360.0f);
		if (prev->frame == s->frame && fabsf(yaw) < 95)
			bank = sinf(yaw * ((float)M_PI / 180.0f)) * 4 * cl.lerpfrac * (1 - cl.lerpfrac);
	}
	OMGhoul_SetInfectedGait(inst, gait, gait && Cvar_VariableValue("om_botdebug") >= 6,
	                        lowStep, runTime, gait && Cvar_VariableValue("om_survival_common_motion") ? s->frame : 0,
	                        gait && Cvar_VariableValue("om_survival_common_launch"),
	                        runTime >= 0 && Cvar_VariableValue("om_survival_common_plant_clock"),
	                        runTime >= 0 && Cvar_VariableValue("om_survival_common_claws"),
	                        gait && ((unsigned)s->skinnum >> 8) && Cvar_VariableValue("om_survival_common_weight"),
	                        runTime >= 0 && Cvar_VariableValue("om_survival_common_coil"),
	                        runTime >= 0 && Cvar_VariableValue("om_survival_common_strike_clock"),
	                        runTime >= 0 && Cvar_VariableValue("om_survival_common_push_off"),
	                        gait && Cvar_VariableValue("om_survival_common_upright"),
	                        gait && Cvar_VariableValue("om_survival_common_arm_drive"), zActor, bank,
	                        zActor && Cvar_VariableValue("om_survival_common_zlegs"),
	                        zActor && !((unsigned)s->skinnum >> 8) && Cvar_VariableValue("om_survival_common_zwalk"),
	                        zActor && Cvar_VariableValue("om_survival_common_zrung"),
	                        zActor && Cvar_VariableValue("om_survival_common_zcombo"),
	                        zActor && Cvar_VariableValue("om_survival_common_zgrip") ? CL_Ghoul_LadderGrip : NULL,
	                        zActor && Cvar_VariableValue("om_survival_common_zlimp"),
	                        zActor && Cvar_VariableValue("om_survival_common_zlimp_clock"),
	                        zActor && Cvar_VariableValue("om_survival_common_zoutrigger"),
	                        zActor && Cvar_VariableValue("om_survival_common_zledge") ? CL_Ghoul_Ledge : NULL,
	                        zActor && Cvar_VariableValue("om_survival_common_zvault"),
	                        zActor && Cvar_VariableValue("om_survival_common_zsole") &&
	                        fabsf(s->origin[2] - cl_entities[s->number].prev.origin[2]) < 1 ? CL_Ghoul_Sole : NULL,
	                        zActor && Cvar_VariableValue("om_survival_common_zsettle"),
	                        zActor && Cvar_VariableValue("om_survival_common_zclimb_clock"),
	                        zActor && Cvar_VariableValue("om_survival_common_zrelease"),
	                        zActor && Cvar_VariableValue("om_survival_common_zfollow"),
	                        zActor && Cvar_VariableValue("om_survival_common_zguard") ? clg_frametime - .1f : -1,
	                        zActor && Cvar_VariableValue("om_survival_common_zflinch"),
	                        gait && !own && runTime >= 0 && Cvar_VariableValue("om_survival_common_zrush"),
	                        zActor && Cvar_VariableValue("om_survival_common_zaccent"),
	                        zActor && Cvar_VariableValue("om_survival_common_zrebound"),
	                        zActor && Cvar_VariableValue("om_survival_common_zchest") ? clg_frametime - .1f : -1,
	                        zActor && Cvar_VariableValue("om_survival_common_zcommit"),
	                        zActor && Cvar_VariableValue("om_survival_common_znod"),
	                        zActor && Cvar_VariableValue("om_survival_common_ztilt"));
	if (zActor) {
		const entity_state_t *prev = &cl_entities[s->number].prev;
		int frame = prev->frame == s->frame && Cvar_VariableValue("om_survival_common_zair") ? clg_frame : 0;
		int crest = prev->frame == s->frame && Cvar_VariableValue("om_survival_common_zcrest") ? clg_frame : 0;
		OMGhoul_InfectedAir(inst, frame, s->origin[2] - prev->origin[2], cl.lerpfrac, crest,
		                      frame && Cvar_VariableValue("om_survival_common_zcatch"));
		if (Cvar_VariableValue("om_survival_common_zwall") && prev->frame == s->frame) {
			vec3_t delta;
			VectorSubtract(s->origin, prev->origin, delta);
			float travel = delta[0] * delta[0] + delta[1] * delta[1];
			if (travel < 40 * 40 && fabsf(delta[2]) < 19)
				OMGhoul_InfectedWall(inst, clg_frame, cl.lerpfrac, s->origin, s->angles[1],
				                      travel > 5 * 5 ? CL_Ghoul_Shoulder : NULL);
		}
	}
	if (gait && cl.frame.valid && !own && Cvar_VariableValue("om_survival_common_head_snap"))
		OMGhoul_InfectedLook(inst, s->number, clg_frame, cl_entities[s->number].prev.angles[1],
		                      s->angles[1], cl.lerpfrac, &ent->angles[1],
		                      zActor && Cvar_VariableValue("om_survival_common_zalert"),
		                      zActor && Cvar_VariableValue("om_survival_common_zbrace"));
	/* Use the same pair of snapshots as the runner, never the camera or a
	   stale entity outside this packet. The prey may be another client. */
	unsigned target = (unsigned)s->skinnum >> 8;
	if (gait && !own && cl.frame.valid && target && target <= MAX_CLIENTS &&
	    target < (unsigned)cl_numentities && target != (unsigned)s->number)
	{
		const centity_t *prey = &cl_entities[target];
		if (prey->serverframe == cl.frame.serverframe && prey->current.number == (int)target &&
		    (prey->current.renderfx & SOF_RF_GHOUL))
		{
			vec3_t eyes, mins, maxs;
			for (i = 0; i < 3; i++)
				eyes[i] = prey->prev.origin[i] + cl.lerpfrac * (prey->current.origin[i] - prey->prev.origin[i]);
			CL_SoF_SolidBox(prey->current.solid, mins, maxs);
			if (maxs[2] != 14) /* standing vs crouched view height (sof_pmove) */
				eyes[2] += 35;
			OMGhoul_InfectedGaze(inst, s->number, target, eyes,
			                     zActor && Cvar_VariableValue("om_survival_common_zready"),
			                     zActor && Cvar_VariableValue("om_survival_common_zwindup"),
			                     zActor && Cvar_VariableValue("om_survival_common_zrecover"),
			                     zActor && Cvar_VariableValue("om_survival_common_zshort"));
			if (runTime >= 0)
			{
				int cut = Cvar_VariableValue("om_survival_common_cut_turn") != 0;
				int pivot = Cvar_VariableValue("om_survival_common_pivot") != 0;
				const entity_state_t *prev = &cl_entities[s->number].prev;
				if (cut || pivot)
					OMGhoul_InfectedCut(inst, clg_frame, prev->origin, s->origin, prey->current.origin,
					                     prev->angles[1], s->angles[1], cl.lerpfrac, &ent->angles[1], cut, pivot);
			}
		}
	}

	if (own)
	{
		/* the viewer's own model: shadow only, at the view origin the previous rendered frame left (after
		   its 1/16 nudge): the original adds the packet entities before it computes the view (I1c.2 step 8) */
		ent->flags |= CLG_RF_VIEWERMODEL;

		for (i = 0; i < 3; i++)
		{
			ent->origin[i] = clg_prevviewset ? clg_prevview[i] : cl.refdef.vieworg[i] + 1.0f / 16;
		}

		VectorCopy(ent->origin, ent->oldorigin);
	}

	if (clg_dumping)
	{
		CL_Ghoul_Dump(va("ent %d", s->number), ent);
	}

	V_AddEntity(ent);
	return true;
}

/* SPEC-400 "Entity effects bits", 0x0001 rotate with instance handles (v4..v7 != 0): each existing instance turns
   about its own axes by w = (v1, v2, v3) / 512 radians per second of game time (the game's wheels give
   speed * pi / 94: a 30-unit wheel rolling; its fans 1.5 .. 31). It was never drawn: the big fan of irq2a stood,
   the wheels of the driving trucks, the radar dishes. The turn is kept as an angle on top of the instance's own
   transform, re-captured whenever something else (the server) changed it since the last frame. */
#define CLG_SPIN_MAX 256

static struct
{
	int handle;
	void *inst;
	float base[16], last[16], ang[3], clock;
	int seen;
} clg_spin[CLG_SPIN_MAX];
static int clg_spinframe;

static void
CLG_SpinMatrix(int axis, float a, float r[9])
{
	float c = cosf(a), s = sinf(a);
	int i = (axis + 1) % 3, j = (axis + 2) % 3;

	memset(r, 0, 9 * sizeof(float));
	r[axis * 3 + axis] = 1;
	r[i * 3 + i] = c;
	r[i * 3 + j] = s;
	r[j * 3 + i] = -s;
	r[j * 3 + j] = c;
}

void
CL_Ghoul_SpinInstances(const short *v)
{
	float now = CL_Ghoul_GameClock();
	int k;

	if (!CL_Ghoul_Active() || !v)
	{
		return;
	}

	for (k = 0; k < 4; k++)
	{
		int h = v[4 + k], slot = -1, i, a;
		void *inst;
		float cur[16], rot[9], m[16], dt;

		if (!h || !(inst = CLG_FindInstance(h)))
		{
			continue;
		}

		for (i = 0; i < CLG_SPIN_MAX; i++)
		{
			if ((clg_spin[i].handle == h) && (clg_spin[i].inst == inst))
			{
				slot = i;
				break;
			}

			if ((slot < 0) && (!clg_spin[i].handle || (clg_spinframe - clg_spin[i].seen > 120)))
			{
				slot = i;
			}
		}

		if (slot < 0)
		{
			continue;
		}

		CLG_GetTransform(inst, cur);

		if ((clg_spin[slot].handle != h) || (clg_spin[slot].inst != inst))
		{
			memset(&clg_spin[slot], 0, sizeof(clg_spin[slot]));
			clg_spin[slot].handle = h;
			clg_spin[slot].inst = inst;
			memcpy(clg_spin[slot].base, cur, sizeof(cur));
			clg_spin[slot].clock = now;
		}
		else if (memcmp(cur, clg_spin[slot].last, sizeof(cur)))
		{
			memcpy(clg_spin[slot].base, cur, sizeof(cur)); /* the server set it anew */
			VectorClear(clg_spin[slot].ang);
		}

		if (clg_spin[slot].seen == clg_spinframe)
		{
			continue; /* drawn twice this frame */
		}

		clg_spin[slot].seen = clg_spinframe;
		dt = now - clg_spin[slot].clock;
		clg_spin[slot].clock = now;

		if ((dt < 0) || (dt > 0.25f))
		{
			dt = 0;
		}

		for (a = 0; a < 3; a++)
		{
			clg_spin[slot].ang[a] = fmodf(clg_spin[slot].ang[a] + v[1 + a] / 512.0f * dt, 2 * (float)M_PI);
		}

		/* row vectors: p' = p * Rx * Ry * Rz * base (the turn in the instance's own space, about its origin) */
		memcpy(m, clg_spin[slot].base, sizeof(m));

		for (a = 2; a >= 0; a--)
		{
			float t[12];
			int r, c;

			if (clg_spin[slot].ang[a] == 0)
			{
				continue;
			}

			CLG_SpinMatrix(a, clg_spin[slot].ang[a], rot);

			for (r = 0; r < 3; r++)
			{
				for (c = 0; c < 4; c++)
				{
					t[r * 4 + c] = rot[r * 3] * m[c] + rot[r * 3 + 1] * m[4 + c] + rot[r * 3 + 2] * m[8 + c];
				}
			}

			memcpy(m, t, sizeof(t));
		}

		CLG_SetTransform(inst, m);
		CLG_GetTransform(inst, clg_spin[slot].last);
	}
}

/* once per client frame, before the packet entities (cl_sof.c) */
void
CL_Ghoul_SpinFrame(void)
{
	clg_spinframe++;
}

/* SPEC-310 13.5: the model's own transform (re-captured whenever something else changed it since the last
   frame) times a translation in model space, stored back on the instance */
static void
CL_Ghoul_ApplySway(void *inst, int handle)
{
	const float *t = CL_SoF_ViewWeaponSway();
	float cur[16], m[16];
	int j;

	CLG_GetTransform(inst, cur);

	if (!clg_vw.valid || (clg_vw.handle != handle) || memcmp(cur, clg_vw.last, sizeof(cur)))
	{
		memcpy(clg_vw.base, cur, sizeof(cur));
		clg_vw.handle = handle;
		clg_vw.valid = true;
	}

	/* row vectors: p' = (p + t) * base, i.e. rows 0-2 stay, row 3 = t * R + base row 3 */
	memcpy(m, clg_vw.base, sizeof(m));

	for (j = 0; j < 3; j++)
	{
		m[12 + j] = clg_vw.base[12 + j] + t[0] * clg_vw.base[j] + t[1] * clg_vw.base[4 + j] +
			t[2] * clg_vw.base[8 + j];
	}

	CLG_SetTransform(inst, m);
	CLG_GetTransform(inst, clg_vw.last);
}

void
CL_Ghoul_AddViewWeapon(void)
{
	const sofps_t *x = CL_SoF_CurrentPS();
	entity_t gun;
	void *inst;

	OMGhoul_SetViewFlameLight(NULL);

	/* OpenMerc: no weapon in the hands of a dead player (owner: the gun stayed in view through the death fall;
	   player_die sets PM_DEAD, the health stat goes to 0 and below) */
	if (!CL_Ghoul_Active() || !cl_gun->value || x->remote_type || !x->gun_id ||
		(cl.frame.playerstate.fov > 95) || (cl.frame.playerstate.pmove.pm_type == PM_DEAD) ||
		(cl.frame.playerstate.stats[1] <= 0))
	{
		return;
	}

	inst = CLG_FindInstance(x->gun_id);

	if (!inst)
	{
		clg_vw.valid = false;
		return;
	}

	CL_Ghoul_ApplySway(inst, x->gun_id);
	if ((x->gun_type == 12) && Cvar_VariableValue("r_om_viewflame")) /* SPEC-600: flamethrower */
	{
		OMGhoul_SetViewFlameLight(inst);
	}

	memset(&gun, 0, sizeof(gun));
	VectorCopy(cl.refdef.vieworg, gun.origin);
	VectorCopy(gun.origin, gun.oldorigin);
	gun.angles[0] = -cl.refdef.viewangles[0];
	gun.angles[1] = cl.refdef.viewangles[1];
	gun.angles[2] = -cl.refdef.viewangles[2];
	gun.frame = x->gun_id;
	gun.flags = CLG_VIEWWEAPON_FLAGS;
	gun.backlerp = 1.0f - cl.lerpfrac;

	if (clg_dumping)
	{
		CL_Ghoul_Dump("view weapon", &gun);
	}

	V_AddViewWeapon(&gun, gun.angles[1]);
}

/* ---- menus ---------------------------------------------------------------------- */

void
CL_Ghoul_DrawMenuModel(void *instance, float x, float y, float time, int camerapart)
{
	if (!instance)
	{
		return;
	}

	if (!ghl_no_texture_stack)
	{
		ghl_no_texture_stack = Cvar_Get("ghl_no_texture_stack", "0", CVAR_ARCHIVE);
	}

	CLG_DrawMenu(instance, x, y, time, camerapart, ghl_no_texture_stack->value > 0.5f);
}

void
CL_Ghoul_DrawMenuModelLit(void *instance, float x, float y, float time, float light)
{
	if (!instance)
	{
		return;
	}

	if (!ghl_no_texture_stack)
	{
		ghl_no_texture_stack = Cvar_Get("ghl_no_texture_stack", "0", CVAR_ARCHIVE);
	}

	CLG_DrawMenuLit(instance, x, y, time, ghl_no_texture_stack->value > 0.5f, light);
}
