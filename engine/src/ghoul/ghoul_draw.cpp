// SPDX-License-Identifier: GPL-2.0-or-later
// OpenMerc Ghoul model system - drawing instances through the renderer's GL table (instance method 41):
// traversal, culling, posed geometry, materials, software and OpenGL lighting, model lights, world-light
// fading, billboards, blob and projected shadows, statistics.
// Implements: SPEC-012 sections 4 (pose evaluation of vertices, normals, UVs, material tracks) and 8 (drawing),
//             SPEC-411 sections 6-7 (lighting inside the Ghoul drawer, shadows), SPEC-AMEND-002 items 3.1, 5.1-5.3,
//             SPEC-011 (render-parameter block, render cull); SPEC-AMEND-005 I3.7 (software specular colour and
//             pass state), I3.8 (projected shadow mask placement)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "ghoul_gl.h"
#include "ghoul_internal.h"
#include "ghoul_zmotion.h"

namespace ghoul {

extern int g_drawRole;

// ------------------------------------------------------------------ posed geometry (SPEC-012 section 4)

static void EvalGeometryPair(const GhbFile &f, const FramePair &fp, std::vector<float> &apos,
	std::vector<float> &anorm, std::vector<float> &atex);

// openMERC: a transition (fp.k > 0) mixes the old pose's geometry in
void EvalGeometry(const GhbFile &f, const FramePair &fp, std::vector<float> &apos, std::vector<float> &anorm,
	std::vector<float> &atex)
{
	EvalGeometryPair(f, fp, apos, anorm, atex);
	if (fp.k <= 0.0f)
		return;
	static thread_local std::vector<float> p2, n2, t2;
	EvalGeometryPair(f, fp.Second(), p2, n2, t2);
	float k = fp.k;
	for (size_t i = 0; i < apos.size() && i < p2.size(); i++)
		apos[i] += (p2[i] - apos[i]) * k;
	for (size_t i = 0; i < anorm.size() && i < n2.size(); i++)
		anorm[i] += (n2[i] - anorm[i]) * k;
	for (size_t i = 0; i < atex.size() && i < t2.size(); i++)
		atex[i] += (t2[i] - atex[i]) * k;
}

static void EvalGeometryPair(const GhbFile &f, const FramePair &fp, std::vector<float> &apos,
	std::vector<float> &anorm, std::vector<float> &atex)
{
	const GhbGeometry &g = f.geo;
	apos.resize(g.nApos * 3);
	anorm.resize(g.nAnorm * 3);
	atex.resize(g.nAtex * 2);
	if (g.nApos)
	{
		f.AnimPositions(fp.a, apos.data());
		if (fp.a != fp.b && fp.w < 1.0f)
		{
			std::vector<float> b(apos.size());
			f.AnimPositions(fp.b, b.data());
			for (size_t i = 0; i < apos.size(); i++)
				apos[i] = fp.w * apos[i] + (1.0f - fp.w) * b[i];
		}
	}
	if (g.nAnorm)
	{
		f.AnimNormals(fp.a, anorm.data());
		if (fp.a != fp.b && fp.w < 1.0f)
		{
			std::vector<float> b(anorm.size());
			f.AnimNormals(fp.b, b.data());
			for (size_t i = 0; i < anorm.size(); i++)
				anorm[i] = fp.w * anorm[i] + (1.0f - fp.w) * b[i]; // not renormalised
		}
	}
	if (g.nAtex)
	{
		f.AnimTexCoords(fp.a, atex.data());
		if (fp.a != fp.b && fp.w < 1.0f)
		{
			std::vector<float> b(atex.size());
			f.AnimTexCoords(fp.b, b.data());
			for (size_t i = 0; i < atex.size(); i++)
				atex[i] = fp.w * atex[i] + (1.0f - fp.w) * b[i];
		}
	}
}

template <class T> static T Blend(const Track<T> &t, const FramePair &fp)
{
	if (t.constant || t.v.size() <= 1)
		return t.v[0];
	const T &a = t.At(fp.a), &b = t.At(fp.b);
	T v = b + (a - b) * fp.w;
	if (fp.k > 0.0f)
	{
		const T &c = t.At(fp.c), &e = t.At(fp.d);
		T o = e + (c - e) * fp.w2;
		v = v + (o - v) * fp.k;
	}
	return v;
}
static float BlendF(const Track<float> &t, const FramePair &fp)
{
	if (t.constant || t.v.size() <= 1)
		return t.v[0];
	float v = t.At(fp.b) + (t.At(fp.a) - t.At(fp.b)) * fp.w;
	if (fp.k > 0.0f)
		v += (t.At(fp.d) + (t.At(fp.c) - t.At(fp.d)) * fp.w2 - v) * fp.k;
	return v;
}

// ------------------------------------------------------------------ lights

namespace {

enum LightKind
{
	kPoint,       // world / dynamic light: point-light falloff with radius cut-off
	kDirectional, // fast light or probe wrap light
	kWrap,
	kModelOmni
};

struct ActiveLight
{
	LightKind kind;
	Vec3 pos;    // model space (point lights)
	Vec3 dir;    // model space unit vector towards the light (directional)
	Vec3 color;
	float radius = 0, start = 0, end = 0, mult = 1;
	bool world = false;
};

float ClampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct DrawCtx
{
	GhoulRenderParams *P;
	const GhoulGLTable *g;
	System *sys;
	bool shadowOnly;
	float time;
	// shadow mask (mode 2)
	bool wantMask = false;
	uint8_t mask[64 * 64];
	int mx0 = 64, my0 = 64, mx1 = -1, my1 = -1;
	Vec3 shadowOrigin, shadowDir, shadowU, shadowV; // SPEC-AMEND-005 I3.8: origin, a, X, Y of the mask basis
	float shadowScale = 1, groundZ = 0;
	bool shadowValid = false;
	// I1c: SPEC-AMEND-006 I1c.3 - the world-flag-0 light nodes of the whole hierarchy, collected before
	// anything is drawn (positions in world space), shared by every instance of this draw call; and the
	// instances the gather pass visited
	std::vector<ActiveLight> shared;
	std::vector<const Inst *> gathered;
};

} // namespace

// SPEC-411 section 6.3: per-instance world-light states (fading)
static void GatherWorldLights(Inst *in, DrawCtx &c, const Vec3 &entityOrigin, int maxL, int ownCount,
	std::vector<ActiveLight> &out, const Matrix4 &worldToModel, bool fast)
{
	std::vector<const LightRecord *> cand;
	in->sys->world.Query(entityOrigin, cand);
	RenderCache &rc = in->rc;
	float now = c.time, T = G().gs.lightSmooth;
	// OpenMerc: the lights are found by distance only and lit a model through walls. With a world trace in the
	// render parameters, a light reaches the model only when the ray from just off the lamp to the model's middle
	// or a point 36 units above it is clear; the answers are kept until the model moves 8 units or half a second
	// passes (doors). A light that stops reaching fades out as one out of range does.
	if (c.P->worldTrace && !cand.empty())
	{
		if (Length(entityOrigin - rc.occOrigin) > 8.0f || now - rc.occTime > 0.5f || now < rc.occTime)
		{
			rc.occ.clear();
			rc.occOrigin = entityOrigin;
			rc.occTime = now;
		}
		std::vector<const LightRecord *> reach;
		for (size_t i = 0; i < cand.size() && (int)reach.size() < 2 * maxL; i++)
		{
			int known = -1;
			for (auto &o : rc.occ)
				if (o.first == cand[i])
					known = o.second ? 1 : 0;
			if (known < 0)
			{
				known = 0;
				for (int k = 0; k < 2 && !known; k++)
				{
					Vec3 to = entityOrigin + Vec3(0, 0, k ? 40.0f : 4.0f), lo(cand[i]->origin);
					Vec3 d = to - lo;
					float len = Length(d);
					if (len < 8.0f)
					{
						known = 1;
						break;
					}
					float s[3], e[3];
					(lo + d * (4.0f / len)).Store(s);
					to.Store(e);
					float f = c.P->worldTrace(s, e);
					// starting in solid (a lamp inside its fixture) counts as reaching: the original rule
					known = (f < 0.0f || f >= 0.97f || (1.0f - f) * len < 8.0f) ? 1 : 0;
				}
				rc.occ.push_back(std::make_pair(cand[i], known != 0));
			}
			if (known)
				reach.push_back(cand[i]);
		}
		cand.swap(reach);
	}
	auto contribute = [&](const LightRecord &l, float level) {
		ActiveLight a;
		Vec3 col = Vec3(l.color) * level;
		if (Length(col) < 0.01f)
			return;
		a.color = col;
		a.radius = l.radius;
		a.world = true;
		if (fast)
		{
			Vec3 d = Vec3(l.origin) - entityOrigin;
			float dist = Length(d);
			if (dist > l.radius || dist <= 0.0f)
				return;
			float h = dist <= 0.75f * l.radius ? 1.0f : (l.radius - dist) / (0.25f * l.radius);
			a.kind = kDirectional;
			a.dir = Normalize(XformVector(d * (1.0f / dist), worldToModel));
			a.color = col * h;
		}
		else
		{
			a.kind = kPoint;
			a.pos = XformPoint(Vec3(l.origin), worldToModel);
		}
		out.push_back(a);
	};
	bool immediate = T <= 0.0f || !rc.valid;
	if (immediate)
	{
		rc.lights.clear();
		for (size_t i = 0; i < cand.size() && (int)i < maxL; i++)
		{
			LightState s;
			s.key = cand[i];
			s.light = *cand[i];
			s.phase = 1;
			s.start = now;
			rc.lights.push_back(s);
			contribute(*cand[i], 1.0f);
		}
		return;
	}
	for (auto &s : rc.lights)
	{
		s.seen = false;
		s.contributed = false;
		s.fresh = false;
	}
	int count = ownCount;
	for (size_t i = 0; i < cand.size() && (int)i < 2 * maxL; i++)
	{
		LightState *s = nullptr;
		for (auto &x : rc.lights)
			if (x.key == cand[i])
				s = &x;
		if (!s)
		{
			LightState n;
			n.key = cand[i];
			n.light = *cand[i];
			n.phase = 0;
			n.start = now;
			n.fresh = true;
			n.seen = true;
			rc.lights.push_back(n);
			continue;
		}
		s->seen = true;
		if (s->phase == 2)
		{
			s->phase = 0;
			s->start = 2 * s->start + T - now;
		}
		float e = now - s->start;
		if (s->phase == 0 && e > T)
			s->phase = 1;
		if ((s->phase == 1 || (s->phase == 0 && e > 0)) && count < maxL)
		{
			contribute(s->light, s->phase == 1 ? 1.0f : e / T);
			s->contributed = true;
			count++;
		}
	}
	for (auto &s : rc.lights)
		if (!s.seen && s.phase != 2)
		{
			s.start = s.phase == 1 ? now : 2 * s.start + T - now;
			s.phase = 2;
		}
	for (auto it = rc.lights.begin(); it != rc.lights.end();)
	{
		LightState &s = *it;
		if (s.phase == 2)
		{
			float e = now - s.start;
			float f = e > 0 ? 1.0f - e / T : 1.0f;
			if (e > 0 && (f < 0 || f > 1 || Dot(Vec3(s.light.color) * f, Vec3(s.light.color) * f) < 0.2f))
			{
				it = rc.lights.erase(it);
				continue;
			}
			if (count < maxL + 2)
			{
				contribute(s.light, f);
				s.contributed = true;
				count++;
			}
		}
		if (!s.contributed && !s.fresh)
		{
			it = rc.lights.erase(it);
			continue;
		}
		++it;
	}
	while (rc.lights.size() > 32)
		rc.lights.erase(rc.lights.begin());
}

// software vertex lighting (SPEC-012 lighting, SPEC-411 section 6)
static Vec3 LightVertex(const Vec3 &p, const Vec3 &n, const Vec3 &ambient, const std::vector<ActiveLight> &lights,
	bool spec, const Vec3 &viewer, float expo, float level, const Vec3 &specColor, Vec3 &specOut)
{
	Vec3 c = ambient;
	specOut = Vec3();
	Vec3 rv;
	if (spec)
	{
		Vec3 v = Normalize(viewer - p);
		rv = n * (2.0f * Dot(n, v)) - v; // reflection of the vertex->viewer vector about n
	}
	for (const ActiveLight &l : lights)
	{
		switch (l.kind)
		{
		case kPoint:
		{
			Vec3 d = l.pos - p;
			float q = Dot(d, d), nd = Dot(n, d);
			if (nd < 0 || q < 1.0f || q > l.radius * l.radius)
				break;
			float R2 = l.radius * l.radius;
			float gfac = q <= 0.5625f * R2 ? 1.0f : 4.0f * (R2 - q) / R2;
			float dist = std::sqrt(q);
			c += l.color * (nd / dist * gfac);
			if (spec)
			{
				float s = Dot(d, rv) / dist;
				if (s > 0)
				{
					float k = std::pow(s, expo) * level;
					specOut += Vec3(l.color.x * specColor.x, l.color.y * specColor.y, l.color.z * specColor.z) * k;
				}
			}
			break;
		}
		case kDirectional:
		{
			float nl = Dot(n, l.dir);
			if (nl < 0)
				break;
			c += l.color * nl;
			if (spec && Dot(l.dir, rv) > 0)
			{
				float k = std::pow(Dot(l.dir, rv), expo) * level;
				specOut += Vec3(l.color.x * specColor.x, l.color.y * specColor.y, l.color.z * specColor.z) * k;
			}
			break;
		}
		case kWrap:
		{
			c += l.color * (0.75f * (Dot(n, l.dir) + 0.5f));
			if (spec)
			{
				Vec3 v = l.pos - p;
				float lv = Length(v);
				if (lv >= 1.0f && Dot(n, v) >= 0)
				{
					float s = Dot(v, rv) / lv;
					if (s > 0)
					{
						float k = 2.0f * std::pow(s, expo) * level;
						specOut += Vec3(l.color.x * specColor.x, l.color.y * specColor.y, l.color.z * specColor.z) * k;
					}
				}
			}
			break;
		}
		case kModelOmni:
		{
			Vec3 d = l.pos - p;
			float dist = Length(d), nd = Dot(n, d);
			if (dist > l.end || dist < 1.0f || nd < 0)
				break;
			float fall = dist <= l.start ? 1.0f : (l.end - dist) / std::max(l.end - l.start, 1e-6f);
			c += l.color * (nd / dist * l.mult * fall);
			if (spec)
			{
				float s = Dot(d, rv) / dist;
				if (s > 0)
				{
					float k = std::pow(s, expo) * level * l.mult;
					specOut += Vec3(l.color.x * specColor.x, l.color.y * specColor.y, l.color.z * specColor.z) * k;
				}
			}
			break;
		}
		}
	}
	return c;
}

// ------------------------------------------------------------------ shadow mask

// SPEC-AMEND-005 I3.8: orthographic projection onto the plane through the origin perpendicular to the light axis:
// u = trunc(k (p - origin).X), v = trunc(k (p - origin).Y), clamped to -30...29, texel (u + 32, v + 32); the touched
// rectangle is kept in texel coordinates
static void Stamp(DrawCtx &c, const Vec3 &w)
{
	Vec3 d = w - c.shadowOrigin;
	int x = (int)(Dot(d, c.shadowU) * c.shadowScale), y = (int)(Dot(d, c.shadowV) * c.shadowScale);
	x = x < -30 ? -30 : (x > 29 ? 29 : x);
	y = y < -30 ? -30 : (y > 29 ? 29 : y);
	x += 32;
	y += 32;
	c.mask[y * 64 + x] = 255;
	c.mx0 = std::min(c.mx0, x);
	c.my0 = std::min(c.my0, y);
	c.mx1 = std::max(c.mx1, x);
	c.my1 = std::max(c.my1, y);
}

static void StampTriangle(DrawCtx &c, const Vec3 &a, const Vec3 &b, const Vec3 &d)
{
	Stamp(c, a);
	Stamp(c, b);
	Stamp(c, d);
	Stamp(c, (a + b + d) * (1.0f / 3.0f));
	Stamp(c, (a + b) * 0.5f);
	Stamp(c, (b + d) * 0.5f);
	Stamp(c, (d + a) * 0.5f);
	Stamp(c, (a * 2.0f + b + d) * 0.25f);
	Stamp(c, (b * 2.0f + a + d) * 0.25f);
	Stamp(c, (d * 2.0f + a + b) * 0.25f);
}

// ------------------------------------------------------------------ meshes of one level

static void GlMatrix(const GhoulGLTable *g, const Matrix4 &m) { g->MultMatrixf(&m.m[0][0]); }
// GFX-modern bloom: tell the renderer how much the next primitive is a light source (gl::OM_BLOOM_SOURCE)
static void BloomSource(const GhoulGLTable *g, float w)
{
	if (w > 0.0f)
	{
		float v[4] = {w, 0.0f, 0.0f, 0.0f};
		g->Materialfv(gl::FRONT_AND_BACK, gl::OM_BLOOM_SOURCE, v);
	}
}

extern "C" void OMGhoul_SetInfectedGait(void *inst, int gait, int debug, float lowStep, float runTime, int motion,
                                      int launch, int plantClock, int claws, int weight, int coil, int strikeClock, int pushOff,
                                      int upright, int armDrive, int zActor, float bank, int zLegs, int zWalk, int zRung, int zCombo,
                                      float (*grip)(const float *, const float *, float *), int zLimp, int zLimpClock, int zOutrigger,
                                      float (*ledge)(const float *, const float *, float *), int zVault,
                                      int (*sole)(const float *, float *), int zSettle, int zClimbClock, int zRelease, int zFollow,
                                      float guardTime, int zFlinch, int zRush, int zAccent, int zRebound, float chestTime, int zCommit, int zNod, int zTilt)
{
	if (Inst *in = static_cast<Inst *>(inst)) {
		in->infectedGait = gait;
		in->infectedMotion = motion;
		in->infectedLaunch = launch != 0;
		in->infectedPlantClock = plantClock != 0;
		in->infectedClaws = claws != 0;
		in->infectedCoil = coil != 0;
		in->infectedStrikeClock = strikeClock != 0;
		in->infectedPushOff = pushOff != 0;
		in->infectedUpright = upright != 0;
		in->infectedArmDrive = armDrive != 0;
		if (in->zActor != zActor) {
			in->zAir = {};
			in->zWall = {};
			in->zCrest = {};
			in->zReturn = {};
			in->zGuard = {};
			in->zChest = {};
			in->alertStart = -1;
		}
		in->alertTicks = 0;
		in->zActor = zActor;
		in->zBank = bank;
		in->zWall.pose = {};
		in->zLegs = zLegs != 0;
		in->zWalk = zWalk != 0;
		in->zSole = sole;
		in->zSettle = zSettle != 0;
		in->zLimp = zLimp != 0;
		in->zLimpClock = in->zLimp && zLimpClock;
		in->zOutrigger = in->zLimp && zOutrigger;
		in->zRung = zRung != 0;
		in->zClimbClock = zClimbClock != 0;
		in->zRelease = in->zClimbClock && ledge && zRelease;
		in->zFollow = zFollow != 0;
		in->zGrip = grip;
		in->zLedge = ledge;
		in->zVault = zVault != 0;
		in->zCombo = zCombo != 0;
		in->zCommit = zCommit != 0;
		in->zNod = zNod != 0;
		in->zTilt = zTilt != 0;
		in->infectedWeight = weight != 0;
		in->lowStep = lowStep;
		in->infectedRunTime = runTime;
		in->zFlinch = zFlinch != 0;
		in->zRush = zRush != 0;
		in->zAccent = zAccent != 0;
		in->zRebound = zRebound != 0;
		if (guardTime < 0)
			in->zGuard = {};
		if (chestTime < 0)
			in->zChest = {};
		bool guard = guardTime >= 0 && guardTime != in->zGuard.last;
		bool chest = chestTime >= 0 && chestTime != in->zChest.last;
		if (guard || chest) {
			int mask = 0;
			bool marked = false;
			for (const auto &skin : in->skinOverrides) {
				int part = skin.first.second;
				if (!skin.second || part <= 0 || part > (int)in->obj->parts.size() || !in->PartShown(part))
					continue;
				const auto &name = in->obj->parts[part - 1].name;
				if (guard) mask |= zmotion::ArmWound(name);
				if (chest && zmotion::ChestWound(name)) marked = true;
			}
			if (guard) in->zGuard.Sample(guardTime, mask);
			if (chest) {
				in->zChest.Sample(chestTime, marked);
				// Keep G3's choice of impulse even after the hit clip ends.
				if (in->zChest.onset == chestTime) {
					const SeqEntry *e = in->obj->Seq(in->seq);
					if (e && e->file && e->index >= 0 && e->index < (int)e->file->sequences.size())
						in->zChest.forward = zmotion::ChestHit::Forward(e->file->sequences[e->index].nameUpper);
				}
			}
		}
		in->pivotDrag = Vec3();
		in->lookWeight = 0;
		in->gazeTarget = 0;
		if (gait == 0) {
			in->lookFrame = -1;
			in->cutFrame = -1;
		}
		in->gaitDebug = debug != 0;
	}
}

// Shortest arc between two limb directions, without twisting about the limb.
struct ArmTurn
{
	Vec3 axis;
	float factor;
	void Set(Vec3 from, Vec3 to)
	{
		from = Normalize(from);
		to = Normalize(to);
		axis = Cross(from, to);
		factor = 1.0f / std::max(0.001f, 1.0f + Dot(from, to));
	}
	Vec3 Apply(Vec3 v) const
	{
		Vec3 d = Cross(axis, v);
		return v + d + Cross(axis, d) * factor;
	}
};

static bool InfectedClawClip(const std::string &name)
{
	return name == "STD_MSLASH_N_KP_N" || name == "STD_TKNIFE_N_K_A";
}

static bool InfectedStrideClip(const std::string &name)
{
	return name == "CCH_R_N_PK_N" || name == "STD_R_N_PK_N" ||
	       name == "STD_RAIM_N_MRS_2" || name == "CCH_RAIM_FWD_MRS_2";
}

static bool InfectedSprint(const Inst *in, const std::string &name)
{
	return (in->speed == 1 || (in->speed == 0 && name == "CCH_RAIM_FWD_MRS_2")) && InfectedStrideClip(name);
}

static bool InfectedWalkClip(const std::string &name)
{
	return name == "STD_WNORMAL_N_PK_A" || name == "STD_WAIM_FWD_P_2";
}

static bool InfectedRestClip(const std::string &name)
{
	return name == "STD_ISTAND_N_A_N" || name == "STD_A_DWN_P_2";
}

static int InfectedLegWounds(const Inst *in)
{
	int wounds = 0;
	for (const auto &skin : in->skinOverrides) {
		int part = skin.first.second;
		if (skin.second && part > 0 && part <= (int)in->obj->parts.size() && in->PartShown(part))
			wounds |= zmotion::LegWound(in->obj->parts[part - 1].name);
	}
	return wounds;
}

static bool InfectedApproach(const Inst *in, const std::string &name)
{
	return in->zWalk && in->infectedUpright && in->speed == 4 && name == "STD_RAIM_N_MRS_2";
}

extern "C" void OMGhoul_InfectedAir(void *inst, int frame, float dz, float lerp, int crestFrame, int catchJump)
{
	Inst *in = static_cast<Inst *>(inst);
	if (!in)
		return;
	const SeqEntry *e = (frame > 0 || crestFrame > 0) && !in->paused && !in->reverse ? in->obj->Seq(in->seq) : nullptr;
	if (e && e->file && e->index >= 0 && e->index < (int)e->file->sequences.size()) {
		const auto &name = e->file->sequences[e->index].nameUpper;
		if (crestFrame > 0)
			in->zCrest.Sample(crestFrame, name == "STD_XLADDER_UP_A_A", name == "STD_JRUN_FWD_A_A", dz, lerp);
		else if (in->zCrest.last >= 0)
			in->zCrest = {};
		if (!catchJump && (in->zAir.jumping || in->zAir.release > 0))
			in->zAir = {};
		bool jump = catchJump && name == "STD_JRUN_FWD_A_A";
		if (frame > 0 && (jump || InfectedStrideClip(name) || InfectedWalkClip(name))) {
			in->zAir.Sample(frame, dz, lerp, jump);
			return;
		}
	} else if (in->zCrest.last >= 0)
		in->zCrest = {};
	if (in->zAir.frame >= 0)
		in->zAir = {};
}

extern "C" void OMGhoul_InfectedWall(void *inst, int frame, float lerp, const float *origin, float yaw,
                                      float (*probe)(const float *, const float *))
{
	Inst *in = static_cast<Inst *>(inst);
	if (!in || frame <= 0 || in->paused || in->reverse)
		return;
	const SeqEntry *e = in->obj->Seq(in->seq);
	if (!e || !e->file || e->index < 0 || e->index >= (int)e->file->sequences.size() ||
	    !InfectedSprint(in, e->file->sequences[e->index].nameUpper))
		return;
	using Clock = std::chrono::steady_clock;
	auto start = in->gaitDebug ? Clock::now() : Clock::time_point{};
	float weight[2] = {};
	bool fresh = frame != in->zWall.frame;
	if (fresh && probe) {
		// One test per side per snapshot, shared by colour and shadow.
		float angle = yaw * .01745329252f;
		Vec3 left(-std::sin(angle), std::cos(angle), 0);
		Vec3 chest = Vec3(origin) + Vec3(0, 0, 15);
		float from[3], to[3];
		chest.Store(from);
		for (int i = 0; i < 2; ++i) {
			(chest + left * (i ? -26.f : 26.f)).Store(to);
			weight[i] = zmotion::Ease((1 - probe(from, to)) * 2.4f);
		}
	}
	in->zWall.Sample(frame, weight[0], weight[1], lerp);
	if (fresh && in->gaitDebug)
		Print("CI_PROX %d %.4f %.3f %.3f %.2f\n", in->zActor, in->infectedRunTime, weight[0], weight[1],
		      std::chrono::duration<double, std::micro>(Clock::now() - start).count());
}

// The server already sends the new facing and pauses the locomotion clip.
// Keep the previous shoulder line until Resume, then catch up in one snapshot.
extern "C" void OMGhoul_InfectedLook(void *inst, int actor, int frame, float prev, float aim, float lerp, float *yaw, int alert, int brace)
{
	Inst *in = static_cast<Inst *>(inst);
	if (!in || !in->infectedGait || frame < 1)
		return;
	if (in->paused) {
		if (in->alertStart < 0 || in->lookFrame < frame - 1 || in->lookFrame > frame)
			in->alertStart = frame;
		if (in->lookFrame < frame - 1 || in->lookFrame > frame)
			in->lookBody = prev;
		in->lookFrame = frame;
		in->lookWeight = 1;
	} else if (in->lookFrame == frame - 1) {
		in->lookWeight = 1 - lerp;
	} else {
		return;
	}
	in->zBrace = brace && alert && in->alertStart >= 0;
	if (alert && in->alertStart >= 0)
		in->alertTicks = frame - in->alertStart + (in->paused ? lerp : 0);
	*yaw += std::remainder(in->lookBody - *yaw, 360.0f) * in->lookWeight;
	in->lookTurn = std::clamp(std::remainder(aim - *yaw, 360.0f), -65.0f, 65.0f);
	if (in->gaitDebug)
		Print("CI_LOOK ent %d frame %d hold %d body %.2f aim %.2f turn %.2f\n",
		      actor, frame, in->paused, *yaw, aim, in->lookTurn);
}

extern "C" void OMGhoul_InfectedGaze(void *inst, int actor, int target, const float *eyes, int ready, int windup,
                                    int recover, int shortReturn)
{
	Inst *in = static_cast<Inst *>(inst);
	if (in && !in->paused && !in->lookWeight) {
		in->gazeActor = actor;
		in->gazeTarget = target;
		in->gazeEyes = Vec3(eyes);
		in->zReady = ready != 0;
		in->zRecover = recover != 0;
		in->zShort = shortReturn != 0;
		in->zWindup = windup != 0;
	}
}

static bool InfectedClawExit(const Inst *in, const GhbFile &f)
{
	const SeqEntry *from = in->xfOneShot ? in->obj->Seq(in->xfOneShot) : nullptr;
	return from && from->file == &f && from->index >= 0 && from->index < (int)f.sequences.size() &&
	       InfectedClawClip(f.sequences[from->index].nameUpper);
}

// A blocked runner can be steering into a wall while sliding along it.
// Align the sprint with actual travel only when that also faces the prey.
extern "C" void OMGhoul_InfectedCut(void *inst, int frame, const float *prev, const float *now, const float *prey,
                                   float prevYaw, float facing, float lerp, float *yaw, int cutEnabled, int pivot)
{
	Inst *in = static_cast<Inst *>(inst);
	if (!in || !in->gazeTarget || in->mode != 0 || in->paused || in->reverse || frame < 1)
		return;
	const SeqEntry *e = in->obj->Seq(in->seq);
	if (!e || !e->file || e->index < 0 || e->index >= (int)e->file->sequences.size() ||
	    !InfectedSprint(in, e->file->sequences[e->index].nameUpper))
		return;
	// On a claw reversal the first step already goes toward the prey.
	// Front-load the interpolated turn, keeping both snapshot endpoints.
	if (pivot && in->infectedPushOff && in->infectedRunTime < in->A &&
	    in->infectedRunTime >= in->A - 0.1005f && std::abs(std::remainder(facing - prevYaw, 360.0f)) >= 120 &&
	    InfectedClawExit(in, *e->file)) {
		Vec3 step = Vec3(now) - Vec3(prev), to = Vec3(prey) - Vec3(now);
		float travel = Length(step);
		float rad = facing * 0.017453293f;
		Vec3 dir(std::cos(rad), std::sin(rad), 0);
		if (std::abs(step.z) < 1 && travel > 12 && travel < 30 &&
		    Dot(step, dir) > 0.985f * travel && Dot(to, dir) > 0.94f * Length(to)) {
			float remaining = std::remainder(facing - *yaw, 360.0f);
			*yaw += remaining * lerp * (2 - lerp);
			// Hold back part of the first step until the hips come around.
			// Use world travel: model forward reverses during this interval.
			float load = std::clamp(std::min(lerp / 0.32f, (0.8f - lerp) / 0.42f), 0.0f, 1.0f);
			in->pivotDrag = Vec3(step.x, step.y, 0) * (-0.30f * load * load * (3 - 2 * load));
			if (in->gaitDebug)
				Print("CI_PIVOT ent %d frame %d t %.4f lerp %.3f before %.2f after %.2f\n",
				      in->gazeActor, frame, in->infectedRunTime, lerp, remaining, std::remainder(facing - *yaw, 360.0f));
		}
	}
	if (!cutEnabled)
		return;
	// Interpolate snapshot endpoints, never accumulate a turn per draw.
	if (in->cutFrame != frame) {
		in->cutFrom = in->cutFrame == frame - 1 ? in->cutTo : 0;
		in->cutFrame = frame;
		in->cutTo = 0;
		Vec3 step = Vec3(now) - Vec3(prev), to = Vec3(prey) - Vec3(now);
		float travel = Length(step);
		if (std::abs(step.z) < 1 && travel > 12 && travel < 30) {
			constexpr float deg = 57.29578f;
			float drift = std::remainder(std::atan2(step.y, step.x) * deg - facing, 360.0f);
			float aim = std::remainder(std::atan2(to.y, to.x) * deg - facing, 360.0f);
			if (std::abs(drift) > 10 && std::abs(drift) < 80 && std::abs(aim - drift) < std::abs(aim))
				in->cutTo = std::clamp(drift, -45.0f, 45.0f);
		}
	}
	float cut = in->cutFrom + (in->cutTo - in->cutFrom) * lerp;
	*yaw += cut;
	if (cut && in->gaitDebug)
		Print("CI_CUT ent %d frame %d offset %.3f from %.3f to %.3f\n", in->gazeActor, frame, cut, in->cutFrom, in->cutTo);
}

// Rotate the posed face and skull together before applying the torso bend.
// Keep the base of the neck attached. No shared vertices or bolts are edited.
static void InfectedHead(const Inst *in, const Pose &p, const Matrix4 &inverse,
                         std::vector<float> &pos, std::vector<float> &norm, Vec3 drive = Vec3(), float strikeLoad = 0,
                         float nod = 0, float roll = 0)
{
	using Clock = std::chrono::steady_clock;
	auto start = in->gaitDebug ? Clock::now() : Clock::time_point{};
	const GhbFile &f = *p.file;
	const GhbGeometry &geo = f.geo;
	int neck = f.FindNode("GBOLT_CAP_HEAD_NECK");
	if (neck < 0)
		neck = f.FindNode("GBOLT_CAP_HEAD_CHEST");
	if (neck < 0)
		return;
	Matrix4 m;
	f.NodeMatrixPose(f.nodes[neck], p.fp, m);
	Vec3 pivot(m.m[3]);
	float degrees = nod || roll ? 0 : in->lookTurn;
	ArmTurn gaze;
	if (in->gazeTarget) {
		// Measure the animated face, not the root: a slash can already
		// turn the skull most of the way towards the survivor.
		int front = f.FindNode("GBOLT_HEAD_F"), back = f.FindNode("GBOLT_HEAD_B");
		if (front < 0 || back < 0)
			return;
		Matrix4 a, b;
		f.NodeMatrixPose(f.nodes[front], p.fp, a);
		f.NodeMatrixPose(f.nodes[back], p.fp, b);
		Vec3 face = Normalize(Vec3(a.m[3]) - Vec3(b.m[3]));
		Vec3 aim = Normalize(XformPoint(in->gazeEyes, inverse) - pivot - drive);
		if (Length(face) < 0.5f || Length(aim) < 0.5f)
			return;
		constexpr float rad = 0.017453293f;
		float yaw = std::atan2(aim.x, -aim.y) / rad;
		float pitch = std::asin(std::clamp(aim.z, -1.0f, 1.0f)) / rad;
		// Release the neck when directly behind instead of snapping
		// between opposite limits as the target crosses +/-180 degrees.
		degrees = std::clamp(yaw, -65.0f, 65.0f) * std::clamp((180 - std::abs(yaw)) / 55, 0.0f, 1.0f);
		// The lunging shoulder carries the neck down and towards the eyes.
		// Allow extra upward travel only while that displacement is present.
		float v = std::clamp(pitch, -28.0f, 28.0f + 14.0f * strikeLoad) * rad;
		Vec3 wanted(std::sin(degrees * rad) * std::cos(v), -std::cos(degrees * rad) * std::cos(v), std::sin(v));
		gaze.Set(face, wanted);
		if (in->gaitDebug) {
			auto error = [&](Vec3 d) { return std::acos(std::clamp(Dot(d, aim), -1.0f, 1.0f)) / rad; };
			Print("CI_GAZE ent %d target %d clip %s aim %.2f %.2f before %.2f after %.2f\n",
			      in->gazeActor, in->gazeTarget, p.seq->nameUpper.c_str(), yaw, pitch, error(face), error(gaze.Apply(face)));
		}
	}
	float angle = degrees * 0.017453293f;
	float c = std::cos(angle), s = std::sin(angle);
	ArmTurn lift;
	lift.Set(Vec3(0, -1, 0), Vec3(0, -1, 0.23f * in->lookWeight));
	float tilt = (roll ? roll : nod) * 0.017453293f;
	float ct = std::cos(tilt), st = std::sin(tilt);
	auto turn = [&](Vec3 v) {
		if (nod || roll) {
			if (in->gazeTarget)
				v = gaze.Apply(v);
			if (roll)
				return Vec3(ct * v.x + st * v.z, v.y, ct * v.z - st * v.x);
			return Vec3(v.x, ct * v.y - st * v.z, st * v.y + ct * v.z);
		}
		if (in->gazeTarget)
			return gaze.Apply(v);
		v = lift.Apply(v);
		return Vec3(c * v.x - s * v.y, s * v.x + c * v.y, v.z);
	};
	static thread_local std::vector<uint8_t> seen;
	seen.assign(geo.nApos + geo.nAnorm, 0);
	int count = 0;
	float moved = 0;
	for (const auto &sf : geo.surfaces) {
		if (sf.node < 0)
			continue;
		const GhbNode &node = f.nodes[sf.node];
		const auto &n = node.nameUpper;
		bool throat = n.find("NECK") != std::string::npos;
		if (!throat && n.find("HEAD") == std::string::npos && n.find("FACE") == std::string::npos &&
		    n.find("HAIR") == std::string::npos)
			continue;
		int part = in->obj->PartOfNode(p.file, sf.node);
		if ((part && !in->PartShown(part)) || !node.visible.At(p.dominant))
			continue;
		for (uint16_t ci : sf.tris) {
			int pi = geo.corners[ci * 3], ni = geo.corners[ci * 3 + 1];
			if (pi >= 0 && !seen[pi]) {
				seen[pi] = 1;
				Vec3 v(&pos[pi * 3]);
				float w = throat ? std::clamp(1 + (v.z - pivot.z) * 0.25f, 0.0f, 1.0f) : 1;
				Vec3 shift = (pivot + turn(v - pivot) - v) * w;
				(v + shift).Store(&pos[pi * 3]);
				if (in->gaitDebug) {
					++count;
					moved = std::max(moved, Length(shift));
				}
			}
			if (ni >= 0 && !seen[geo.nApos + ni]) {
				seen[geo.nApos + ni] = 1;
				turn(Vec3(&norm[ni * 3])).Store(&norm[ni * 3]);
			}
		}
	}
	if (in->gaitDebug && roll)
		Print("CI_ZTILT %d %.4f %d %.4f %s %.3f %d %.3f %.2f\n", in->zActor, in->infectedRunTime,
		      in->zGuard.mask - 1, in->infectedRunTime - in->zGuard.onset, p.seq->nameUpper.c_str(), roll, count, moved,
		      std::chrono::duration<double, std::micro>(Clock::now() - start).count());
	else if (in->gaitDebug && nod)
		Print("CI_ZNOD %d %.4f %.4f %.3f %d %.3f %.2f\n", in->zActor, in->infectedRunTime,
		      in->infectedRunTime - in->zChest.onset, nod, count, moved,
		      std::chrono::duration<double, std::micro>(Clock::now() - start).count());
	else if (in->gaitDebug)
		Print("CI_NECK gait %d turn %.2f vertices %d moved %.2f us %.2f\n", in->infectedGait,
		      degrees, count, moved, std::chrono::duration<double, std::micro>(Clock::now() - start).count());
}

static Vec3 FitLadderGrip(const Inst *in, const Pose &p, const Matrix4 &world, const Matrix4 &inverse,
                          const std::vector<float> &pos, int i, const Vec3 *joint, Vec3 goal,
                          float &depth, float &clearance)
{
	float from[3], to[3], normal[3] = {};
	XformPoint({goal.x, 0, goal.z}, world).Store(from);
	XformPoint({goal.x, -24, goal.z}, world).Store(to);
	float hit = 24 * in->zGrip(from, to, normal);
	Vec3 face = Normalize(XformVector(Vec3(normal), inverse));
	if (hit < 12 || hit > 22 || face.y <= .7f)
		return goal;
	const GhbGeometry &geo = p.file->geo;
	Vec3 contact(goal.x, -hit, goal.z);
	// Gather the visible hand once. Project the plane into the forearm's
	// source frame rather than rotating every vertex for each IK trial.
	static thread_local std::vector<Vec3> hand;
	hand.clear();
	for (const auto &sf : geo.surfaces) {
		if (sf.node < 0)
			continue;
		const auto &node = p.file->nodes[sf.node];
		const auto &n = node.nameUpper;
		if (n.size() < 3 || n[0] != '_' || n[1] != (i ? 'R' : 'L') ||
		    (n.find("FOREARM") == std::string::npos && n.find("OPEN") == std::string::npos &&
		     n.find("CLOSED") == std::string::npos))
			continue;
		int part = in->obj->PartOfNode(p.file, sf.node);
		if ((part && !in->PartShown(part)) || !node.visible.At(p.dominant))
			continue;
		for (uint16_t ci : sf.tris) {
			int pi = geo.corners[ci * 3];
			if (pi >= 0)
				hand.push_back(Vec3(&pos[pi * 3]) - joint[1]);
		}
	}
	if (hand.empty())
		return goal;
	depth = hit;
	auto gap = [&](float y) {
		auto pose = zmotion::Climb(i, {goal.x, y, goal.z}, joint);
		ArmTurn back;
		back.Set(pose.lower, joint[2] - joint[1]);
		Vec3 axis = back.Apply(face);
		float nearest = Dot(hand.front(), axis);
		for (Vec3 v : hand)
			nearest = std::min(nearest, Dot(v, axis));
		return (nearest + Dot(joint[0] + pose.upper - contact, face)) / face.y;
	};
	float desired = .35f + goal.y + 15; // clearance plus the pull-away arc
	goal.y = zmotion::FitGrip(zmotion::Grip(goal, hit).y, desired, gap, clearance);
	clearance *= face.y;
	return goal;
}

// The player rig is vertex animated. Retarget locomotion and claws before both
// the shadow and colour passes. No edits to the shared animation or bolts.
static void InfectedStride(Inst *in, const Pose &p, float time, const Matrix4 &world, const Matrix4 &inverse,
                           std::vector<float> &pos, std::vector<float> &norm)
{
	bool stride = InfectedStrideClip(p.seq->nameUpper);
	const auto &name = p.seq->nameUpper;
	bool walk = InfectedWalkClip(name);
	bool slouch = walk || InfectedRestClip(name);
	bool run = InfectedSprint(in, name);
	bool upright = in->infectedUpright && name == "STD_RAIM_N_MRS_2";
	bool armDrive = upright && in->infectedArmDrive && (run || in->speed == 4);
	bool vary = run && in->infectedMotion && !in->paused && !in->lookWeight;
	bool claw = (in->infectedClaws || in->gaitDebug) && !in->paused && !in->reverse && InfectedClawClip(name);
	bool coil = claw && in->infectedClaws && in->infectedCoil && !in->lookWeight;
	bool active = in->zActor && !in->paused && !in->reverse && !in->lookWeight;
	bool climb = active && name == "STD_XLADDER_UP_A_A";
	using Clock = std::chrono::steady_clock;
	auto probe = climb && in->zLedge && in->gaitDebug ? Clock::now() : Clock::time_point{};
	float edge[2] = {}, top[2] = {};
	zmotion::Ledge pull{};
	if (climb && in->zLedge && world.m[2][2] > .5f) {
		for (int i = 0; i < 2; ++i) {
			float a[3], b[3], z;
			float side = i ? -9.f : 9.f;
			XformPoint({side, 0, 0}, world).Store(a);
			XformPoint({side, -28, 0}, world).Store(b);
			float d = 28 * in->zLedge(a, b, &z);
			if (d >= 12 && d <= 25) {
				edge[i] = d;
				top[i] = (z - a[2]) / world.m[2][2];
			}
		}
	}
	bool ledge = edge[0] || edge[1];
	if (ledge)
		pull = zmotion::LedgePull(top[edge[0] ? 0 : 1], in->zActor & 1, std::max(edge[0], edge[1]));
	if (climb)
		in->zCrest.deck = in->zRelease && ledge;
	bool release = in->zRelease && in->zCrest.LeavingDeck();
	bool follow = active && in->zFollow && in->zCrest.ticks >= 4 && name == "STD_JRUN_FWD_A_A";
	bool crest = follow || (active && (in->zCrest.ticks > 0 || release) &&
	                        in->zCrest.ticks < zmotion::Crest::end && name == "STD_JRUN_FWD_A_A");
	zmotion::Push push = crest ? zmotion::PushOver(in->zCrest.ticks, in->zActor & 1) : zmotion::Push{};
	// Reconstruct the outgoing pose on the new shoulders. Never depend on
	// which fraction of the last climb tick the renderer happened to see.
	auto peeled = zmotion::Ledge::Released(push.lead);
	if (crest && release)
		push.drive += peeled.drive * (1 - push.weight);
	bool vault = ledge && in->zVault;
	bool rung = (climb && in->zRung) || vault;
	float rungWeight = rung ? zmotion::Ease(1 - p.fp.k) : 0;
	bool march = active && !run && (walk || (stride && in->speed == 4));
	bool limp = march && walk && in->gazeTarget;
	bool cycle = active && (run || march);
	Vec3 air = cycle ? in->zAir.pose : Vec3();
	bool balance = air.x > 0 || air.z > 0;
	// Balance already fades the base arm track. Switching it at the first
	// or last nonzero weight would snap the wrists to the low stride.
	bool rush = in->zRush && run && (!balance || in->zRebound) && !in->paused && !in->reverse && !in->lookWeight;
	int guarded = cycle && in->gazeTarget && !balance && in->zGuard.onset >= 0 ? in->zGuard.mask - 1 : -1;
	bool stalk = march && !balance && InfectedApproach(in, name);
	bool alert = in->alertTicks > 0 && in->lookWeight > 0 && !in->reverse && (stride || slouch);
	bool brace = in->zBrace && in->lookWeight > 0 && !in->reverse && upright;
	zmotion::Alert startle{};
	bool legs = rung || brace || stalk || (cycle && in->zLegs && (!limp || air.x > 0));
	bool strike = active && claw && in->infectedClaws;
	int combo = strike && in->zCombo ? zmotion::ComboStyle(in->zActor, in->A) : -1;
	bool canPrepare = active && in->gazeTarget && in->zReady && in->infectedClaws;
	float carry = 0;
	if (in->zShort || in->zReturn.target)
		carry = in->zReturn.Sample(in->infectedRunTime, in->A,
		                           canPrepare && in->zShort && in->zCombo ? in->gazeTarget : 0,
		                           strike && name == "STD_TKNIFE_N_K_A", name == "STD_A_DWN_P_2");
	float armAge = in->infectedRunTime - (carry ? in->zReturn.play : in->A);
	// A wound can pause the stride and clear gaze before pursuit resumes.
	// Keep the same snapshot clock through the hold, shuffle and idle.
	bool held = guarded < 0 && in->zActor && !in->reverse && !in->lookWeight && !balance && !carry &&
	            !crest && !claw && (stride || slouch) && in->zGuard.Flinch(in->infectedRunTime);
	int armStyle = carry ? zmotion::ComboStyle(in->zActor, in->zReturn.play) : combo;
	bool prepare = canPrepare && (strike || carry || (run && !balance));
	float ready = prepare ? zmotion::ReadyWeight(XformPoint(in->gazeEyes, inverse), strike || carry, armAge) : 0;
	// G3 can replace the stride with a short hit clip before the shuffle.
	// Preserve its arm pose and carry the same impulse across the cut.
	bool armHit = in->zTilt && in->zGuard.Flinch(in->infectedRunTime) && !in->reverse && !in->lookWeight && !balance && !carry;
	bool pain = (in->zChest.onset >= 0 || armHit) && (name == "STD_SUNHURT_BK_MRS_2" || name == "STD_SUNHURT_BK_PK_N" ||
	                                                zmotion::ChestHit::Forward(name));
	Vec3 recoil;
	if (in->zChest.onset >= 0 && (stride || slouch || pain) && !in->reverse && !in->lookWeight && !carry && !balance)
		recoil = in->zChest.Shift(in->infectedRunTime, in->zActor) * (1 - ready);
	bool hitChest = recoil.y != 0 || recoil.z != 0;
	float nod = hitChest && in->zNod ? in->zChest.Nod(in->infectedRunTime) * (1 - ready) : 0;
	// G3 may play its own pain clip for the first two ticks. Only the
	// neck follows the wound through it; leave G3's arms untouched.
	float roll = 0;
	if (armHit && !hitChest && (held || guarded >= 0 || pain || name == "STD_SARMUNHURT_LT_A_N" ||
	                            name == "STD_SARMUNHURT_RT_A_N" || name == "STD_SARM_LT_N_N" || name == "STD_SARM_RT_N_N"))
		roll = in->zGuard.Tilt(in->infectedRunTime) * (1 - ready);
	Vec3 wall = cycle && run && !balance ? in->zWall.pose * (1 - ready) : Vec3();
	Vec3 lean(2.6f * (wall.y - wall.x), 0, -1.4f * std::max(wall.x, wall.y));
	int style = in->infectedGait - 1;
	Vec3 drive = ledge ? pull.drive : push.drive;
	float strikeLoad = 0;
	if (coil) {
		// Load the striking side on the same snapshot as the hand. Unwind
		// before even the short slash returns to locomotion; never loop.
		float age = in->infectedRunTime - in->A;
		float load = std::clamp(std::min(age / 0.08f, (0.24f - age) / 0.12f), 0.0f, 1.0f);
		strikeLoad = load * load * (3 - 2 * load);
		float side = name == "STD_MSLASH_N_KP_N" ? -1.0f : 1.0f;
		float depth = in->infectedGait == 2 ? 4.2f : in->infectedGait == 3 ? 5.5f : 4.8f;
		drive = Vec3(side * 2.1f, -depth, -0.45f * depth) * strikeLoad;
		if (in->zCommit && combo >= 0)
			drive += zmotion::Commit(combo, side, age);
	}
	Vec3 landing(0, -3.5f * air.z, -4.5f * air.z);
	if (!vary && balance)
		drive = landing;
	if ((in->gazeTarget || nod || roll) && !vary)
		InfectedHead(in, p, inverse, pos, norm, drive, strikeLoad, nod, roll);
	if (!stride && !slouch && name != "CCH_A_FWD_P_2" && !claw && !climb && !crest && !hitChest)
		return;
	if (in->lookWeight > 0)
		InfectedHead(in, p, inverse, pos, norm);
	auto start = probe != Clock::time_point{} ? probe : in->gaitDebug ? Clock::now() : Clock::time_point{};
	const GhbFile &f = *p.file;
	const GhbGeometry &geo = f.geo;
	const char *const bolts[2][6] = {
		{"GBOLT_CAP_CHEST_LBICEP_TIGHT", "GBOLT_CAP_LBICEP_LFOREARM_T", "WBOLT_HAND_L",
		 "GBOLT_CAP_HIPS_LTHIGH_TIGHT", "GBOLT_CAP_LTHIGH_LCALF_TIGHT", "SBOLT_HEEL_L"},
		{"GBOLT_CAP_CHEST_RBICEP_TIGHT", "GBOLT_CAP_RBICEP_RFOREARM_T", "WBOLT_HAND_R",
		 "GBOLT_CAP_HIPS_RTHIGH_TIGHT", "GBOLT_CAP_RTHIGH_RCALF_TIGHT", "SBOLT_HEEL_R"}
	};
	struct Arm {
		Vec3 elbow;
		ArmTurn upper, lower;
	} arms[2];
	// Blending opposite arm poses shortens the limb at contact. Use the
	// clip's unblended arms on the moving shoulders for both the strike
	// and the loaded grip as the sprint blends into the climb.
	bool retarget = (claw && in->infectedClaws) || (ledge && in->zClimbClock) || (carry && p.fp.k > 0);
	static thread_local std::vector<float> armPos, armNorm, armTex;
	FramePair source;
	if (retarget) {
		// Keep the incoming idle animation, minus the outgoing knife pose.
		if (carry)
			source = p.fp;
		else
			source.a = source.b = p.seq->first;
		EvalGeometryPair(f, source, armPos, armNorm, armTex);
	}
	Vec3 joints[2][6], kneeShift[2], shoulderOffset[2];
	float swingKnee[2];
	for (int i = 0; i < 2; ++i) {
		for (int j = 0; j < (run || cycle || brace || rung ? 6 : armDrive || follow ? 5 : coil || alert || crest || ledge || hitChest ? 4 : 3); ++j) {
			int node = f.FindNode(bolts[i][j]);
			if (node < 0)
				return;
			Matrix4 m;
			if (retarget && j < 3) {
				f.NodeMatrixPair(f.nodes[node], source, m);
				Vec3 pivot(m.m[3]);
				if (!j) {
					f.NodeMatrixPose(f.nodes[node], p.fp, m);
					shoulderOffset[i] = Vec3(m.m[3]) - pivot;
				}
				joints[i][j] = pivot + shoulderOffset[i];
			} else {
				f.NodeMatrixPose(f.nodes[node], p.fp, m);
				joints[i][j] = Vec3(m.m[3]);
			}
			if (j == 4) {
				// A held knee can lead on the wrong side of the first stride.
				// Drive the arms from the incoming loop; keep the actual blend
				// for all mesh pivots, foot contacts and torso weight transfer.
				if (in->infectedLaunch && !in->paused && p.fp.k > 0)
					f.NodeMatrixPair(f.nodes[node], p.fp, m);
				swingKnee[i] = m.m[3][1];
			}
		}
	}
	if (ledge && in->zClimbClock)
		drive.y -= std::max(pull.Press(0, edge[0], top[0], joints[0]),
		                    pull.Press(1, edge[1], top[1], joints[1]));
	if (claw && !in->infectedClaws) {
		Print("CI_CLAW ent %d clip %s play %.3f age %.3f phase %.3f reach %.2f %.2f us 0\n",
		      in->gazeActor, name.c_str(), in->A, in->infectedRunTime - in->A, p.f,
		      joints[0][0].y - joints[0][2].y, joints[1][0].y - joints[1][2].y);
		return;
	}
	// Both clients and both draw passes see the same handle. The knee lead
	// supplies the impulse, so there is no extra clock to slip at loop seams.
	float bias = 0;
	if (alert) {
		startle = zmotion::Startle(in->infectedGait, in->alertTicks, in->lookWeight, in->lookTurn);
		drive = startle.drive;
	}
	if (stalk) {
		float support = std::clamp((joints[1][5].z - joints[0][5].z) / 18, -1.f, 1.f);
		// A forward prowl, a dropped right shoulder and a wide rocking step.
		float load = support * support;
		drive = style == 0 ? Vec3(.8f * support, -2.8f, -.65f * load) :
		        style == 1 ? Vec3(1.3f * support - 1, -1, -load * (1.4f - support)) :
		                     Vec3(2.3f * support, -.6f, -.9f * load);
		drive = drive * (1 - p.fp.k);
	}
	if (vary) {
		unsigned seed = unsigned(in->infectedMotion) * 2654435769u;
		// Neighbouring handles lead with opposite shoulders. Vary the
		// strength independently, not the side on every stride.
		bias = (in->infectedMotion & 1 ? 1.0f : -1.0f) * (0.55f + 0.03f * ((seed >> 24) & 15));
		float lead = joints[1][4].y - joints[0][4].y;
		float load = lead / std::sqrt(lead * lead + 196.0f);
		float dive = (in->infectedGait == 2 ? 2.5f : 1.3f) + 0.08f * ((seed >> 16) & 15);
		drive = Vec3(1.35f * bias + 1.1f * load, -dive - 0.8f * load * load, -0.45f * dive);
		if (in->infectedWeight) {
			// Follow the lower heel through the actual blend. The three
			// sprints have different heel excursions and opposite leads.
			float lift = upright || in->infectedGait == 2 ? 18.0f : in->infectedGait == 3 ? 7.5f : 10.0f;
			float support = std::clamp((joints[1][5].z - joints[0][5].z) / lift, -1.0f, 1.0f);
			// Hit harder on the habitual side, release as the heels pass.
			float impact = support * support * (0.8f + 0.2f * bias * support);
			drive.x += 0.5f * support * impact;
			drive.y -= std::min(1.25f, 4.95f + drive.y) * impact;
			drive.z -= std::min(1.7f, 2.95f + drive.z) * impact;
		}
		if (cycle) {
			// Carry the torso over the supporting foot, not the raised knee.
			float support = std::clamp((joints[1][5].z - joints[0][5].z) / 16, -1.0f, 1.0f);
			drive += Vec3(1.5f * in->zBank + (style == 2 ? 1.2f : .55f) * support,
			              style == 0 ? -1.4f : .35f, -(style == 1 ? 1.5f : .6f) * support * support);
		}
		// CI_NECK already times the gaze pass. Keep CI_FERAL comparable.
		if (balance)
			drive = drive * (1 - .75f * air.x) + landing;
		drive += lean;
		auto neck = in->gaitDebug ? Clock::now() : Clock::time_point{};
		if (in->gazeTarget || nod || roll)
			InfectedHead(in, p, inverse, pos, norm, drive, 0, nod, roll);
		if (in->gaitDebug) {
			Print("CI_DRIVE handle %d shift %.3f %.3f %.3f\n", in->infectedMotion, drive.x, drive.y, drive.z);
			start += Clock::now() - neck;
		}
	}
	if (!vary)
		drive += lean;
	bool extend = run && in->lowStep > 0 &&
	              (upright || (in->infectedGait == 1 && name == "CCH_R_N_PK_N") ||
	               (in->infectedGait == 2 && name == "STD_RAIM_N_MRS_2") ||
	               (in->infectedGait == 3 && name == "CCH_RAIM_FWD_MRS_2"));
	float step[2] = {}, shoeDelta[2] = {};
	zmotion::Leg swing[2];
	float sole[2] = {};
	// G3 already replicates the wound skin and visibility. With both sides
	// marked or neither visible, retain the old, non-directional limp.
	int wounds = in->zLimp && limp && !balance ? InfectedLegWounds(in) : 0;
	int injured = wounds == 1 || wounds == 2 ? wounds - 1 : -1;
	bool plant = stalk && in->zSole && world.m[2][2] > .9f;
	Vec3 bottom[2];
	int contact[2] = {};
	Vec3 before[2];
	float floor[2] = {};
	if (brace || injured >= 0 || plant) {
		// A frozen sprint can point the toe straight down. Measure the two
		// visible shoes rather than assuming equal heel-to-ground offsets.
		bool found[2] = {};
		for (const auto &sf : geo.surfaces) {
			if (sf.node < 0)
				continue;
			const auto &node = f.nodes[sf.node];
			const auto &n = node.nameUpper;
			if (n.size() < 3 || n[0] != '_' || (n[1] != 'L' && n[1] != 'R') || n.find("FOOT") == std::string::npos)
				continue;
			int part = in->obj->PartOfNode(p.file, sf.node);
			if ((part && !in->PartShown(part)) || !node.visible.At(p.dominant))
				continue;
			int i = n[1] == 'R';
			for (uint16_t ci : sf.tris) {
				int pi = geo.corners[ci * 3];
				if (pi < 0)
					continue;
				Vec3 v(&pos[pi * 3]);
				if (plant)
					v = XformPoint(v, world);
				if (!found[i] || v.z < sole[i]) {
					sole[i] = v.z;
					bottom[i] = v;
					contact[i] = pi;
					found[i] = true;
				}
			}
		}
		if (plant) {
			float a[3], b[3];
			bottom[0].Store(a);
			bottom[1].Store(b);
			// Cast both rays from the support height. A high trailing toe
			// must not interrupt contact by moving out of trace range.
			a[2] = b[2] = std::min(sole[0], sole[1]);
			plant = found[0] && found[1] && in->zSole(a, floor) && in->zSole(b, floor + 1) &&
			        std::abs(floor[0] - floor[1]) < .25f && std::abs(a[2] - floor[0]) < 8;
		} else if (!found[0] || !found[1]) {
			injured = -1;
			legs = brace = false;
		}
	}
	zmotion::Limp hurt{};
	std::array<float, 2> windup{};
	float guard = injured >= 0 ? zmotion::Ease(1 - p.fp.k) : 0;
	if (injured >= 0) {
		float heelGap = joints[injured][5].z - joints[1-injured][5].z;
		hurt = zmotion::Hobble(injured, sole[injured] - sole[1-injured], heelGap, guard);
		drive = hurt.drive;
		if (in->zWindup && in->zReady && in->infectedClaws) {
			float close = zmotion::ReadyWeight(XformPoint(in->gazeEyes, inverse), false, 0, true) * guard;
			windup = zmotion::LimpReady(close, injured);
			// Straighten into the slash without shortening the foot arc.
			drive = drive * (1 - close);
		}
		legs = true;
	}
	ArmTurn thigh[2], shin[2];
	Vec3 drag[2];
	int shoes[2] = {};
	float accent[2] = {};
	double balanceUs = 0;
	float reach[2];
	float depth[2] = {};
	float clearance[2] = {};
	// The standing and walking loops share a drooping upper body. Stop
	// secondary motion on the same Ghoul clock as the alert hold.
	float sway = 0, pitch = 0;
	if (slouch) {
		float t = in->paused ? in->A : time;
		sway = std::sin(t * 2.1f + in->infectedGait * 1.9f);
		pitch = 0.23f + 0.025f * sway + (in->infectedGait == 2 ? -0.05f : 0.02f);
		pitch *= 1 - carry;
		sway *= 1 - carry;
		if (limp) {
			float load = std::clamp((joints[1][5].z - joints[0][5].z) / 10, -1.0f, 1.0f);
			sway = 2.8f * load;
			pitch += .13f * std::abs(load);
		}
	}
	for (int i = 0; i < 2; ++i) {
		Arm &a = arms[i];
		const Vec3 *joint = joints[i];
		float side = i ? -1.0f : 1.0f;
		Vec3 up, low;
		if (crest) {
			zmotion::Arm base{joint[1] - joint[0], joint[2] - joint[1]};
			if (release)
				base = zmotion::Climb(i, peeled.FreeHand(i) - peeled.drive, joint);
			else if (follow)
				base = zmotion::Follow(in->infectedGait, i, push.lead, swingKnee[1-i] - swingKnee[i]);
			auto track = push.Apply(base, i);
			up = track.upper;
			low = track.lower;
		} else if (cycle || rush || strike || climb || carry) {
			zmotion::Arm track;
			if (climb) {
				Vec3 goal = zmotion::ClimbGoal(i, world.m[3][2]);
				if (ledge)
					goal = pull.Goal(i, edge[i], edge[i] ? top[i] : top[1-i]) - drive;
				else if (in->zGrip)
					goal = FitLadderGrip(in, p, world, inverse, pos, i, joint, goal, depth[i], clearance[i]);
				track = zmotion::Climb(i, goal, joint);
			} else if (strike || carry) {
				bool right = name == "STD_MSLASH_N_KP_N";
				track = zmotion::Strike(armAge, side, i == int(right),
				                        armStyle >= 0 ? armStyle : (style + right) % 3);
			} else {
				float lead = swingKnee[1-i] - swingKnee[i];
				float beat = lead / std::sqrt(lead * lead + 196.0f);
				float lift = std::clamp((joint[5].z - joints[1-i][5].z) / 16, -1.0f, 1.0f);
				if (rush && in->zAccent) {
					accent[i] = zmotion::Accent(in->zActor, i, armAge) * (1 - ready) * (1 - wall[i]);
					if (i == guarded) {
						float age = in->infectedRunTime - in->zGuard.onset;
						accent[i] *= 1 - zmotion::Ease(age / .14f) * zmotion::Ease((1.4f - age) / .2f);
					}
				}
				track = rush ? zmotion::Rush(in->infectedGait, i, beat, lift, in->zBank, accent[i]) :
				               zmotion::Stride(in->infectedGait, i, run, beat, lift, in->zBank);
				if (injured >= 0) {
					track = hurt.Guard(track, i == injured, guard);
					if (in->zOutrigger && i != injured && hurt.load > 0 &&
					    !(i == guarded && in->zGuard.Flinch(in->infectedRunTime))) {
						auto begin = in->gaitDebug ? Clock::now() : Clock::time_point{};
						track = hurt.Outrigger(track, beat);
						if (in->gaitDebug)
							balanceUs = std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
					}
				} else if (limp && i == (in->zActor & 1))
					track = {{side * .24f, .09f, -1}, {-side * .40f, -.55f, -.52f}};
				if (balance)
					track = zmotion::Balance(track, air, i, in->zActor & 1);
				else if (i == guarded)
					track = in->zGuard.Apply(track, in->infectedRunTime, beat);
			}
			float load = ready + windup[i];
			if (load > 0)
				track = zmotion::ReadyArm(track, side, in->infectedGait, load);
			if (armStyle >= 0 && in->zRecover && ready > 0)
				track = zmotion::Recover(track, side, i == int(name == "STD_MSLASH_N_KP_N"),
				                         armStyle, armAge, ready);
			if (wall[i] > 0)
				track = zmotion::Shield(track, i, wall[i]);
			up = track.upper;
			low = track.lower;
			if (carry > 0 && carry < 1) {
				float y = side * .04f * sway - pitch;
				up = up * carry + Vec3(side * .17f, y, -1) * (1 - carry);
				low = low * carry + Vec3(side * .04f, y - .24f, -1) * (1 - carry);
			}
		} else if (claw) {
			// Server contact is one snapshot after Play. The long stock clips
			// can swing twice; keep their footwork, not the second strike.
			float age = in->infectedRunTime - in->A;
			float snap = std::clamp(age / 0.08f, 0.0f, 1.0f);
			float pull = std::clamp((age - 0.12f) / 0.23f, 0.0f, 1.0f);
			float strike = snap * (1 - pull);
			if (i == (name == "STD_MSLASH_N_KP_N" ? 1 : 0)) {
				// Wind wide, rake across the centreline, drop the elbow.
				float wide = 1 - snap;
				up = Vec3(side * (0.34f + 0.55f * wide - 0.24f * strike),
				          0.22f - 1.22f * strike, -0.96f + 0.98f * strike + 0.55f * wide);
				low = Vec3(-side * (0.10f + 0.22f * strike + 0.85f * pull * strike),
				           -0.6f - 0.4f * strike, -0.8f + 0.98f * strike + 1.52f * wide);
			} else {
				up = Vec3(side * 0.45f, 0.22f + 0.56f * strike, -1);
				low = Vec3(-side * 0.12f, -0.68f, -0.84f);
			}
		} else if (slouch) {
			float swing = walk ? 0.19f * std::sin(p.f * 6.2831853f) : 0.04f * sway;
			up = Vec3(side * 0.17f, side * swing - pitch, -1);
			low = Vec3(side * 0.04f, side * swing - pitch - 0.24f, -1);
		} else if (pain) {
			up = joint[1] - joint[0];
			low = joint[2] - joint[1];
		} else if (!run && !armDrive) {
			float twitch = std::sin(time * 5 + side * in->infectedGait);
			up = Vec3(side * 0.33f, 0.22f, -1);
			low = Vec3(side * 0.14f, -0.28f + 0.12f * twitch, -1);
		} else {
			// Loops start on different feet. Drive the swing from the opposite
			// knee in model space (-Y forward), not a second animation clock.
			float lead = swingKnee[1-i] - swingKnee[i];
			float beat = lead / std::sqrt(lead * lead + 196.0f);
			float shoulder, forearm;
			if (armDrive) {
				// Fold the elbow as the hand comes forward; open it behind
				// the hip. The approach uses the same stride at lower effort.
				float effort = run ? 1.0f : 0.58f;
				// Bias the arc behind the body so the forward pass stays
				// short of a strike even on the longest stride.
				float swing = (0.39f + 0.01f * in->infectedGait + 0.04f * beat) * beat;
				shoulder = 0.23f + effort * (0.03f + swing);
				forearm = shoulder - 0.46f - effort * (0.18f - 0.45f * beat);
			} else if (upright) {
				// Keep both wrists low on the run. Reach only during a strike.
				float swing = (0.32f + 0.04f * in->infectedGait) * beat;
				shoulder = 0.16f + swing;
				forearm = -0.32f + swing;
			} else if (in->infectedGait == 1) {
				// Low, short scoops under the chest.
				shoulder = 0.51f + 0.52f * beat;
				forearm = -0.67f + 0.41f * beat;
			} else if (in->infectedGait == 2) {
				// Upright: hooked left hand, loose trailing right arm.
				shoulder = i ? 0.39f + 0.45f * beat : 0.14f + 0.60f * beat;
				forearm = i ? -0.12f + 0.36f * beat : -0.95f + 0.50f * beat;
			} else {
				// Bent runner reaches ahead, elbow still below the shoulder.
				shoulder = 0.09f + 0.78f * beat;
				forearm = -0.78f + 0.61f * beat;
			}
			float flare = 0.29f, hook = -0.08f;
			if (upright) {
				flare = 0.22f + 0.04f * side * bias;
				if (armDrive) {
					flare += 0.10f * beat;
					hook += 0.12f * beat;
				}
			} else if (vary) {
				// One arm claws forward, the other trails. Open the elbow
				// on the backswing and pull it in as the hand comes through.
				float drag = side * bias;
				shoulder = std::min(1.10f, shoulder + 0.10f * drag);
				forearm += 0.21f * drag + 0.08f * beat;
				flare += 0.11f * beat + 0.06f * drag;
				hook += 0.14f * drag - 0.13f * beat;
			}
			up = Vec3(side * flare, std::sin(shoulder), -std::cos(shoulder));
			low = Vec3(side * hook, std::sin(forearm), -std::cos(forearm));
		}
		if (held && in->zFlinch && i == in->zGuard.mask - 1) {
			auto tuck = in->zGuard.Apply({up, low}, in->infectedRunTime, 0);
			up = tuck.upper;
			low = tuck.lower;
		}
		if (alert) {
			auto flinch = startle.Apply({up, low}, i);
			up = flinch.upper;
			low = flinch.lower;
		}
		a.upper.Set(joint[1] - joint[0], up);
		a.lower.Set(joint[2] - joint[1], low);
		a.elbow = joint[0] + a.upper.Apply(joint[1] - joint[0]);
		reach[i] = joint[0].y - (a.elbow + a.lower.Apply(joint[2] - joint[1])).y;
		if (legs) {
			Vec3 upper = joint[4] - joint[3], lower = joint[5] - joint[4];
			float gap = joint[5].z - joints[1-i][5].z;
			if (stalk || (brace && in->alertTicks < 2 && InfectedApproach(in, name)))
				swing[i] = zmotion::WalkLeg(in->infectedGait, i, gap * (1 - p.fp.k), upper, lower);
			if (vault)
				swing[i] = zmotion::VaultLeg(i, pull.lead, top[edge[0] ? 0 : 1], joint[3], upper, lower);
			else if (rung)
				swing[i] = zmotion::RungLeg(i, world.m[3][2], world.m[2][2], joint[3], upper, lower, rungWeight);
			else if (brace)
				swing[i] = zmotion::BraceLeg(i, sole[i] - sole[1-i], in->alertTicks, in->lookWeight, upper, lower, swing[i]);
			else if (i == injured)
				swing[i] = hurt.Step(upper, lower);
			else if (!stalk && !limp)
				swing[i] = zmotion::SwingLeg(in->infectedGait, i, run, gap * (1 - p.fp.k), upper, lower);
			if (air.x > 0)
				swing[i] = zmotion::Tuck(swing[i], air, i != (in->zActor & 1), upper, lower);
			if (plant) {
				before[i] = bottom[i] + XformVector(swing[i].foot, world);
				Vec3 up = XformVector({0, 0, 1}, inverse);
				swing[i] = zmotion::PlantSole(swing[i], upper, lower, up, before[i].z - floor[i],
				                              sole[i] - sole[1-i], zmotion::Ease(1 - p.fp.k));
			}
			thigh[i].Set(upper, upper + swing[i].knee);
			shin[i].Set(lower, lower + swing[i].foot - swing[i].knee);
		}
		if (run) {
			// Roll the lifted knee around the hip-to-heel line: narrow,
			// right-leg hitch, or wide bounding steps.
			float lift = std::clamp((joint[5].z - joints[1-i][5].z - 2) / 8, 0.0f, 1.0f);
			float roll = in->infectedGait == 1 ? 0.12f : in->infectedGait == 2 ? (i ? 0.39f : 0.08f) : 0.32f;
			float angle = -side * roll * lift;
			Vec3 axis = Normalize(joint[5] - joint[3]);
			Vec3 tangent = Cross(axis, joint[4] - joint[3]);
			kneeShift[i] = tangent * std::sin(angle) + Cross(axis, tangent) * (1 - std::cos(angle));
			if (extend) {
				if (in->pivotDrag.x || in->pivotDrag.y) {
					// Release the lower heel as the feet pass, never drag the swinging leg.
					float support = std::clamp((joints[1-i][5].z - joint[5].z) / 3, 0.0f, 1.0f);
					drag[i] = XformVector(in->pivotDrag, inverse) * support;
					kneeShift[i] += drag[i] * 0.35f;
				}
				// Local +Y pulls the shoe back. Recover in flight and keep
				// both value and slope continuous across the phase wrap.
				float phase = p.f + i * 0.5f;
				if (phase >= 1)
					phase -= 1;
				auto ease = [phase](float start, float end) {
					float t = std::clamp((phase - start) / (end - start), 0.0f, 1.0f);
					return t * t * (3 - 2 * t);
				};
				if (upright || in->infectedGait == 2) {
					// The right heel is already sliding back as it lands.
					step[i] = in->lowStep * (i ? 2.2f - 4.4f * ease(0.01f, 0.29f) + 4.4f * ease(0.35f, 0.90f)
					                           : -3 + 6 * ease(0, 0.19f) - 4.8f * ease(0.16f, 0.46f) - 1.2f * ease(0.52f, 0.95f));
				} else if (in->infectedGait == 3) {
					// The bent run lands on the opposite half of the cycle.
					step[i] = in->lowStep * (i ? 1.8f - 4.8f * ease(0.02f, 0.36f) + 6 * ease(0.39f, 0.63f) - 1.2f * ease(0.67f, 0.84f)
					                           : 0.5f - 3.5f * ease(0.02f, 0.35f) + 6 * ease(0.36f, 0.55f) - 2.5f * ease(0.52f, 0.84f));
				} else {
					step[i] = in->lowStep * (-3 + 4.5f * ease(0.05f, 0.20f) + 1.5f * ease(0.20f, 0.48f)
					                         - 6 * ease(0.52f, 0.97f));
				}
			}
		}
	}
	// Surfaces and material groups share animated vertices. Transform each once.
	static thread_local std::vector<uint8_t> seen;
	seen.assign(geo.nApos + geo.nAnorm, 0);
	for (const auto &sf : geo.surfaces) {
		if (sf.node < 0)
			continue;
		const std::string &n = f.nodes[sf.node].nameUpper;
		// Keep the wound overlay on the same arc as the limb beneath it.
		bool wound = injured >= 0 && zmotion::LegWound(n) == (1 << injured);
		bool armWound = in->zGuard.mask > 0 && (zmotion::ArmWound(n) & in->zGuard.mask);
		if (!wound && !armWound && (n.size() < 3 || n[0] != '_' || (n[1] != 'L' && n[1] != 'R')))
			continue;
		int side = wound ? injured : n[armWound ? 3 : 1] == 'R';
		const Vec3 *joint = joints[side];
		bool flight = legs && Length(swing[side].foot) > 0;
		bool shoe = (extend || flight) && n.find("FOOT") != std::string::npos;
		bool calf = (run || flight) && n.find("CALF") != std::string::npos;
		if ((run || flight) && (shoe || calf || n.find("THIGH") != std::string::npos)) {
			for (uint16_t ci : sf.tris) {
				if (flight && !shoe) {
					int ni = geo.corners[ci * 3 + 1];
					if (ni >= 0 && !seen[geo.nApos + ni]) {
						seen[geo.nApos + ni] = 1;
						(calf ? shin : thigh)[side].Apply(Vec3(&norm[ni * 3])).Store(&norm[ni * 3]);
					}
				}
				int pi = geo.corners[ci * 3];
				if (pi < 0 || seen[pi])
					continue;
				seen[pi] = 2; // leg, not an arm following the chest
				Vec3 v(&pos[pi * 3]);
				float knee = Length(v - joint[4]);
				float w = shoe ? 0.0f : std::clamp((10 - knee) / 7, 0.0f, 1.0f);
				Vec3 moved = v + kneeShift[side] * w;
				if (flight) {
					// Blend across the knee and ankle. Keep the shoe rigid and
					// leave the existing support correction below independent.
					const auto &arc = swing[side];
					Vec3 offset = arc.foot;
					if (!shoe) {
						Vec3 d = v - joint[3];
						offset = (thigh[side].Apply(d) - d) * zmotion::Ease(Length(d) / 6);
						if (calf) {
							d = v - joint[4];
							Vec3 below = arc.knee + (shin[side].Apply(d) - d);
							offset += (below - offset) * zmotion::Ease((knee - 2) / 4);
							offset += (arc.foot - offset) * zmotion::Ease((knee - 9) / 5);
						}
					}
					moved += offset;
				}
				if (extend && (shoe || calf)) {
					// Translate the shoe rigidly and blend out along the shin.
					float ankle = shoe ? 1.0f : std::clamp((knee - 3) * 0.1f, 0.0f, 1.0f);
					moved.y += step[side] * ankle;
					moved += drag[side] * ankle;
					if (shoe && in->gaitDebug && ++shoes[side] == 1)
						shoeDelta[side] = XformVector(moved - v, world).y;
				}
				moved.Store(&pos[pi * 3]);
			}
			continue;
		}
		bool upper = n.find("BICEP") != std::string::npos;
		if (!upper && n.find("FOREARM") == std::string::npos && n.find("OPEN") == std::string::npos &&
			n.find("CLOSED") == std::string::npos)
			continue;
		const Arm &a = arms[side];
		for (uint16_t ci : sf.tris) {
			int pi = geo.corners[ci * 3], ni = geo.corners[ci * 3 + 1];
			if (pi >= 0 && !seen[pi]) {
				seen[pi] = 1;
				Vec3 base(&pos[pi * 3]);
				Vec3 v = retarget ? Vec3(&armPos[pi * 3]) + shoulderOffset[side] : base;
				Vec3 moved = joint[0] + a.upper.Apply(v - joint[0]);
				if (upper) {
					float w = std::clamp((Length(v - joint[0]) - 4) * 0.25f, 0.0f, 1.0f);
					moved = base + (moved - base) * w;
				} else {
					float w = std::clamp((Length(v - joint[1]) - 2.5f) * 0.3f, 0.0f, 1.0f);
					moved += (a.elbow + a.lower.Apply(v - joint[1]) - moved) * w;
				}
				moved.Store(&pos[pi * 3]);
			}
			if (ni >= 0 && !seen[geo.nApos + ni]) {
				seen[geo.nApos + ni] = 1;
				Vec3 normal(&(retarget ? armNorm : norm)[ni * 3]);
				(upper ? a.upper : a.lower).Apply(normal).Store(&norm[ni * 3]);
			}
		}
	}
	if (hitChest)
		drive += recoil;
	if (vary || coil || air.z > 0 || stalk || alert || crest || ledge || lean.z < 0 || injured >= 0 || hitChest) {
		// Carry the skull and arms rigidly with the shoulders. Blend the
		// displacement down the spine to zero at the pelvis, never the feet.
		float hips = (joints[0][3].z + joints[1][3].z) * 0.5f;
		float chest = std::min(joints[0][0].z, joints[1][0].z) - 3;
		float scale = 1 / std::max(1.0f, chest - hips);
		float lowShift = 0;
		for (uint32_t i = 0; i < geo.nApos; ++i) {
			if (seen[i] == 2)
				continue;
			Vec3 v(&pos[i * 3]);
			float w = seen[i] ? 1.0f : std::clamp((v.z - hips) * scale, 0.0f, 1.0f);
			(v + drive * w).Store(&pos[i * 3]);
			if ((coil || alert || crest || ledge || lean.z < 0 || injured >= 0 || hitChest) && in->gaitDebug && !seen[i] && v.z < hips - 14)
				lowShift = std::max(lowShift, Length(Vec3(&pos[i * 3]) - v));
		}
		if (hitChest && in->gaitDebug)
			Print("CI_ZCHEST %d %.4f %.4f %s %.3f %.3f %.3f %.3f %.2f\n", in->zActor, in->infectedRunTime,
			      in->infectedRunTime - in->zChest.onset, name.c_str(), recoil.x, recoil.y, recoil.z, lowShift,
			      std::chrono::duration<double, std::micro>(Clock::now() - start).count());
		if (ledge && in->gaitDebug)
			Print("CI_ZPULL %d %.4f %.3f\n", in->zActor, in->infectedRunTime, lowShift);
		if (injured >= 0 && in->gaitDebug)
			Print("CI_ZLIMP %d %.4f %d %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", in->zActor,
			      in->infectedRunTime, injured, sole[injured] - sole[1-injured], hurt.load, hurt.lift,
			      drive.x, drive.z, swing[injured].foot.y, swing[injured].foot.z, lowShift);
		if (lean.z < 0 && in->gaitDebug)
			Print("CI_ZWALL %d %.4f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", in->zActor, in->infectedRunTime,
			      wall.x, wall.y, lean.x, lean.z, arms[0].elbow.x - joints[0][0].x,
			      arms[1].elbow.x - joints[1][0].x, lowShift);
		if (crest && in->gaitDebug) {
			Print("CI_CREST %d %.4f %.3f %.3f %.2f %.2f %.2f %.2f %.2f %.3f %.2f\n",
			      in->zActor, in->infectedRunTime, push.ticks, push.weight, drive.x, drive.y, drive.z,
			      reach[0], reach[1], lowShift, std::chrono::duration<double, std::micro>(Clock::now() - start).count());
			// A short climb can switch clips before the final ledge sample.
			// Keep measuring the same world-space wrist across the handoff.
			if (in->zClimbClock && in->zLedge) {
				for (int i = 0; i < 2; ++i) {
					Vec3 wrist = arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]);
					Vec3 hand = XformPoint(wrist + drive, world);
					Print("CI_ZEXIT %d %d %.4f %.2f %.2f %.2f %.2f\n", in->zActor, i, in->infectedRunTime,
					      world.m[3][2], hand.x, hand.y, hand.z);
				}
			}
		}
		if (alert && in->gaitDebug)
			Print("CI_ZALERT %d %d %.4f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.2f\n",
			      in->zActor, in->infectedGait, in->infectedRunTime, startle.recoil, startle.load,
			      drive.x, drive.y, drive.z, reach[0], reach[1], lowShift,
			      std::chrono::duration<double, std::micro>(Clock::now() - start).count());
		if (brace && in->gaitDebug) {
			int i = sole[1] > sole[0];
			float gap = sole[i] - sole[1-i];
			Print("CI_ZBRACE %d %d %.4f %d %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n",
			      in->zActor, in->infectedGait, in->infectedRunTime, i, in->alertTicks, in->lookWeight,
			      gap, gap + swing[i].foot.z, swing[i].foot.y, Length(swing[i].knee), Length(swing[1-i].foot));
		}
		if (coil && in->gaitDebug)
			Print("CI_COIL ent %d hand %c play %.3f age %.3f shift %.3f %.3f %.3f sole %.3f\n",
			      in->gazeActor, name == "STD_MSLASH_N_KP_N" ? 'R' : 'L', in->A, in->infectedRunTime - in->A,
			      drive.x, drive.y, drive.z, lowShift);
	}
	ArmTurn bend;
	if (slouch) {
		// Bend over the upper spine, never the root or the planted legs.
		// The arms already marked in seen follow the shoulders as a unit.
		Vec3 pivot = (joints[0][0] + joints[1][0]) * 0.5f - Vec3(0, 0, 10);
		bend.Set(Vec3(0, 0, 1), Vec3(0.045f * sway, -pitch, 1));
		for (uint32_t i = 0; i < geo.nApos; ++i) {
			if (seen[i] == 2)
				continue;
			Vec3 v(&pos[i * 3]);
			float w = seen[i] ? 1.0f : std::clamp((v.z - pivot.z + 5) / 9, 0.0f, 1.0f);
			if (w > 0)
				(v + (pivot + bend.Apply(v - pivot) - v) * w).Store(&pos[i * 3]);
		}
		if (in->gaitDebug) {
			double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
			Print("CI_SLOUCH gait %d walk %d pitch %.3f drop %.3f %.3f us %.2f\n", in->infectedGait, walk,
			      pitch, -bend.Apply(Normalize(arms[0].elbow - joints[0][0])).z,
			      -bend.Apply(Normalize(arms[1].elbow - joints[1][0])).z, us);
			if (injured >= 0) {
				int i = 1 - injured;
				Vec3 wrist = bend.Apply(arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]) - joints[i][0]);
				Print("CI_ZOUT %d %.4f %d %.4f %.4f %.3f %.3f %.3f %.3f\n", in->zActor, in->infectedRunTime,
				      i, hurt.load, windup[i], wrist.x, wrist.y, wrist.z, balanceUs);
			}
			if (in->zActor && name == "STD_A_DWN_P_2") {
				for (int i = 0; i < 2; ++i) {
					Vec3 wrist = bend.Apply(arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]) - joints[i][0]);
					Print("CI_ZREST %d %d %.4f %.4f %d %.3f %.3f %.3f %.2f\n", in->zActor, i,
					      in->infectedRunTime, in->A, in->gazeTarget, wrist.x, wrist.y, wrist.z, us);
				}
			}
		}
	}
	if (held && in->gaitDebug) {
		double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
		for (int i = 0; i < 2; ++i) {
			const auto &j = joints[i];
			Vec3 wrist = arms[i].elbow + arms[i].lower.Apply(j[2] - j[1]) - j[0];
			if (slouch)
				wrist = bend.Apply(wrist);
			Print("CI_ZFLINCH %d %.4f %d %d %.4f %s %.3f %.3f %.3f %.2f\n", in->zActor,
			      in->infectedRunTime, i, in->zGuard.mask - 1, in->infectedRunTime - in->zGuard.onset,
			      name.c_str(), wrist.x, wrist.y, wrist.z, us);
		}
	}
	if (plant && in->zSettle && !alert && !brace) {
		// Read the actual post-IK contacts. Translate the legs together,
		// absorbing the displacement along the spine below the shoulders.
		float left = XformPoint(Vec3(&pos[contact[0] * 3]), world).z - floor[0];
		float right = XformPoint(Vec3(&pos[contact[1] * 3]), world).z - floor[1];
		float drop = zmotion::Settle(left, right, zmotion::Ease(1 - p.fp.k));
		if (drop > .001f) {
			Vec3 shift = XformVector({0, 0, -drop}, inverse);
			float hip = std::max(joints[0][3].z, joints[1][3].z) + 2;
			float chest = std::min(joints[0][0].z, joints[1][0].z) - 3;
			float scale = 1 / std::max(1.f, chest - hip);
			for (uint32_t i = 0; i < geo.nApos; ++i) {
				Vec3 v(&pos[i * 3]);
				if (seen[i] == 1 || (seen[i] != 2 && v.z >= chest))
					continue;
				float w = seen[i] == 2 ? 1 : 1 - zmotion::Ease((v.z - hip) * scale);
				(v + shift * w).Store(&pos[i * 3]);
			}
		}
	}
	if (in->gaitDebug && (cycle || strike || climb)) {
		double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
		if (climb && !ledge && in->zGrip) {
			for (int i = 0; i < 2; ++i) {
				Vec3 wrist = arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]);
				Print("CI_ZGRIP %d %.4f %d %.3f %.3f %.3f %.3f %.3f\n", in->zActor, in->infectedRunTime, i,
				      zmotion::ClimbPhase(i, world.m[3][2]), depth[i], depth[i] + wrist.y, XformPoint(wrist, world).z, clearance[i]);
			}
		}
		if (plant) {
			for (int i = 0; i < 2; ++i) {
				Vec3 after = XformPoint(Vec3(&pos[contact[i] * 3]), world);
				Print("CI_ZSOLE %d %.4f %d %d %.3f %.3f %.3f %.4f %.4f\n", in->zActor, in->infectedRunTime,
				      in->infectedGait, i, floor[i], before[i].z - floor[i], after.z - floor[i],
				      after.x - before[i].x, after.y - before[i].y);
			}
		}
		if (stalk)
			Print("CI_ZWALK %d %d %.4f %.3f %.3f %.3f\n", in->zActor, in->infectedGait,
			      in->infectedRunTime, drive.x, drive.y, drive.z);
		if (balance)
			Print("CI_ZAIR %d %.4f %.2f %.3f %.3f %.3f %.2f %.2f\n", in->zActor, in->infectedRunTime,
			      in->zAir.last, air.x, air.y, air.z, landing.y, landing.z);
		Print("CI_ZM %d %d %s %.4f %.4f %.3f %.2f %.2f %.2f %.2f %.2f\n", in->zActor, in->infectedGait,
		      climb ? "climb" : strike ? "strike" : run ? "run" : limp ? "limp" : "walk",
		      in->infectedRunTime, in->infectedRunTime - in->A, p.f, reach[0], reach[1],
		      world.m[3][2], in->zBank, us);
		if (rush && in->zAccent)
			Print("CI_ZACCENT %d %d %.4f %.4f %.4f %.4f %.3f\n", in->zActor, in->infectedGait,
			      in->infectedRunTime, armAge, accent[0], accent[1], ready);
		if (guarded >= 0) {
			const auto &a = arms[guarded];
			const auto &j = joints[guarded];
			Vec3 wrist = a.elbow + a.lower.Apply(j[2] - j[1]) - j[0];
			Print("CI_ZGUARD %d %.4f %d %.4f %.3f %.3f %.3f %.3f\n", in->zActor, in->infectedRunTime,
			      guarded, in->infectedRunTime - in->zGuard.onset, ready, wrist.x, wrist.y, wrist.z);
		}
		if (injured >= 0 && in->zWindup && in->zReady && in->infectedClaws)
			Print("CI_ZWINDUP %d %.4f %d %.3f %.3f %.2f %.2f\n", in->zActor, in->infectedRunTime,
			      injured, windup[0], windup[1], reach[0], reach[1]);
		if (prepare)
			Print("CI_READY %d %.4f %d %.4f %.3f %.2f %.2f\n", in->zActor, in->infectedRunTime,
			      strike, in->infectedRunTime - in->A, ready, reach[0], reach[1]);
		if (combo >= 0) {
			int i = name == "STD_MSLASH_N_KP_N";
			Vec3 wrist = arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]) - joints[i][0];
			Print("CI_COMBO %d %d %d %.4f %.4f %.3f %.3f %.3f %.3f\n", in->zActor, i, combo,
			      in->A, in->infectedRunTime - in->A, wrist.x, wrist.y, wrist.z, reach[i] - reach[1-i]);
			int j = 1 - i;
			Vec3 freeHand = arms[j].elbow + arms[j].lower.Apply(joints[j][2] - joints[j][1]) - joints[j][0];
			Print("CI_ZFREE %d %d %.4f %.4f %.3f %.3f %.3f\n", in->zActor, j, in->A,
			      in->infectedRunTime - in->A, freeHand.x, freeHand.y, freeHand.z);
		}
		if (legs && !rung) {
			for (int i = 0; i < 2; ++i) {
				const auto &arc = swing[i];
				Print("CI_ZLEG %d %d %d %d %.4f %.3f %.3f %.3f %.3f %.3f %.3f\n", in->zActor,
				      in->infectedGait, run, i, in->infectedRunTime, p.f, joints[i][5].z - joints[1-i][5].z,
				      Length(arc.knee), arc.foot.x, arc.foot.y, arc.foot.z);
			}
		}
		if (climb) {
			for (int i = 0; i < 2; ++i) {
				Vec3 wrist = arms[i].elbow + arms[i].lower.Apply(joints[i][2] - joints[i][1]);
				Vec3 grip = XformPoint(wrist + drive, world);
				if (edge[i])
					Print("CI_ZLEDGE %d %.4f %d %.2f %.2f %.2f %.2f %.2f %.2f\n", in->zActor,
					      in->infectedRunTime, i, edge[i], top[i], wrist.y + drive.y + edge[i],
					      wrist.z + drive.z - top[i], drive.y, drive.z);
				Print("CI_GRIP %d %d %.4f %.2f %.2f %.2f %.2f\n", in->zActor, i, in->infectedRunTime,
				      world.m[3][2], grip.x, grip.y, grip.z);
				if (vault)
					Print("CI_ZVAULT %d %.4f %d %d %.2f %.2f %.2f %.2f %.2f\n", in->zActor,
					      in->infectedRunTime, i, pull.lead, top[edge[0] ? 0 : 1], joints[i][4].z + swing[i].knee.z,
					      joints[i][5].z + swing[i].foot.z, Length(swing[i].knee), Length(swing[i].foot));
				else if (rung)
					Print("CI_RUNG %d %d %.4f %.3f %.5f %.4f %.3f %.3f %.3f\n", in->zActor, i,
					      in->infectedRunTime, world.m[3][2], zmotion::ClimbPhase(1 - i, world.m[3][2]),
					      rungWeight, XformPoint(joints[i][5], world).z,
					      XformPoint(joints[i][5] + swing[i].foot, world).z, Length(swing[i].knee));
			}
		}
	}
	if (claw && in->gaitDebug) {
		double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
		Print("CI_CLAW ent %d clip %s play %.3f age %.3f phase %.3f reach %.2f %.2f us %.2f\n",
		      in->gazeActor, name.c_str(), in->A, in->infectedRunTime - in->A, p.f, reach[0], reach[1], us);
	}
	if (run && in->gaitDebug) {
		double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
		Print("CI_FERAL gait %d phase %.3f left %.2f right %.2f knees %.2f %.2f us %.2f\n",
			in->infectedGait, p.f, reach[0], reach[1], Length(kneeShift[0]), Length(kneeShift[1]), us);
		for (int i = 0; i < 2; ++i) {
			Vec3 arm = Normalize(arms[i].elbow - joints[i][0]);
			Print("CI_ARM gait %d side %d phase %.3f lateral %.3f drop %.3f knee %.2f reach %.2f\n",
			      in->infectedGait, i, p.f, arm.x, -arm.z, joints[i][4].y - joints[1-i][4].y, reach[i]);
		}
		Vec3 left = XformPoint(joints[0][5], world);
		Vec3 right = XformPoint(joints[1][5], world);
		Print("CI_CONTACT gait %d t %.4f y %.3f left %.3f %.3f right %.3f %.3f\n",
		      in->infectedGait, time, world.m[3][1], left.y, left.z, right.y, right.z);
		if (extend)
			Print("CI_STEPFIT dy %.4f %.4f vertices %d %d\n", shoeDelta[0], shoeDelta[1], shoes[0], shoes[1]);
		Vec3 forward = XformVector(Vec3(0, -1, 0), world);
		Vec3 l = left - forward * step[0], r = right - forward * step[1];
		l += XformVector(drag[0], world);
		r += XformVector(drag[1], world);
		Print("CI_FOOTXY ent %d t %.4f root %.3f %.3f forward %.4f %.4f L %.3f %.3f %.3f R %.3f %.3f %.3f\n",
		      in->gazeActor, time, world.m[3][0], world.m[3][1], forward.x, forward.y, l.x, l.y, l.z, r.x, r.y, r.z);
	}
	if (armDrive && in->gaitDebug) {
		for (int i = 0; i < 2; ++i) {
			Vec3 upper = arms[i].elbow - joints[i][0];
			Vec3 lower = arms[i].lower.Apply(joints[i][2] - joints[i][1]);
			float bend = std::acos(std::clamp(Dot(Normalize(upper), Normalize(lower)), -1.0f, 1.0f));
			Print("CI_ARMDRIVE gait %d side %d sprint %d bend %.2f down %.2f\n",
			      in->infectedGait, i, run, bend * 57.29578f, -upper.z - lower.z);
		}
	}
}

