// SPDX-License-Identifier: GPL-2.0-or-later
// Automated Sentry Turret v1 by tevy (CC0), GL3 and GLES3. Local axes:
// muzzle, left, up. The screen and laser follow the pitch assembly.
#include "header/local.h"
typedef struct {
	vec3_t pivot, f, right, u, light;
	int ghost;
	qboolean patrol;
	float kick, flash;
	int blast;
} sentryPose_t;

/* Baked LOD0. ST01, two LE16 counts, 16-byte vertices, LE16 triangle
   indices. Validate once per map before taking any offsets from the file. */
static unsigned SentryWord(const byte *p) { return p[0] | (p[1] << 8); }

static qboolean
SentryMesh(const entity_t *e, const sentryPose_t *p, gl3fxstate_t *st)
{
	enum { NV = 15590, NI = 41388 };
	static byte mesh[16*NV + 2*NI];
	static gl3fxvtx_t posed[NV];
	static int sequence = -1;
	static qboolean valid;
	static gl3image_t *skin;
	const byte *indices = mesh + 16*NV;
	if (sequence != registration_sequence) {
		byte *file = NULL;
		int len = ri.FS_LoadFile("models/sentry/sentry.mesh", (void **)&file);
		sequence = registration_sequence;
		valid = file && len == (int)sizeof(mesh) + 8 && !memcmp(file, "ST01", 4) &&
		        SentryWord(file+4) == NV && SentryWord(file+6) == NI;
		if (valid) {
			memcpy(mesh, file+8, sizeof(mesh));
			for (int i = 0; i < NI; i++)
				if (SentryWord(indices + 2*i) >= NV) valid = false;
		}
		if (file) ri.FS_FreeFile(file);
		skin = GL3_FindImage("models/sentry/olive.jpg", it_skin);
		if (!valid || !skin) Com_Printf("Sentry: missing/invalid mesh or skin, using fallback\n");
	}
	if (!valid || !skin) return false;
	vec3_t yaw = {0, e->angles[YAW], 0}, f, right;
	AngleVectors(yaw, f, right, NULL);
	vec3_t base = {0, e->angles[ROLL], 0}, foot, side;
	if (p->patrol) AngleVectors(base, foot, side, NULL);
	for (int i = 0; i < NV; i++) {
		const byte *v = mesh + i*16;
		gl3fxvtx_t *out = &posed[i];
		const float scale = (32.0f / 1.4f) / 8192;
		float x = (int16_t)SentryWord(v) * scale, y = (int16_t)SentryWord(v+2) * scale;
		float z = (int16_t)SentryWord(v+4) * scale;
		/* Feet and cable stay on the floor; the yoke only turns in yaw. */
		if (v[13] == 2) {
			/* Slide the barrels into the shroud, not the sight or screen. */
			if (p->patrol && x > 19) x -= p->kick;
			VectorMA(p->pivot, x, p->f, out->pos);
			VectorMA(out->pos, -y, p->right, out->pos);
			VectorMA(out->pos, z, p->u, out->pos);
		} else if (v[13] == 1) {
			VectorMA(e->origin, x, f, out->pos);
			VectorMA(out->pos, -y, right, out->pos);
			out->pos[2] += z;
		} else if (p->patrol) {
			VectorMA(e->origin, x*.64f, foot, out->pos);
			VectorMA(out->pos, -y*.64f, side, out->pos);
			out->pos[2] += z;
		} else {
			VectorSet(out->pos, e->origin[0] + x*.64f, e->origin[1] + y*.64f, e->origin[2] + z);
		}
		out->st[0] = SentryWord(v+6) / 65535.0f;
		out->st[1] = SentryWord(v+8) / 65535.0f;
		if (p->patrol && !v[14]) {
			/* Joint normal, inverse scale for the compressed footprint. */
			const float *axis = v[13] == 2 ? p->f : v[13] ? f : foot;
			const float *r = v[13] == 2 ? p->right : v[13] ? right : side;
			vec3_t n;
			VectorScale(axis, (int8_t)v[10], n);
			VectorMA(n, -(int8_t)v[11], r, n);
			if (v[13] == 2) VectorMA(n, (int8_t)v[12], p->u, n);
			else n[2] = (int8_t)v[12] * (v[13] ? 1.f : .64f);
			out->aux[0] = n[0]; out->aux[1] = n[1]; out->rgba[3] = n[2];
			VectorCopy(p->light, out->rgba);
			if (v[13] == 2 && x > 16) {
				float hot = p->flash * (x-16) * .11f;
				out->rgba[0] += hot;
				out->rgba[1] += hot * .43f;
			}
			continue;
		}
		float shade = 1.12f + (.52f*(int8_t)v[12] - .18f*(int8_t)v[10] + .2f*(int8_t)v[11])/127;
		for (int k = 0; k < 3; k++) out->rgba[k] = p->light[k] * shade;
		out->rgba[3] = 1;
		if (p->ghost) {
			int tint = p->ghost == 201 ? 0x20ffbe : 0xff2615;
			for (int k = 0; k < 3; k++) out->rgba[k] = ((tint >> (16-8*k)) & 255) * (shade/300);
			out->rgba[3] = .25f;
		} else if (v[14]) {
			VectorSet(out->rgba, v[14] == 1 ? .12f : 1, v[14] == 1 ? 1 : .09f, .04f);
		}
	}
	/* The small emissive fittings have no UVs. Split at material changes
	   and keep every submitted chunk inside the shared FX buffer. */
	gl3fxvtx_t tri[768];
	if (p->patrol) st->texmode = 3;
	for (int i = 0; i < NI;) {
		unsigned first = SentryWord(indices + 2*i);
		st->texnum = p->ghost || mesh[first*16+14] ? 0 : skin->texnum;
		GL3_FX_SetState(st);
		int n = 0;
		do {
			for (int j = 0; j < 3; j++, i++)
				tri[n++] = posed[SentryWord(indices + 2*i)];
		} while (i < NI && n < 768 &&
		         (p->ghost || mesh[SentryWord(indices+2*i)*16+14] == mesh[first*16+14]));
		GL3_FX_Add(tri, n, GL_TRIANGLES);
	}
	st->texnum = 0;
	st->texmode = 0;
	GL3_FX_SetState(st);
	return true;
}

