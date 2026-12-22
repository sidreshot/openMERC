// SPDX-License-Identifier: GPL-2.0-or-later
#include "header/local.h"

// Static Survival props. AR01: LE32 vertex/index counts, 12-byte vertices
// (signed 8.8 XYZ, UNORM16 UV, baked light / 128, pad), LE16 indices.
static unsigned
ArmoryWord(const byte *p)
{
	return p[0] | (p[1] << 8);
}

static float
CargoEase(float x)
{
	x = fminf(1, fmaxf(0, x));
	return x*x*(3 - 2*x);
}

/* The pinned glTF in tools/cargo_case.py is ordered lid, body, latch.
 * Always rotate from the closed mesh: a second pass must give the same pose. */
static void
DrawSpentCargo(const gl3fxvtx_t *box, int count, const vec3_t origin, float ticks, float alpha)
{
	enum { LID = 2076, LATCH = 1128 };
	static gl3fxvtx_t moving[LID + LATCH];
	float release = 0.68f * CargoEase(ticks / 1.5f);
	float angle = 1.86f * CargoEase((ticks - 1) / 5) - 0.09f * CargoEase((ticks - 6) / 2);
	float s = sinf(angle), c = cosf(angle), ls = sinf(release), lc = cosf(release);
	for (int i = 0; i < LID + LATCH; ++i) {
		gl3fxvtx_t *v = &moving[i];
		*v = box[i < LID ? i : count - LATCH + (i - LID)];
		float y = v->pos[1] - origin[1], z = v->pos[2] - origin[2];
		if (i >= LID) {
			float dy = y + 11.4f, dz = z - 8.2f;
			y = -11.4f + lc*dy + ls*dz;
			z = 8.2f - ls*dy + lc*dz;
		}
		/* Rear hinge parallel to X, in case-local coordinates. */
		v->pos[1] = origin[1] + 17.6f + c*(y - 17.6f) + s*(z - 7);
		v->pos[2] = origin[2] + 7 - s*(y - 17.6f) + c*(z - 7);
		v->rgba[3] = alpha;
	}
	GL3_FX_Add(moving, LID + LATCH, GL_TRIANGLES);
	/* FX_Add copies the vertices, so reuse the scratch space during fade. */
	for (int i = LID; i < count - LATCH; i += LID + LATCH) {
		int n = count - LATCH - i;
		if (n > LID + LATCH) n = LID + LATCH;
		if (alpha < 1) {
			memcpy(moving, box + i, n * sizeof(*moving));
			for (int j = 0; j < n; ++j) moving[j].rgba[3] = alpha;
		}
		GL3_FX_Add(alpha < 1 ? moving : box + i, n, GL_TRIANGLES);
	}
}

static qboolean
GL3_DrawSurvivalMesh(const entity_t *e, qboolean cargo)
{
	enum { RACK_INDICES = 45900, CASE_INDICES = 19728 };
	static gl3fxvtx_t rack[RACK_INDICES], box[CASE_INDICES];
	static struct mesh_cache {
		int sequence;
		gl3image_t *skin;
		vec3_t origin;
	} caches[2] = {{.sequence = -1}, {.sequence = -1}};
	struct mesh_cache *cache = &caches[cargo ? 1 : 0];
	gl3fxvtx_t *triangles = cargo ? box : rack;
	const int NV = cargo ? 4686 : 20885, NI = cargo ? CASE_INDICES : RACK_INDICES;
	float *origin = cache->origin;
	vec3_t mins = {-32, cargo ? -19.f : -13.f, cargo ? -9.f : 0.f};
	vec3_t maxs = {32, cargo ? 19.f : 13.f, cargo ? 9.f : 64.f};
	qboolean spent = cargo && (e->flags & RF_OM_ARMORY);
	if (spent) {
		maxs[1] = 35;
		maxs[2] = 48;
	}
	VectorAdd(e->origin, mins, mins);
	VectorAdd(e->origin, maxs, maxs);
	if (!r_nocull->value && R_CullBox(mins, maxs, frustum))
		return true;

	// One stationary marker per map. Expand the index stream only at registration.
	if (cache->sequence != registration_sequence) {
		byte *file = NULL;
		int len = ri.FS_LoadFile(cargo ? "models/cargo/case.mesh" : "models/armory/rack.mesh", (void **)&file);
		qboolean valid = file && len == 12 + 12*NV + 2*NI && !memcmp(file, "AR01", 4) &&
		                 ArmoryWord(file+4) == NV && !ArmoryWord(file+6) &&
		                 ArmoryWord(file+8) == NI && !ArmoryWord(file+10);
		cache->sequence = registration_sequence;
		VectorCopy(e->origin, origin);
		for (int i = 0; valid && i < NI; i++) {
			unsigned index = ArmoryWord(file + 12 + 12*NV + 2*i);
			if (index >= NV) {
				valid = false;
				break;
			}
			const byte *v = file + 12 + 12*index;
			gl3fxvtx_t *out = &triangles[i];
			for (int k = 0; k < 3; k++) {
				out->pos[k] = origin[k] + (int16_t)ArmoryWord(v+2*k) / 256.0f;
				out->rgba[k] = v[10] / 128.0f;
			}
			out->rgba[3] = 1;
			out->st[0] = ArmoryWord(v+6) / 65535.0f;
			out->st[1] = ArmoryWord(v+8) / 65535.0f;
		}
		if (file) ri.FS_FreeFile(file);
		cache->skin = valid ? GL3_FindImage(cargo ? "models/cargo/atlas.jpg" : "models/armory/atlas.jpg", it_skin) : NULL;
		if (!cache->skin) Com_Printf("%s: missing or invalid mesh/texture\n", cargo ? "Cargo" : "Armory");
		else if (cargo) Com_DPrintf("Cargo: loaded %d triangles\n", NI / 3);
	}
	if (!cache->skin) return false;
	if (!VectorCompare(origin, e->origin)) {
		vec3_t delta;
		VectorSubtract(e->origin, origin, delta);
		for (int i = 0; i < NI; i++)
			VectorAdd(triangles[i].pos, delta, triangles[i].pos);
		VectorCopy(e->origin, origin);
	}
	gl3fxstate_t st;
	GL3_FX_DefaultState(&st);
	st.alphatest = false;
	st.culling = true;
	st.blend = 0;
	st.depthwrite = true;
	st.texnum = cache->skin->texnum;
	if (spent) {
		float ticks = e->frame - (e->frame - e->oldframe) * e->backlerp;
		float alpha = 1 - CargoEase((ticks - 14) / 4);
		st.blend = alpha < 1;
		GL3_FX_SetState(&st);
		DrawSpentCargo(box, CASE_INDICES, origin, ticks, alpha);
		return true;
	}
	GL3_FX_SetState(&st);
	const int chunk = MAX_FX_VERTS / 3 * 3;
	for (int i = 0; i < NI; i += chunk)
		GL3_FX_Add(triangles+i, NI-i < chunk ? NI-i : chunk, GL_TRIANGLES);
	return true;
}