// Apply before XF so the ground bolt and the mesh use the same pose.
static void InfectedPushOff(const Inst *in, const DrawCtx &c, Pose &p)
{
	const GhbFile &f = *p.file;
	// The first running snapshot already includes a step. Fade the claw
	// during that interval, not for another full blend after the first draw.
	if (in->infectedPushOff && in->xfOneShot && p.fp.k > 0 && in->infectedGait &&
	    !in->paused && !in->reverse && in->mode == 0 && InfectedSprint(in, p.seq->nameUpper)) {
		if (InfectedClawExit(in, f)) {
			float remaining = std::clamp((in->A - c.time) / 0.1f, 0.0f, 1.0f);
			float old = p.fp.k;
			p.fp.k = std::min(old, remaining * remaining * (3 - 2 * remaining));
			if (in->gaitDebug)
				Print("CI_PUSH gait %d t %.4f play %.4f old %.4f new %.4f\n",
				      in->infectedGait, c.time, in->A, old, p.fp.k);
		}
	}
}

static void DrawOwn(Inst *in, DrawCtx &c, const Pose &p, const Matrix4 &W)
{
	const GhoulGLTable *g = c.g;
	GhoulRenderParams *P = c.P;
	GhbFile &f = *p.file;
	Object *o = in->obj;
	if (!f.hasGeometry)
		return;
	std::vector<float> apos, anorm, atex;
	EvalGeometry(f, p.fp, apos, anorm, atex);
	const GhbGeometry &geo = f.geo;
	Matrix4 Wi = MatInverse(W);
	if (in->rag) {
		in->rag->Mesh(f,apos,&anorm);
		if (in->rag->debug && !c.shadowOnly)
			Print("RD_DRAW %d %.4f frame %u head %.2f\n",in->id,c.time,in->rag->frame,
			      XformPoint(RagPose::Skin(*in->rag).dst[12],W).z);
	} else if (in->infectedGait)
		InfectedStride(in, p, c.time, W, Wi, apos, anorm);
	Vec3 viewerModel = XformPoint(Vec3(P->viewOrigin), Wi);

	// shadow-only: positions feed the mask
	if (c.shadowOnly || c.wantMask)
	{
		for (auto &sf : geo.surfaces)
		{
			if (sf.node < 0)
				continue;
			const GhbNode &nd = f.nodes[sf.node];
			int part = o->PartOfNode(&f, sf.node);
			if ((part && !in->PartShown(part)) || !nd.visible.At(p.dominant))
				continue;
			if (!c.wantMask)
				continue;
			for (size_t k = 0; k + 2 < sf.tris.size(); k += 3)
			{
				Vec3 v[3];
				for (int j = 0; j < 3; j++)
				{
					int pi = geo.corners[sf.tris[k + j] * 3];
					Vec3 mp = pi < 0 ? Vec3(&geo.pos[(size_t)~pi * 3]) : Vec3(&apos[(size_t)pi * 3]);
					v[j] = XformPoint(mp, W);
				}
				StampTriangle(c, v[0], v[1], v[2]);
			}
		}
		if (c.shadowOnly)
			return;
	}

	// ---- lights for this instance
	RenderCache &rc = in->rc;
	if (rc.valid && c.time - rc.lastDraw > 0.15f)
		rc.Reset();
	bool first = !rc.valid;
	Vec3 color(P->lightColor);
	std::vector<ActiveLight> lights;
	Vec3 ambient;
	bool dynAllowed = !P->noDynamicLights && !c.shadowOnly;
	// model (file) lights (SPEC-AMEND-006 I1c.3): the gather pass of Inst::Draw collected the world-flag-0 light
	// nodes of the whole hierarchy into one shared list (world space) and exported the WORLD_* ones; every
	// instance takes the shared lights that reach its box. I1c.
	Box3 worldBox;
	int own = 0;
	if (dynAllowed)
	{
		const BoundsRec &bb = p.file->bounds;
		bool boxed = !bb.infinite && !bb.empty;
		for (const ActiveLight &sl : c.shared)
		{
			ActiveLight a = sl;
			a.pos = XformPoint(sl.pos, Wi); // into this instance's model space (where the ranges apply)
			if (boxed)
			{
				// the light reaches the box when its distance to the box is at most its end range
				float d2 = 0.0f;
				for (int k = 0; k < 3; k++)
				{
					float v = a.pos[k] < bb.mn[k] ? bb.mn[k] - a.pos[k] : (a.pos[k] > bb.mx[k] ? a.pos[k] - bb.mx[k] : 0.0f);
					d2 += v * v;
				}
				if (d2 > a.end * a.end)
					continue;
			}
			lights.push_back(a);
			own++;
		}
		if (std::find(c.gathered.begin(), c.gathered.end(), in) != c.gathered.end())
			worldBox.AddBox(f.bounds, W);
	}
	if (P->dirValid)
	{
		// probe method: smoothed colour and vector, ambient 0.5 S and one wrap light
		Vec3 dv(P->lightDir);
		if (first || !rc.smoothInit)
		{
			rc.probeS = color;
			rc.probeV = dv;
			rc.smoothInit = true;
		}
		else
		{
			rc.probeS = rc.probeS * 0.9f + color * 0.1f;
			rc.probeV = rc.probeV * 0.9f + dv * 0.1f;
		}
		ambient = rc.probeS * 0.5f;
		ActiveLight w;
		w.kind = kWrap;
		w.color = rc.probeS * 0.5f;
		w.dir = Normalize(XformVector(Normalize(rc.probeV), Wi));
		w.pos = XformPoint(Vec3(P->origin) + rc.probeV, Wi);
		lights.push_back(w);
	}
	else if (P->useGLLights)
	{
		ambient = color * G().gs.lightAmbient;
		int maxL = P->maxLights < 1 ? 1 : (P->maxLights > 8 ? 8 : P->maxLights);
		GatherWorldLights(in, c, Vec3(P->origin), maxL, own, lights, Wi, P->fastLights != 0);
	}
	else
		ambient = color;
	if (dynAllowed && worldBox.any)
	{
		for (auto &d : in->sys->dynLights)
		{
			Vec3 o3(d.origin);
			bool inside = true;
			for (int a = 0; a < 3; a++)
				if (o3[a] < worldBox.mn[a] - d.radius || o3[a] > worldBox.mx[a] + d.radius)
					inside = false;
			if (!inside)
				continue;
			ActiveLight a;
			a.color = Vec3(d.color);
			a.radius = d.radius;
			if (P->fastLights)
			{
				Vec3 dd = o3 - Vec3(P->origin);
				float dist = Length(dd);
				if (dist > d.radius || dist <= 0)
					continue;
				a.kind = kDirectional;
				a.dir = Normalize(XformVector(dd * (1.0f / dist), Wi));
				a.color = a.color * (dist <= 0.75f * d.radius ? 1.0f : (d.radius - dist) / (0.25f * d.radius));
			}
			else
			{
				a.kind = kPoint;
				a.pos = XformPoint(o3, Wi);
			}
			lights.push_back(a);
		}
	}
	rc.valid = true;
	rc.lastDraw = c.time;
	bool hw = P->hardwareLights && !lights.empty();

	g->PushMatrix();
	GlMatrix(g, W);
	g->TexEnvf(gl::TEXTURE_ENV, gl::TEXTURE_ENV_MODE, (float)gl::MODULATE);
	bool mirrored = MatDet3(W) < 0.0f;
	float alphaInst = in->tint[3] / 255.0f;
	Vec3 tint(in->tint[0] / 255.0f, in->tint[1] / 255.0f, in->tint[2] / 255.0f);
	bool tinted = Dot(tint - Vec3(1, 1, 1), tint - Vec3(1, 1, 1)) > 0.1f;
	bool sysSpec = o->specular && P->specular;

	if (hw)
	{
		float amb[4] = {ambient.x, ambient.y, ambient.z, 1.0f};
		g->LightModelfv(gl::LIGHT_MODEL_AMBIENT, amb);
		int n = 0;
		for (auto &l : lights)
		{
			if (n >= 8)
				break;
			unsigned int id = gl::LIGHT0 + n;
			// black box (F5, the original's Ghoul GL-table trace, orig1.dm2, ghl_light_method 3): an OpenGL world
			// light's DIFFUSE and SPECULAR are its colour x (1 - LIGHT_AMBIENT) - 0.4 with the default 0.6, 0.2 after
			// `gserver LIGHT_AMBIENT 0.8`, 0.8 after 0.2, constant over time (no fade). Model omni lights keep their
			// colour (SPEC-012 GL rules; not observed). OPEN_QUESTIONS F5 6.
			float hwk = l.kind == kModelOmni ? 1.0f : 1.0f - G().gs.lightAmbient;
			float col[4] = {l.color.x * hwk, l.color.y * hwk, l.color.z * hwk, 1.0f};
			g->Lightfv(id, gl::DIFFUSE, col);
			g->Lightfv(id, gl::SPECULAR, col);
			Vec3 lp = l.kind == kDirectional || l.kind == kWrap ? l.dir : l.pos;
			float pos[4] = {lp.x, lp.y, lp.z, (P->glDirectional || l.kind == kDirectional || l.kind == kWrap) ? 0.0f : 1.0f};
			g->Lightfv(id, gl::POSITION, pos);
			float lin = 0.0f;
			if (P->glAttenuation)
				// SPEC-AMEND-005 I4b.5: world/dynamic lights get 1 / radius (was 0.75 / radius) (I4c)
				lin = l.kind == kModelOmni ? (l.start > 0 ? 1.0f / l.start : 0.0f) : (l.radius > 0 ? 1.0f / l.radius : 0.0f);
			g->Lightf(id, gl::LINEAR_ATTENUATION, lin);
			g->Lightf(id, gl::QUADRATIC_ATTENUATION, 0.0f);
			g->Enable(id);
			n++;
		}
		g->Enable(gl::LIGHTING);
	}

	int lastGroupMat = -1;
	(void)lastGroupMat;
	for (auto &sf : geo.surfaces)
	{
		if (sf.node < 0 || sf.material >= f.materials.size())
			continue;
		const GhbNode &nd = f.nodes[sf.node];
		int part = o->PartOfNode(&f, sf.node);
		if (part && !in->PartShown(part))
			continue;
		if (!nd.visible.At(p.dominant))
			continue;
		f.usedNodes[sf.node] = 1; // gserver USAGE
		const GhbMaterial &m = f.materials[sf.material];
		float opacity = BlendF(m.opacity, p.fp);
		float alpha = opacity * alphaInst;
		if (alpha < 0.01f)
			continue;
		// texture: per-frame image index + the instance's skin index for the material
		int mid = o->MaterialOf(&f, (int)sf.material);
		ImageList *list = o->SlotList(&f, (int)sf.material, 0);
		Texture *tex = nullptr;
		const GhbSlot &s0 = m.slots[0];
		if (list)
		{
			int skin = 0;
			if (mid)
			{
				auto it = in->skinOverrides.find(std::make_pair(mid, part));
				if (it == in->skinOverrides.end())
					it = in->skinOverrides.find(std::make_pair(mid, 0));
				if (it != in->skinOverrides.end())
					skin = it->second;
			}
			int skinIndex = skin ? std::max(0, o->SkinImage(skin)) : 0;
			int img = (int)s0.image.At(p.dominant) + skinIndex;
			tex = ListTexture(list, img, true);
		}
		bool textured = tex && tex->decoded && s0.hasTexture;
		Vec3 base = textured ? Vec3(1, 1, 1) : Blend(m.diffuse, p.fp);
		if (tinted)
			base = Vec3(base.x * tint.x, base.y * tint.y, base.z * tint.z);
		float selfIllum = BlendF(m.selfIllum, p.fp);
		Vec3 cmul(1, 1, 1);
		bool fogOff = false;
		if (m.blend == 1)
		{
			if (P->fogVisibility < 1.0f)
			{
				alpha *= P->fogVisibility;
				fogOff = true;
			}
			if (alpha < 1.0f)
			{
				cmul = Vec3(alpha, alpha, alpha);
				alpha = 1.0f;
			}
		}
		bool blend = m.alphaTexture || alpha < 0.99f || m.blend != 0;
		// state
		if (m.twoSided)
			g->Disable(gl::CULL_FACE);
		else
		{
			g->Enable(gl::CULL_FACE);
			g->CullFace(mirrored ? gl::FRONT : gl::BACK);
		}
		if (blend)
		{
			g->Enable(gl::BLEND);
			if (m.blend == 1)
				g->BlendFunc(gl::ONE, gl::ONE);
			else
				g->BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
			g->DepthMask(0);
			g->Enable(gl::POLYGON_OFFSET_FILL);
			g->PolygonOffset(G().polyFactor, G().polyUnits);
			g->Enable(gl::ALPHA_TEST);
			g->AlphaFunc(gl::GREATER, 0.0f);
		}
		else
		{
			g->Disable(gl::BLEND);
			g->DepthMask(1);
			g->Disable(gl::POLYGON_OFFSET_FILL);
			g->Disable(gl::ALPHA_TEST);
		}
		if (fogOff)
			g->Disable(gl::FOG);
		if (textured)
		{
			g->Enable(gl::TEXTURE_2D);
			BindTexture(tex, s0.tileU, s0.tileV);
		}
		else
			g->Disable(gl::TEXTURE_2D);
		if (s0.environment)
		{
			g->TexGeni(gl::S, gl::TEXTURE_GEN_MODE, gl::SPHERE_MAP);
			g->TexGeni(gl::T, gl::TEXTURE_GEN_MODE, gl::SPHERE_MAP);
			g->Enable(gl::TEXTURE_GEN_S);
			g->Enable(gl::TEXTURE_GEN_T);
		}
		bool uvMatrix = !s0.staticUV && !P->noTextureStack && textured;
		if (uvMatrix)
		{
			Matrix4 um;
			if (s0.uv.constant || s0.uv.v.size() <= 1)
				um = s0.uv.v[0];
			else if (p.adjacent)
			{
				const Matrix4 &a = s0.uv.At(p.fp.a), &b = s0.uv.At(p.fp.b);
				for (int r = 0; r < 4; r++)
					for (int k = 0; k < 4; k++)
						um.m[r][k] = b.m[r][k] + (a.m[r][k] - b.m[r][k]) * p.fp.w;
			}
			else
				um = s0.uv.At(p.fp.a);
			g->MatrixMode(gl::TEXTURE);
			g->PushMatrix();
			g->LoadMatrixf(&um.m[0][0]);
			g->MatrixMode(gl::MODELVIEW);
		}
		// specular term (SPEC-AMEND-005 I3.7: a level of exactly 0.051 counts as on; I1c)
		float gloss = BlendF(m.gloss, p.fp), level = BlendF(m.specLevel, p.fp);
		bool spec = sysSpec && gloss > 0.0f && level >= 0.051f && selfIllum < 0.99f;
		float expo = std::pow(2.0f, 10.0f * gloss);
		Vec3 specColor = Blend(m.specular, p.fp);
		// I1c: SPEC-AMEND-006 I1c.9 - with OpenGL lights a specular material with a specular map is drawn twice:
		// first the map, opaque, lit by the specular term only (black ambient/diffuse, negated polygon offset),
		// then the base texture added (ONE, ONE) lit by ambient/diffuse/emission only
		Texture *hwSpecTex = nullptr;
		if (hw && spec)
		{
			ImageList *sl = o->SlotList(&f, (int)sf.material, 1);
			hwSpecTex = sl ? ListTexture(sl, (int)m.slots[1].image.At(p.dominant), true) : nullptr;
			if (hwSpecTex && !hwSpecTex->decoded)
				hwSpecTex = nullptr;
		}
		if (hw)
		{
			float shin = 4.0f * expo;
			float spc[4] = {specColor.x * level, specColor.y * level, specColor.z * level, opacity};
			float zero4[4] = {0.0f, 0.0f, 0.0f, 1.0f};
			if (hwSpecTex)
			{
				g->Enable(gl::TEXTURE_2D);
				BindTexture(hwSpecTex, m.slots[1].tileU, m.slots[1].tileV);
				g->Color4f(1.0f, 1.0f, 1.0f, alpha);
				g->Enable(gl::POLYGON_OFFSET_FILL);
				g->PolygonOffset(-G().polyFactor, -G().polyUnits);
				float amb[4] = {0.0f, 0.0f, 0.0f, alpha};
				g->Materialfv(gl::FRONT_AND_BACK, gl::AMBIENT_AND_DIFFUSE, amb);
				g->Materialfv(gl::FRONT_AND_BACK, gl::EMISSION, zero4);
				if (shin <= 128.0f)
					g->Materialf(gl::FRONT_AND_BACK, gl::SHININESS, shin);
				g->Materialfv(gl::FRONT_AND_BACK, gl::SPECULAR, spc);
			}
			else
			{
				float amb[4] = {base.x, base.y, base.z, alpha};
				g->Materialfv(gl::FRONT_AND_BACK, gl::AMBIENT_AND_DIFFUSE, amb);
				float em[4] = {selfIllum * base.x, selfIllum * base.y, selfIllum * base.z, alpha};
				g->Materialfv(gl::FRONT_AND_BACK, gl::EMISSION, em);
				if (spec)
				{
					if (shin <= 128.0f)
						g->Materialf(gl::FRONT_AND_BACK, gl::SHININESS, shin);
					g->Materialfv(gl::FRONT_AND_BACK, gl::SPECULAR, spc);
				}
				else
				{
					g->Materialf(gl::FRONT_AND_BACK, gl::SHININESS, 0.0f);
					g->Materialfv(gl::FRONT_AND_BACK, gl::SPECULAR, zero4);
				}
			}
		}
		std::vector<Vec3> specs;
		// SPEC-AMEND-005 I3.7 (software lighting): the specular colour is white when slot 1 has a texture (the map
		// supplies the colour), else the material's; either way times the render-parameter fog visibility
		Texture *swSpecTex = nullptr;
		Vec3 swSpecColor = specColor;
		if (spec && !hw)
		{
			specs.reserve(sf.tris.size());
			ImageList *sl = o->SlotList(&f, (int)sf.material, 1);
			swSpecTex = sl ? ListTexture(sl, (int)m.slots[1].image.At(p.dominant), true) : nullptr;
			if (swSpecTex && !swSpecTex->decoded)
				swSpecTex = nullptr;
			if (swSpecTex)
				swSpecColor = Vec3(1, 1, 1);
			swSpecColor = swSpecColor * P->fogVisibility;
		}
		// GFX-modern bloom (SPEC-AMEND-016 R16.7): self-illumination and additive materials as drawn; the
		// specular map pass of a two-pass material is not a light
		float bloomSource = std::max(selfIllum, m.blend == 1 ? 1.0f : 0.0f);
		if (!hwSpecTex)
			BloomSource(g, bloomSource);
		if (g->FlushState)
			g->FlushState();
		// sprite / spriteball nodes face the viewer (about local Y; spriteball also pitches about local X)
		bool billboard = nd.sprite;
		if (billboard)
		{
			Matrix4 N, Ni;
			f.NodeMatrixPose(nd, p.fp, N);
			Ni = MatInverse(N);
			Vec3 v = Normalize(XformPoint(viewerModel, Ni));
			g->PushMatrix();
			GlMatrix(g, N);
			g->Rotatef(-std::atan2(-v.z, -v.x) * 57.2957795f - 90.0f, 0, 1, 0);
			if (nd.spriteball)
				g->Rotatef(std::atan2(-v.y, std::sqrt(v.x * v.x + v.z * v.z)) * 57.2957795f, 1, 0, 0);
			GlMatrix(g, Ni);
		}
		g->Begin(gl::TRIANGLES);
		for (uint16_t ci : sf.tris)
		{
			int pi = geo.corners[ci * 3], ni = geo.corners[ci * 3 + 1], ti = geo.corners[ci * 3 + 2];
			Vec3 pos = pi < 0 ? Vec3(&geo.pos[(size_t)~pi * 3]) : Vec3(&apos[(size_t)pi * 3]);
			Vec3 nrm = ni < 0 ? Vec3(&geo.norm[(size_t)~ni * 3]) : Vec3(&anorm[(size_t)ni * 3]);
			float u = 0, v = 0;
			if (ti < 0)
			{
				u = geo.uv[(size_t)~ti * 2];
				v = geo.uv[(size_t)~ti * 2 + 1];
			}
			else if ((size_t)ti * 2 + 1 < atex.size())
			{
				u = atex[(size_t)ti * 2];
				v = atex[(size_t)ti * 2 + 1];
			}
			if (hw)
				g->Normal3f(nrm.x, nrm.y, nrm.z);
			else
			{
				Vec3 so;
				Vec3 lc = LightVertex(pos, nrm, ambient, lights, spec, viewerModel, expo, level, swSpecColor, so);
				lc += Vec3(selfIllum, selfIllum, selfIllum);
				Vec3 col(ClampF(lc.x * base.x * cmul.x, 0, 1), ClampF(lc.y * base.y * cmul.y, 0, 1),
					ClampF(lc.z * base.z * cmul.z, 0, 1));
				g->Color4f(col.x, col.y, col.z, alpha);
				if (spec)
					specs.push_back(so);
			}
			g->TexCoord2f(u, v);
			g->Vertex3f(pos.x, pos.y, pos.z);
		}
		g->End();
		G().stats.meshes++;
		G().stats.triangles += (int)(sf.tris.size() / 3);
		G().stats.trianglesTotal += (int)(sf.tris.size() / 3);
		// I1c: SPEC-AMEND-006 I1c.9, the base pass of a two-pass hardware-lit material, additive
		if (hwSpecTex)
		{
			g->Disable(gl::POLYGON_OFFSET_FILL);
			if (textured)
			{
				g->Enable(gl::TEXTURE_2D);
				BindTexture(tex, s0.tileU, s0.tileV);
			}
			else
				g->Disable(gl::TEXTURE_2D);
			g->Enable(gl::BLEND);
			g->BlendFunc(gl::ONE, gl::ONE);
			g->DepthMask(0);
			float amb[4] = {base.x, base.y, base.z, opacity};
			g->Materialfv(gl::FRONT_AND_BACK, gl::AMBIENT_AND_DIFFUSE, amb);
			float em[4] = {selfIllum * base.x, selfIllum * base.y, selfIllum * base.z, opacity};
			g->Materialfv(gl::FRONT_AND_BACK, gl::EMISSION, em);
			g->Materialf(gl::FRONT_AND_BACK, gl::SHININESS, 0.0f);
			float zero4[4] = {0.0f, 0.0f, 0.0f, 1.0f};
			g->Materialfv(gl::FRONT_AND_BACK, gl::SPECULAR, zero4);
			BloomSource(g, bloomSource);
			if (g->FlushState)
				g->FlushState();
			g->Begin(gl::TRIANGLES); // a billboard's matrix of the first pass is still on the stack
			for (uint16_t ci : sf.tris)
			{
				int pi = geo.corners[ci * 3], ni = geo.corners[ci * 3 + 1], ti = geo.corners[ci * 3 + 2];
				Vec3 pos = pi < 0 ? Vec3(&geo.pos[(size_t)~pi * 3]) : Vec3(&apos[(size_t)pi * 3]);
				Vec3 nrm = ni < 0 ? Vec3(&geo.norm[(size_t)~ni * 3]) : Vec3(&anorm[(size_t)ni * 3]);
				float u = 0, v = 0;
				if (ti < 0)
				{
					u = geo.uv[(size_t)~ti * 2];
					v = geo.uv[(size_t)~ti * 2 + 1];
				}
				else if ((size_t)ti * 2 + 1 < atex.size())
				{
					u = atex[(size_t)ti * 2];
					v = atex[(size_t)ti * 2 + 1];
				}
				g->Normal3f(nrm.x, nrm.y, nrm.z);
				g->TexCoord2f(u, v);
				g->Vertex3f(pos.x, pos.y, pos.z);
			}
			g->End();
			g->Disable(gl::BLEND);
			g->DepthMask(1);
			g->Disable(gl::POLYGON_OFFSET_FILL);
		}
		// specular pass (slot 1 = specular map when present), additive (SPEC-AMEND-005 I3.7)
		if (spec && !specs.empty())
		{
			if (swSpecTex)
			{
				g->Enable(gl::TEXTURE_2D);
				BindTexture(swSpecTex, m.slots[1].tileU, m.slots[1].tileV);
			}
			else
				g->Disable(gl::TEXTURE_2D);
			g->Enable(gl::BLEND);
			g->BlendFunc(gl::ONE, gl::ONE);
			g->DepthMask(0);
			g->Enable(gl::POLYGON_OFFSET_FILL);
			g->PolygonOffset(G().polyFactor, G().polyUnits);
			if (g->FlushState)
				g->FlushState();
			g->Begin(gl::TRIANGLES);
			size_t k = 0;
			for (uint16_t ci : sf.tris)
			{
				int pi = geo.corners[ci * 3], ti = geo.corners[ci * 3 + 2];
				Vec3 pos = pi < 0 ? Vec3(&geo.pos[(size_t)~pi * 3]) : Vec3(&apos[(size_t)pi * 3]);
				const Vec3 &sc = specs[k++];
				g->Color4f(ClampF(sc.x, 0, 1), ClampF(sc.y, 0, 1), ClampF(sc.z, 0, 1), 1.0f);
				if (ti < 0)
					g->TexCoord2f(geo.uv[(size_t)~ti * 2], geo.uv[(size_t)~ti * 2 + 1]);
				g->Vertex3f(pos.x, pos.y, pos.z);
			}
			g->End();
			// state restored: blend off, (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), offset off, depth writes on (I3.7)
			g->Disable(gl::BLEND);
			g->BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
			g->Disable(gl::POLYGON_OFFSET_FILL);
			g->DepthMask(1);
		}
		if (billboard)
			g->PopMatrix();
		if (uvMatrix)
		{
			g->MatrixMode(gl::TEXTURE);
			g->PopMatrix();
			g->MatrixMode(gl::MODELVIEW);
		}
		if (s0.environment)
		{
			g->Disable(gl::TEXTURE_GEN_S);
			g->Disable(gl::TEXTURE_GEN_T);
		}
		if (fogOff)
			g->Enable(gl::FOG);
	}
	if (hw)
	{
		g->Disable(gl::LIGHTING);
		for (int n = 0; n < 8; n++)
			g->Disable(gl::LIGHT0 + n);
	}
	g->PopMatrix();
}