static void
SentryBox(const sentryPose_t *p, int rgb, float x, float y, float z, float w, float d, float h)
{
	/* Clockwise front faces (glCullFace(GL_FRONT)). Top, sides and underside
	   have separate values so the planes stay legible even on Low. */
	static const byte faces[6][4] = {{4,6,7,5}, {0,4,5,1}, {2,3,7,6}, {0,2,6,4}, {1,5,7,3}, {0,1,3,2}};
	static const float shade[6] = {1, .76f, .76f, .89f, .89f, .52f};
	if (p->ghost)
		rgb = p->ghost == 201 ? 0x21ffcd : 0xff3930;
	vec3_t v[8];
	for (int i = 0; i < 8; ++i) {
		VectorMA(p->pivot, x + (i & 1 ? w : -w) * .5f, p->f, v[i]);
		/* AngleVectors returns right; the mesh is in a right-handed basis. */
		VectorMA(v[i], -(y + (i & 2 ? d : -d) * .5f), p->right, v[i]);
		VectorMA(v[i], z + (i & 4 ? h : -h) * .5f, p->u, v[i]);
	}
	for (int i = 0; i < 6; ++i) {
		gl3fxvtx_t quad[4] = {0};
		for (int j = 0; j < 4; ++j) {
			VectorCopy(v[faces[i][j]], quad[j].pos);
			for (int k = 0; k < 3; ++k)
				quad[j].rgba[k] = ((rgb >> (16 - 8*k)) & 255) * (shade[i] / 255) * p->light[k];
			quad[j].rgba[3] = p->ghost ? .29f : 1;
		}
		GL3_FX_Add(quad, 4, GL_TRIANGLE_FAN);
	}
}

static void
SentryCounter(const sentryPose_t *p, int rounds)
{
	static const byte mask[] = {63,6,91,79,102,109,125,7,127,111};
	static const int dy[] = {0,-1,-1,0,1,1,0}, dz[] = {2,1,-1,-2,-1,1,0};
	int lit = rounds == 0 ? 0xff3020 : rounds <= 10 ? 0xffae26 : 0x56ffb1;
	SentryBox(p, 0x131b21, -9, 0, 1, 2, 17, 10);
	SentryBox(p, 0x030b0b, -10.1f, 0, 1, .3f, 15, 8);
	for (int i = -1; i <= 1; ++i, rounds /= 10) {
		for (int k = 0; k < 7; ++k) {
			if (!(mask[rounds % 10] & (1 << k)))
				continue;
			SentryBox(p, lit, -10.35f, i * 4.5f + dy[k] * 1.45f, 1 + dz[k] * 1.45f,
			          .15f, dy[k] ? .6f : 2.7f, dy[k] ? 2.55f : .6f);
		}
	}
}