// E2: the client supplies the held flame gun each frame. Its authored WORLD
// node still lights the muzzle, not the whole room. NPCs and other guns keep
// their model lights unchanged.
static const Inst *viewFlameLight;

extern "C" void OMGhoul_SetViewFlameLight(void *inst)
{
	viewFlameLight = static_cast<Inst *>(inst);
}

// I1c: SPEC-AMEND-006 I1c.3 gather pass - the called instance first, then its bolt-ons depth-first in list
// order. An instance (and the bolt-ons reached through it) is visited only when it is on, has a sequence and its
// own model or the model of one of its direct bolt-ons has light nodes. Active nodes (SPEC-AMEND-005 I3.9: part
// shown, visibility track, brightness and multiplier >= 0.01): WORLD_* go to the system's "lights from models"
// list, the others into the shared list of the draw call.
static void GatherLights(Inst *in, DrawCtx &c, const Matrix4 &root)
{
	if (!in->on || !in->seq)
		return;
	bool any = in->obj->hasLights;
	for (auto &ch : in->children)
		if (ch.inst->obj->hasLights)
			any = true;
	if (!any)
		return;
	Pose p;
	if (!in->EvalPose(c.time, p))
		return;
	Matrix4 R = MatMul(in->XF(p), root);
	Matrix4 W = MatMul(R, c.P->entityToWorld);
	c.gathered.push_back(in);
	GhbFile &f = *p.file;
	if (in->obj->hasLights)
	{
		for (int li : f.lights)
		{
			const GhbNode &L = f.nodes[li];
			if (!L.lightParsed || !L.visible.At(p.dominant))
				continue;
			int lpart = in->obj->PartOfNode(&f, li);
			if (lpart && !in->PartShown(lpart))
				continue;
			float br = BlendF(L.brightness, p.fp), mu = BlendF(L.multiplier, p.fp);
			if (br < 0.01f || mu < 0.01f)
				continue;
			Vec3 lp = Blend(L.lightPos, p.fp), col = Blend(L.lightColor, p.fp);
			float st = BlendF(L.attStart, p.fp), en = BlendF(L.attEnd, p.fp);
			if (L.world)
			{
				LightRecord r;
				XformPoint(lp, W).Store(r.origin);
				r.radius = en;
				col.Store(r.color);
				if (in == viewFlameLight)
				{
					r.radius = std::min(r.radius, 36.0f);
					r.color[0] *= 0.48f;
					r.color[1] *= 0.24f;
					r.color[2] *= 0.24f;
				}
				in->sys->modelLights.push_back(r);
			}
			else
			{
				ActiveLight a;
				a.kind = kModelOmni;
				a.pos = XformPoint(lp, W);
				a.color = col;
				a.start = st;
				a.end = en;
				a.mult = mu;
				c.shared.push_back(a);
			}
		}
	}
	for (auto &ch : in->children)
		GatherLights(ch.inst, c, in->ChildRoot(c.time, R, ch.bolt));
}