static void
SentryFallback(const entity_t *e, sentryPose_t p)
{
	const int steel = 0x515c66, black = 0x20262b, plate = 0x919580, stripe = 0xffaa2d;
	vec3_t a = {0,0,0};
	/* Fixed feet, braced legs and a central bearing. */
	for (int i = 0; i < 3; ++i) {
		a[YAW] = i * 120 + (p.patrol ? e->angles[ROLL] : 0);
		a[PITCH] = 0;
		AngleVectors(a, p.f, p.right, p.u);
		SentryBox(&p, black, 12, 0, -31, 6, 5, 2);
		SentryBox(&p, steel, 12, 0, -29.5f, 4, 3, 1);
		a[PITCH] = 57;
		AngleVectors(a, p.f, p.right, p.u);
		SentryBox(&p, steel, 21.4f, 0, -6, 18, 2.4f, 2.4f);
		SentryBox(&p, black, 24, 0, -6, 5, 3, 3);
		SentryBox(&p, stripe, 25.5f, 0, -6, .8f, 3.1f, 3.1f);
	}
	VectorClear(a);
	AngleVectors(a, p.f, p.right, p.u);
	SentryBox(&p, black, 0, 0, -14, 9, 9, 4);
	SentryBox(&p, steel, 0, 0, -9, 6, 6, 7);
	SentryBox(&p, stripe, 0, 0, -10, 6.2f, 6.2f, 1);
	VectorCopy(e->angles, a);
	if (p.patrol) a[ROLL] = 0;
	AngleVectors(a, p.f, p.right, p.u);
	SentryBox(&p, black, 0, 0, -5, 13, 14, 4);
	SentryBox(&p, plate, 0, 0, 1, 17, 12, 9);
	SentryBox(&p, steel, 2, 0, 6, 13, 8, 1.5f);
	SentryBox(&p, black, 6, 0, 0, 7, 13, 7);
	SentryBox(&p, steel, 12, 0, 0, 9, 4, 4);
	SentryBox(&p, black, 19, 0, 0, 8, 2.5f, 2.5f);
	SentryBox(&p, steel, 22, 0, 0, 3, 3.5f, 3.5f);
	SentryBox(&p, black, 23.6f, 0, 0, .3f, 2, 2);
	SentryBox(&p, black, -1, -8, -2, 9, 5, 12);
	SentryBox(&p, plate, -1, -8, -2, 9.3f, 5.2f, 8);
	for (int i = 0; i < 5; ++i)
		SentryBox(&p, black, -5 + i*1.45f, 0, 2, .8f, 12.3f, 4);
	SentryBox(&p, black, 4, 0, 7, 6, 5, 2);
	SentryBox(&p, 0xff3720, 7.1f, 0, 7, .4f, 3, 1);
}

/* Soft disc, zero contribution along its perimeter. */
static void
SentryDisc(const vec3_t at, const vec3_t a, const vec3_t b, float radius,
           float red, float green, float blue, float alpha)
{
	gl3fxvtx_t v[14] = {0};
	VectorCopy(at, v[0].pos);
	VectorSet(v[0].rgba, red, green, blue);
	v[0].rgba[3] = alpha;
	for (int k = 0; k <= 12; k++) {
		float angle = k * (2.f * M_PI / 12.f);
		VectorMA(at, radius*cosf(angle), a, v[k+1].pos);
		VectorMA(v[k+1].pos, radius*sinf(angle), b, v[k+1].pos);
	}
	GL3_FX_Add(v, 14, GL_TRIANGLE_FAN);
}