static void DrawLevel(Inst *in, DrawCtx &c, const Matrix4 &root)
{
	Pose p;
	if (!in->EvalPose(c.time, p))
	{
		in->rc.Reset();
		return;
	}
	InfectedPushOff(in, c, p);
	Matrix4 R = MatMul(in->XF(p), root);
	Matrix4 W = MatMul(R, c.P->entityToWorld);
	const BoundsRec &b = p.file->bounds;
	bool culled = false;
	if (!in->rag && !b.infinite && !b.empty)
	{
		float corners[8][3];
		for (int i = 0; i < 8; i++)
			XformPoint(Vec3((i & 1) ? b.mx.x : b.mn.x, (i & 2) ? b.mx.y : b.mn.y, (i & 4) ? b.mx.z : b.mn.z), W)
				.Store(corners[i]);
		culled = c.P->BoxOutside(corners);
	}
	if (!culled)
		DrawOwn(in, c, p, W);
	for (auto &ch : in->children)
		DrawLevel(ch.inst, c, in->ChildRoot(c.time, R, ch.bolt));
}

// world-space box of the whole hierarchy (shadow size)
static void LevelBox(Inst *in, float t, const Matrix4 &root, const Matrix4 &e2w, Box3 &box)
{
	Pose p;
	if (!in->EvalPose(t, p))
		return;
	Matrix4 R = MatMul(in->XF(p), root);
	box.AddBox(p.file->bounds, MatMul(R, e2w));
	for (auto &ch : in->children)
		LevelBox(ch.inst, t, in->ChildRoot(t, R, ch.bolt), e2w, box);
}

// ------------------------------------------------------------------ shadows (SPEC-012 section 8, SPEC-411 section 7)

static uint32_t g_shadowTex[16];
static int g_shadowRing = 0;
static uint32_t g_blobTex = 0;

// SPEC-AMEND-005 I3.8 item 4: the quad over the (grown) touched rectangle; corners in mask units mapped back to world
// space, shifted horizontally by (origin - light point) (+ the directional vector when shadow-only) and put on the
// ground; g = 16 x the trace fraction grows the first pair of corners on both axes, the second pair on u only (quirk)
struct ShadowQuad
{
	Vec3 pos[4];
	float st[4][2];
};

static void DrawShadowQuad(DrawCtx &c, uint32_t tex, float alpha, const ShadowQuad &q, const Vec3 &shift, bool blob)
{
	const GhoulGLTable *g = c.g;
	g->BindTexture(gl::TEXTURE_2D, tex);
	g->Color4f(1, 1, 1, alpha);
	static const float blobST[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
	auto vtx = [&](int i) {
		const float *st = blob ? blobST[i] : q.st[i];
		g->TexCoord2f(st[0], st[1]);
		g->Vertex3f(q.pos[i].x + shift.x, q.pos[i].y + shift.y, q.pos[i].z + shift.z);
	};
	g->Begin(gl::TRIANGLES);
	vtx(0);
	vtx(1);
	vtx(2);
	vtx(0);
	vtx(2);
	vtx(3);
	g->End();
}

static void Shadow(Inst *in, DrawCtx &c)
{
	GhoulRenderParams *P = c.P;
	const GhoulGLTable *g = c.g;
	if (!P->worldTrace)
		return;
	Vec3 org(P->origin);
	float start[3], end[3];
	org.Store(start);
	(org - Vec3(0, 0, 500)).Store(end);
	float f = P->worldTrace(start, end);
	if (f < 0.0f)
		return;
	float dark = P->shadowDarkness * (1.0f - f);
	float ground = org.z - 495.0f * f;
	RenderCache &rc = in->rc;
	if (P->useGLLights && !c.shadowOnly)
	{
		std::vector<const LightRecord *> wl;
		in->sys->world.Query(org, wl);
		if (!wl.empty())
		{
			Vec3 d = Normalize(Vec3(wl[0]->origin) - org);
			if (d.z >= -0.95f)
			{
				if (d.z < 0.75f)
				{
					d.z = 0.75f;
					float xy = std::sqrt(d.x * d.x + d.y * d.y);
					float k = xy > 1e-6f ? std::sqrt(0.4375f) / xy : 0.0f;
					d.x *= k;
					d.y *= k;
				}
				rc.shadowDir = rc.shadowDir * 0.95f + d * 0.05f;
			}
		}
	}
	float k = ClampF(24.75f * f, 0.0f, 1.0f);
	Vec3 lightPoint = org + Normalize(rc.shadowDir * k + Vec3(0, 0, 1.0f - k)) * P->shadowDist;
	// SPEC-AMEND-005 I3.8 item 6: darkness also times the square of the instance's tint alpha
	float ta = in->tint[3] / 255.0f;
	dark *= ta * ta;
	Box3 box;
	Matrix4 id;
	MatIdentity(id);
	LevelBox(in, c.time, id, P->entityToWorld, box);
	float ext = 0;
	if (box.any)
		for (int a = 0; a < 3; a++)
			ext = std::max(ext, box.mx[a] - box.mn[a]);
	float size = std::min(0.25f * ext, 60.0f);
	if (size <= 0.0f)
		return;
	// item 1: basis a = normalise(origin - light point) ((1, 0, 0) when tiny); X = normalise(a x e) with e the axis
	// giving the longest cross product (X, Y, Z; a later axis only when strictly longer); Y = normalise(a x X)
	Vec3 a = org - lightPoint;
	a = Dot(a, a) < 0.01f ? Vec3(1, 0, 0) : Normalize(a);
	Vec3 axes[3] = {Vec3(1, 0, 0), Vec3(0, 1, 0), Vec3(0, 0, 1)};
	Vec3 X;
	float best = -1.0f;
	for (auto &e : axes)
	{
		Vec3 cr = Cross(a, e);
		float l2 = Dot(cr, cr);
		if (l2 > best)
		{
			best = l2;
			X = cr;
		}
	}
	X = Normalize(X);
	Vec3 Y = Normalize(Cross(a, X));
	c.shadowDir = a;
	c.groundZ = ground;
	c.shadowOrigin = org;
	c.shadowU = X;
	c.shadowV = Y;
	c.shadowScale = 32.0f / size;

	// item 2: every posed vertex of every drawn mesh (bolt-ons into the same mask) gives a mask point; the touched
	// rectangle decides the quad in both modes
	std::memset(c.mask, 0, sizeof(c.mask));
	c.mx0 = c.my0 = 64;
	c.mx1 = c.my1 = -1;
	c.wantMask = true;
	bool so = c.shadowOnly;
	c.shadowOnly = true;
	struct Walk
	{
		static void Go(Inst *i, DrawCtx &c, const Matrix4 &root)
		{
			Pose p;
			if (!i->EvalPose(c.time, p))
				return;
			InfectedPushOff(i, c, p);
			Matrix4 R = MatMul(i->XF(p), root);
			DrawOwn(i, c, p, MatMul(R, c.P->entityToWorld));
			for (auto &ch : i->children)
				Go(ch.inst, c, i->ChildRoot(c.time, R, ch.bolt));
		}
	};
	Matrix4 root;
	MatIdentity(root);
	Walk::Go(in, c, root);
	c.shadowOnly = so;
	c.wantMask = false;
	if (c.mx1 < 0)
		return; // no vertex: nothing is drawn

	g->Enable(gl::TEXTURE_2D);
	g->Enable(gl::BLEND);
	g->BlendFunc(gl::ZERO, gl::ONE_MINUS_SRC_ALPHA);
	g->DepthMask(0);
	g->Enable(gl::POLYGON_OFFSET_FILL);
	g->PolygonOffset(-3.0f, -3.0f);
	g->Enable(gl::ALPHA_TEST);
	g->AlphaFunc(gl::GREATER, 0.0f);
	g->Disable(gl::CULL_FACE);
	g->TexEnvf(gl::TEXTURE_ENV, gl::TEXTURE_ENV_MODE, (float)gl::MODULATE);

	// item 3: the blur stays inside the touched rectangle; the drawn rectangle then grows by one texel
	if (P->shadowMode == 2)
	{
		int x0 = std::max(1, c.mx0), y0 = std::max(1, c.my0), x1 = std::min(62, c.mx1), y1 = std::min(62, c.my1);
		for (int pass = 0; pass < 2; pass++)
		{
			uint8_t tmp[64 * 64];
			std::memcpy(tmp, c.mask, sizeof(tmp));
			for (int y = y0; y <= y1; y++)
				for (int x = x0; x <= x1; x++)
				{
					int sum = 0;
					for (int dy = -1; dy <= 1; dy++)
						for (int dx = -1; dx <= 1; dx++)
							sum += tmp[(y + dy) * 64 + x + dx];
					sum /= 8;
					c.mask[y * 64 + x] = (uint8_t)(sum > 255 ? 255 : sum);
				}
		}
	}
	int u0 = c.mx0 - 32 - 1, u1 = c.mx1 - 32 + 1, v0 = c.my0 - 32 - 1, v1 = c.my1 - 32 + 1;
	float gq = 16.0f * f;
	ShadowQuad q;
	float mu[4][2] = {{u0 - gq, v0 - gq}, {u0 - gq, v1 + gq}, {u1 + gq, v1 + 1.0f}, {u1 + gq, v0 - 1.0f}};
	if (P->shadowMode == 1)
	{
		// OpenMerc (fb3): the blob spreads past the silhouette it is fitted to (x 1.5, the thin side at least 60 %
		// of the long one), so its soft edge shows around the feet / body instead of only under it
		float cu = 0.5f * (mu[0][0] + mu[2][0]), cv = 0.5f * (mu[0][1] + mu[1][1]);
		float hu = 0.5f * (mu[2][0] - mu[0][0]), hv = 0.5f * (mu[1][1] - mu[0][1]);
		float hm = std::max(hu, hv);
		hu = std::max(hu * 1.5f, hm * 0.9f);
		hv = std::max(hv * 1.5f, hm * 0.9f);
		const float sg[4][2] = {{-1, -1}, {-1, 1}, {1, 1}, {1, -1}};
		for (int i = 0; i < 4; i++)
		{
			mu[i][0] = cu + sg[i][0] * hu;
			mu[i][1] = cv + sg[i][1] * hv;
		}
	}
	const int tu[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
	Vec3 hshift = org - lightPoint;
	if (c.shadowOnly)
		hshift = hshift + Vec3(P->lightDir[0], P->lightDir[1], 0.0f);
	for (int i = 0; i < 4; i++)
	{
		Vec3 w = org + (X * mu[i][0] + Y * mu[i][1]) * (1.0f / c.shadowScale);
		q.pos[i] = Vec3(w.x + hshift.x, w.y + hshift.y, ground);
		q.st[i][0] = tu[i][0] / 64.0f + 0.5f;
		q.st[i][1] = tu[i][1] / 64.0f + 0.5f;
	}
	if (P->shadowMode == 2)
	{
		uint32_t &t = g_shadowTex[g_shadowRing];
		g_shadowRing = (g_shadowRing + 1) & 15;
		if (!t)
			g->GenTextures(1, &t);
		g->BindTexture(gl::TEXTURE_2D, t);
		g->TexImage2D(gl::TEXTURE_2D, 0, gl::ALPHA, 64, 64, 0, gl::ALPHA, gl::UNSIGNED_BYTE, c.mask);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP);
		if (g->FlushState)
			g->FlushState();
		// item 5: three passes, unshifted and by (-1, -1, 0) / (+1, +1, 0) world units, alpha darkness x 0.3333
		DrawShadowQuad(c, t, dark * 0.3333f, q, Vec3(0, 0, 0), false);
		DrawShadowQuad(c, t, dark * 0.3333f, q, Vec3(-1, -1, 0), false);
		DrawShadowQuad(c, t, dark * 0.3333f, q, Vec3(1, 1, 0), false);
	}
	else if (P->shadowMode == 1)
	{
		if (!g_blobTex)
		{
			uint8_t blob[64 * 64];
			for (int y = -32; y < 32; y++)
				for (int x = -32; x < 32; x++)
				{
					// SPEC-012 blob is a 1/2048 cubic (mean alpha ~0.4 over the quad, its dark core hidden under
					// the body: owner fb3 "barely visible"). OpenMerc (DEVIATIONS): a full core to radius 9 that
					// eases (smoothstep) to 0 at radius 31, so the quad's edge draws no outline and the visible
					// ring around the feet / corpse carries the shadow
					float r = std::sqrt((float)(x * x + y * y));
					float e = (31.0f - r) / 22.0f;
					e = e < 0.0f ? 0.0f : (e > 1.0f ? 1.0f : e);
					int al = (int)(255.0f * e * e * (3.0f - 2.0f * e));
					blob[(y + 32) * 64 + x + 32] = (uint8_t)(al < 0 ? 0 : (al > 255 ? 255 : al));
				}
			g->GenTextures(1, &g_blobTex);
			g->BindTexture(gl::TEXTURE_2D, g_blobTex);
			g->TexImage2D(gl::TEXTURE_2D, 0, gl::ALPHA, 64, 64, 0, gl::ALPHA, gl::UNSIGNED_BYTE, blob);
			g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
			g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
			g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP);
			g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP);
		}
		if (g->FlushState)
			g->FlushState();
		// item 5: the same corners once, texture coordinates (0, 0), (0, 1), (1, 1), (1, 0), alpha = darkness
		DrawShadowQuad(c, g_blobTex, dark, q, Vec3(0, 0, 0), true);
	}
	// restore
	g->Disable(gl::POLYGON_OFFSET_FILL);
	g->DepthMask(1);
	g->Disable(gl::BLEND);
	g->Disable(gl::ALPHA_TEST);
	g->Enable(gl::CULL_FACE);
	g->BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
	g->Color4f(1, 1, 1, 1);
}