/* A hot jet and radial brake ports. The pattern varies per round, not per draw. */
static void
SentryBlast(const sentryPose_t *p, const vec3_t start, float room)
{
	vec3_t center, axis, across, eye;
	float f = p->flash;
	VectorSubtract(r_newrefdef.vieworg, start, eye);
	SentryDisc(start, vright, vup, 11, .65f*f, .21f*f, .045f*f, 0);
	SentryDisc(start, vright, vup, 3, 2*f, 1.7f*f, .96f*f, 0);
	for (int i = 0; i < 5; i++) {
		float a = p->blast * 2.4f + i * 1.57f;
		float len = i ? 6 + 3*sinf(a*3) : 16 + 3*cosf(a);
		VectorScale(p->f, i ? .34f : 1, axis);
		if (i) {
			VectorMA(axis, cosf(a), p->right, axis);
			VectorMA(axis, sinf(a), p->u, axis);
		}
		CrossProduct(axis, eye, across);
		if (VectorNormalize(across) == 0) continue;
		VectorScale(axis, .5f * fminf(room, len * (.4f + .6f*f)), axis);
		VectorAdd(start, axis, center);
		VectorScale(across, i ? 1.45f : 3.2f, across);
		SentryDisc(center, axis, across, 1, 1.55f*f, .5f*f, .055f*f, 0);
		VectorScale(across, .36f, across);
		SentryDisc(center, axis, across, 1, 1.7f*f, 1.33f*f, .73f*f, 0);
	}
}

static void
SentryBeam(const sentryPose_t *p, float muzzle, float reach, float offset, gl3fxstate_t *st)
{
	vec3_t start, end, eye, dir, side;
	VectorMA(p->pivot, muzzle, p->f, start);
	VectorMA(start, offset, p->right, start);
	VectorMA(p->pivot, reach, p->f, end);
	st->blend = 2;
	st->culling = st->depthwrite = false;
	GL3_FX_SetState(st);
	if (reach > muzzle) {
		VectorSubtract(end, start, dir);
		VectorSubtract(r_newrefdef.vieworg, start, eye);
		CrossProduct(dir, eye, side);
		if (VectorNormalize(side) == 0) VectorCopy(vright, side);
		/* Camera-facing core and soft shoulders; grow the far end to
		   keep the beam from dropping below pixel width. */
		float w0 = fmaxf(.16f, VectorLength(eye)*.0026f);
		VectorSubtract(r_newrefdef.vieworg, end, eye);
		float w1 = fmaxf(.16f, VectorLength(eye)*.0026f);
		static const float profile[] = {-4,-1,0,1,4}, power[] = {0,.15f,1,.15f,0};
		for (int k = 0; k < 4; k++) {
			gl3fxvtx_t v[4] = {0};
			for (int i = 0; i < 4; i++) {
				int j = k + (i >= 2);
				if (i == 1 || i == 2) VectorMA(end, profile[j]*w1, side, v[i].pos);
				else VectorMA(start, profile[j]*w0, side, v[i].pos);
				VectorSet(v[i].rgba, power[j]*1.35f, power[j]*.075f, power[j]*.033f);
			}
			GL3_FX_Add(v, 4, GL_TRIANGLE_FAN);
		}
		SentryDisc(start, vright, vup, 1.4f, 1,.08f,.02f,0);
		if (reach < 768) { /* No floating dot at the patrol range limit. */
			VectorMA(end, -.6f, p->f, end);
			float size = fmaxf(1.f, w1*2.2f);
			SentryDisc(end, vright, vup, size*3, .65f,.018f,.008f,0);
			SentryDisc(end, vright, vup, size, 1.8f,.68f,.38f,0);
		}
	}
	if (p->blast && p->flash > 0) {
		SentryBlast(p, start, fmaxf(0, reach - muzzle));
	} else if (p->flash > 0) {
		float f = p->flash;
		VectorMA(start, 1.5f, p->f, start);
		SentryDisc(start, vright, vup, 9*f, 1.2f*f,.44f*f,.06f*f,0);
		SentryDisc(start, vright, vup, 3*f, 2*f,1.7f*f,1.1f*f,0);
	}
}

/* Revolve the case profile (axis, radius, brightness) from head to hollow lip.
   The moving highlight makes the tumble visible even in a dark corner. */
static void
GL3_DrawBrass(const entity_t *e)
{
	static const float profile[][3] = {
		{-1,0,.75f}, {-1,.49f,1.15f}, {-.87f,.49f,.42f}, {-.82f,.39f,.55f},
		{-.70f,.46f,1}, {.98f,.44f,1.25f}, {.98f,.35f,.14f}, {.72f,0,0}
	};
	vec3_t axis, right, up, halfDir, radial[2];
	gl3fxstate_t st;
	GL3_FX_DefaultState(&st);
	st.alphatest = false;
	st.depthwrite = true;
	st.blend = 0;
	GL3_FX_SetState(&st);
	AngleVectors(e->angles, axis, right, up);
	VectorSubtract(r_newrefdef.vieworg, e->origin, halfDir);
	VectorNormalize(halfDir);
	halfDir[2] += 1;
	VectorNormalize(halfDir);
	VectorCopy(right, radial[0]);
	for (int i = 1; i <= 8; ++i) {
		vec3_t normal;
		float a = i * (M_PI / 4);
		VectorScale(right, cosf(a), radial[1]);
		VectorMA(radial[1], sinf(a), up, radial[1]);
		VectorAdd(radial[0], radial[1], normal);
		VectorNormalize(normal);
		float glint = powf(fmaxf(0, DotProduct(normal, halfDir)), 12);
		for (int j = 0; j < 7; ++j) {
			gl3fxvtx_t q[4] = {0};
			float k = (.72f + .30f * normal[2] + .70f * glint) * profile[j][2];
			for (int v = 0; v < 4; ++v) {
				const float *p = profile[j + (v == 1 || v == 2)];
				VectorMA(e->origin, e->alpha * p[0], axis, q[v].pos);
				VectorMA(q[v].pos, e->alpha * p[1], radial[v / 2], q[v].pos);
				VectorSet(q[v].rgba, k, .72f * k, (.26f + .22f * glint) * k);
				q[v].rgba[3] = 1;
			}
			GL3_FX_Add(q, 4, GL_TRIANGLE_FAN);
		}
		VectorCopy(radial[1], radial[0]);
	}
}

static void
GL3_DrawSentry(const entity_t *e)
{
	sentryPose_t p;
	VectorCopy(e->origin, p.pivot);
	p.pivot[2] += 32;
	p.ghost = e->frame > 200 ? e->frame : 0;
	p.patrol = !p.ghost && (e->skinnum & 4096);
	p.blast = p.patrol && (e->skinnum & 8192) ? e->frame + 1 : 0;
	p.kick = p.flash = 0;
	vec3_t aim;
	VectorCopy(e->angles, aim);
	if (p.patrol) {
		aim[ROLL] = 0;
		if (e->skinnum & 2048) {
			/* One 100 ms shot note: quick stroke, slower spring return. */
			float t = 1 - e->backlerp;
			p.kick = 2.3f * fminf(5*t, 1.25f*e->backlerp);
			p.flash = p.blast ? fminf(1, fmaxf(0, 1.45f - 2*t)) : fmaxf(0, 1 - 1.8f*t);
		}
	}
	AngleVectors(aim, p.f, p.right, p.u);
	gl3fxstate_t st;
	GL3_FX_DefaultState(&st);
	st.alphatest = false;
	st.culling = true;
	st.blend = p.ghost ? 1 : 0;
	st.depthwrite = !p.ghost;
	GL3_FX_SetState(&st);
	VectorSet(p.light, 1, 1, 1);
	if (!p.ghost) {
		GL3_SoF_LightPoint(p.pivot, p.light, 255);
		for (int i = 0; i < 3; ++i)
			p.light[i] = .47f + .55f * fminf(1.4f, p.light[i]);
	}
	qboolean model = SentryMesh(e, &p, &st);
	if (!model) SentryFallback(e, p);
	float muzzle = model ? 31.6f : 24;
	VectorSet(p.light, 1, 1, 1);
	if (p.ghost) {
		SentryBox(&p, 0, -9, 0, 1, 2, 17, 10);
		SentryBox(&p, 0, 34, 0, 0, 20, .6f, .6f);
		return;
	}
	SentryCounter(&p, e->frame);
	float reach = e->skinnum & 2047;
	if (p.patrol) {
		vec3_t floor = {e->origin[0], e->origin[1], e->origin[2]+.16f};
		const vec3_t x = {1,0,0}, y = {0,1,0};
		st.blend = 1;
		st.culling = st.depthwrite = false;
		GL3_FX_SetState(&st);
		SentryDisc(floor, x, y, 20, 0,0,0,.57f);
		SentryBeam(&p, model ? muzzle-p.kick : muzzle, reach, model ? .91f : 0, &st);
		return;
	}
	if (reach > muzzle) {
		SentryBox(&p, 0xff1811, (reach + muzzle) / 2, 0, 0, reach - muzzle, .6f, .6f);
		SentryBox(&p, 0xff6132, reach - .5f, 0, 0, 1, 1, 1);
	}
	if (e->skinnum & 2048) {
		float flash = 1 + (e->frame % 3);
		SentryBox(&p, 0xffb134, muzzle + flash, 0, 0, 2 * flash, 3, 3);
		SentryBox(&p, 0xfff4ba, muzzle + 1, 0, 0, 2, flash * 2, flash * 2);
	}
}