// the shadow textures die with the GL context: system method 3 (ReleaseTextures, called on every renderer
// restart while the old context still exists) deletes them. Keeping the names made the blob / mask draw with a
// name the new context had given to another texture (opaque alpha): dark squares after vid_restart (fb2)
void ReleaseShadowTextures(const GhoulGLTable *g)
{
	for (auto &t : g_shadowTex)
	{
		if (t && g)
			g->DeleteTextures(1, &t);
		t = 0;
	}
	if (g_blobTex && g)
		g->DeleteTextures(1, &g_blobTex);
	g_blobTex = 0;
	g_shadowRing = 0;
}

void ForgetShadowTextures()
{
	std::memset(g_shadowTex, 0, sizeof(g_shadowTex));
	g_blobTex = 0;
}

void Inst::Draw(GhoulRenderParams *P)
{
	const GhoulGLTable *g = G().gl;
	if (!P || !g)
		return;
	if (!on || !seq)
	{
		rc.Reset();
		return;
	}
	g_drawRole = sys->role;
	DrawCtx c;
	c.P = P;
	c.g = g;
	c.sys = sys;
	c.time = P->time;
	// Keep the one-shot base pose on the same clock as the retargeted hands.
	bool strike = mode == 1 && infectedClaws && infectedStrikeClock;
	if (infectedGait && infectedRunTime >= 0 && !paused && !reverse && (mode == 0 || strike || (zLimpClock && mode == 1))) {
		const SeqEntry *e = obj->Seq(seq);
		const auto *name = e && e->file && e->index >= 0 && e->index < (int)e->file->sequences.size()
		                   ? &e->file->sequences[e->index].nameUpper : nullptr;
		// The approach also needs a snapshot clock: a render stall otherwise
		// skips the stance phase even when the actor travels at a steady pace.
		bool approach = name && mode == 0 && InfectedApproach(this, *name);
		// Sole height drives the limp. A clock resync can otherwise swap the
		// loaded leg mid-step even though the root keeps moving forward.
		bool limp = zLimpClock && !lookWeight && mode == 0 && gazeTarget && name && InfectedWalkClip(*name);
		// The one-shot stop feeds its last pose into the first wounded step.
		// Sample it one snapshot ahead so it finishes as the walk begins.
		bool stop = zLimpClock && !lookWeight && name && InfectedRestClip(*name) && InfectedLegWounds(this);
		// The climb loop leads the interpolated root by one snapshot: the
		// shoulders must already be reaching when the hips start to rise.
		bool climb = zClimbClock && mode == 0 && name && *name == "STD_XLADDER_UP_A_A";
		bool sprint = name && mode == 0 && InfectedSprint(this, *name);
		if (sprint || approach || limp || stop || climb || (strike && name && InfectedClawClip(*name))) {
			c.time = infectedRunTime + (stop ? .1f : 0);
			if (climb) {
				// Keep the approach under the hands for the first rising
				// snapshot. Start the blend only once the grip is loaded.
				constexpr float tick = .1f;
				c.time += tick;
				if (xfStart != -1.0f)
					xfStart = std::min(A + 2 * tick, c.time);
			}
			// Bounds may have started the crossfade on the free-running draw
			// clock. Don't replay the old pose when a sprinter comes into view.
			// A is the replicated Play time; S includes the gait phase offset.
			else if (xfStart == -2.0f || xfStart > A || xfStart > c.time)
				xfStart = std::min(A, c.time);
			if (gaitDebug && limp)
				Print("CI_ZLIMPCLOCK %d %.5f %.5f %.5f %.5f\n", zActor, P->time, c.time, S, D);
			else if (gaitDebug && sprint)
				Print("CI_RUNCLOCK gait %d raw %.4f pose %.4f blend %.4f last %.4f play %.4f\n",
				      infectedGait, P->time, c.time, xfStart, lastEvalT, A);
		}
	}
	bool casts = P->shadowMode != 0 && (obj->character || P->entityFlag1000);
	c.shadowOnly = P->shadowOnly && casts;
	Matrix4 root;
	MatIdentity(root);
	// I1c: smooth shading for the draw, flat again afterwards (black-box GL trace of the original Ghoul
	// system: ShadeModel(SMOOTH) first, ShadeModel(FLAT) last in every instance draw)
	g->ShadeModel(gl::SMOOTH);
	if (!P->noDynamicLights && !c.shadowOnly)
		GatherLights(this, c, root); // I1c: SPEC-AMEND-006 I1c.3
	if (!c.shadowOnly)
		DrawLevel(this, c, root);
	if (casts)
		Shadow(this, c);
	// leave the state the renderer expects: no blending, depth writes, back-face culling, white
	g->Disable(gl::BLEND);
	g->Disable(gl::ALPHA_TEST);
	g->Disable(gl::POLYGON_OFFSET_FILL);
	g->DepthMask(1);
	g->Enable(gl::CULL_FACE);
	g->CullFace(gl::BACK);
	g->Enable(gl::TEXTURE_2D);
	g->Color4f(1, 1, 1, 1);
	g->ShadeModel(gl::FLAT); // I1c
}

} // namespace ghoul
