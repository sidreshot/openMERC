// SPDX-License-Identifier: GPL-2.0-or-later
// Original motion tracks for the common infected. Model space: -Y forward.
#pragma once

#include <algorithm>
#include <array>
#include <string_view>
#include "ghoul_math.h"

namespace ghoul::zmotion {

inline float Ease(float t)
{
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

struct Arm {
	Vec3 upper, lower;
};

// The head has already turned. Flinch open, then draw one elbow back
// and drop into the first stride. Never reach as far as the claw track.
struct Alert {
	Vec3 drive;
	float recoil, load, turn;

	Arm Apply(Arm base, int i) const
	{
		float side = i ? -1.f : 1.f;
		float lead = side * turn;
		Vec3 up(side * .42f, .26f + .32f * lead, -1);
		Vec3 low(-side * .18f, -.65f + .35f * lead, -.78f);
		float rest = 1 - recoil - load;
		return {base.upper * rest + Vec3(side * .54f, .52f, -1) * recoil + up * load,
		        base.lower * rest + Vec3(side * .16f, -.90f, -.32f) * recoil + low * load};
	}
};

inline Alert Startle(int gait, float ticks, float hold, float yaw)
{
	float turn = std::clamp(yaw / 35, -1.f, 1.f);
	float weight = Ease(hold);
	float load = Ease((ticks - 1) / (gait == 1 ? 1.15f : gait == 2 ? 2.f : 1.6f));
	float recoil = Ease(ticks) * (1 - load) * weight;
	load *= weight;
	Vec3 back(-.7f * turn, gait == 2 ? 2.4f : 1.5f, 1.2f);
	Vec3 crouch((gait == 3 ? 2.f : 1.2f) * turn, gait == 1 ? -4.f : -3.f, gait == 2 ? -2.8f : -1.8f);
	return {back * recoil + crouch * load, recoil, load, turn};
}

// Remote players have no ground flag. Follow the 100 ms height samples,
// not the bobbing mesh. A step alone must never start a fall reaction.
struct Flight {
	int frame = -1;
	float last = 0;
	Vec3 from, to, pose; // balance, reach for landing, compression
	bool jumping = false;
	float release = 0;

	void Sample(int tick, float dz, float lerp, bool jumpClip = false)
	{
		// The jump clip owns the airborne pose. Remember only its final
		// descent: the floor often clips the next displacement to zero.
		if (jumpClip) {
			*this = {};
			if (dz >= -65 && dz <= 26) {
				frame = tick;
				last = dz;
				jumping = true;
			}
			return;
		}
		if (tick != frame) {
			if (tick != frame + 1 || dz > 26 || dz < -65)
				*this = {};
			frame = tick;
			from = to;
			if (jumping) {
				jumping = false;
				float fall = -std::min(last, dz);
				if (fall > 2 && dz <= 1) {
					to.z = std::min(fall / 14, 1.f);
					release = to.z * .5f;
				}
			} else if (dz > 18.5f && dz <= 26) {
				to = {.65f, 0, 0};
				release = 0;
			} else if (release > 0) {
				to.z = std::max(0.f, from.z - release);
				if (!to.z)
					release = 0;
			} else if (from.x > 0 && last < -1 && dz > last + 2) {
				// The fall arrested. Compress over one tick, unload over two.
				to = {0, 0, std::clamp(-last / 18, .55f, 1.0f)};
			} else if (from.x > 0 && std::abs(dz) < 1 && std::abs(last) < 1) {
				to = {};
			} else if (from.x > 0 || (last < -3 && dz < last - 4 && dz < -11)) {
				to = {1, Ease((4 - dz) / 17), 0};
			} else {
				to = {0, 0, std::max(0.f, from.z - .5f)};
			}
			last = dz;
		}
		pose = from + (to - from) * Ease(lerp);
	}
};

inline Arm Balance(Arm base, Vec3 pose, int i, int lead)
{
	float side = i ? -1.f : 1.f;
	// Pull one elbow behind the shoulder. On descent both hands come
	// forward to catch the body; on impact they sweep down and back.
	float catchUp = pose.y, reach = i == lead ? -.68f : .82f;
	Vec3 up(side * .83f, reach * (1 - catchUp) - .54f * catchUp, -.5f);
	Vec3 low(side * .22f, -.86f, (i == lead ? .26f : -.6f) - catchUp * .38f);
	auto mix = [=](Vec3 v, Vec3 air, Vec3 brace) {
		return Normalize(v) * (1 - pose.x - pose.z) + Normalize(air) * pose.x + Normalize(brace) * pose.z;
	};
	return {mix(base.upper, up, {side * .51f, .61f, -1}), mix(base.lower, low, {side * .12f, -.26f, -1})};
}

// Shoulder and forearm angles (radians) at back, passing and front poses.
// The knee supplies the clock, the rising foot delays the wrist on recovery.
struct Swing {
	float back, pass, front, loose, fold, spread, hook;
};

inline Arm Stride(int gait, int i, bool run, float beat, float lift, float bank)
{
	// Short double scoop; asymmetric tucked guard; wide trailing elbows.
	static constexpr Swing sprint[] = {
		{.58f, .18f, -.19f,  .06f, -.76f, .17f, -.05f},
		{.63f, .34f, -.08f,  .24f, -.58f, .24f, -.10f},
		{.54f, .29f, -.23f,  .11f, -.88f, .32f,  .01f}
	};
	// Pendulum, dragging right arm, and a crooked, close-to-the-ribs walk.
	static constexpr Swing march[] = {
		{.37f, .07f, -.21f,  .11f, -.44f, .13f,  .04f},
		{.43f, .24f, -.05f,  .17f, -.36f, .21f, -.04f},
		{.42f, .17f, -.13f, -.19f, -.81f, .28f, -.15f}
	};
	const Swing &s = (run ? sprint : march)[gait - 1];
	float side = i ? -1.0f : 1.0f;
	float arc = std::clamp(beat * 1.12f, -1.0f, 1.0f);
	float upper = s.pass + (arc > 0 ? s.back - s.pass : s.pass - s.front) * arc;
	float lower = s.loose + (s.fold - s.loose) * (0.5f - 0.5f * arc) + 0.09f * lift;
	if (gait == 2 && !i) {
		upper -= 0.06f;
		lower -= 0.39f;
	}
	float flare = s.spread + 0.055f * arc + 0.025f * bank * side;
	return {{side * flare, std::sin(upper), -std::cos(upper)},
	        {side * (s.hook + 0.08f * arc), std::sin(lower), -std::cos(lower)}};
}

// Alternate a diagonal scoop and an open reach. Use clip age so a
// second render pass or a missed frame cannot advance the gesture.
inline float Accent(int actor, int i, float age)
{
	unsigned seed = unsigned(actor) * 2654435769u;
	float elapsed = age - .08f - .045f * ((seed >> 16) & 15);
	if (elapsed <= 0)
		return 0;
	float period = 1.24f + .05f * ((seed >> 24) & 7);
	int pass = int(elapsed / period);
	if (i != ((actor + pass) & 1))
		return 0;
	float t = elapsed - pass * period;
	float weight = Ease(t / .27f) * Ease((.94f - t) / .47f);
	return ((actor / 2 + pass) & 1) ? weight : -weight;
}

// Pump the elbow behind the ribs and fold the hand up, not out like
// a strike. Heel lift offsets the wrist on the two halves of the swing.
inline Arm Rush(int gait, int i, float beat, float lift, float bank, float accent = 0)
{
	static constexpr Swing sprint[] = {
		{1.05f, .46f, .04f, -.57f, -2.06f, .28f, -.21f}, // tight, high scoop
		{ .92f, .41f, .05f, -.72f, -1.99f, .34f, -.34f}, // one hand tucked in
		{1.12f, .54f, .02f, -.53f, -2.04f, .50f, -.15f}  // wide elbows
	};
	const Swing &s = sprint[gait - 1];
	float side = i ? -1.f : 1.f;
	float arc = std::clamp(beat * 1.22f, -1.f, 1.f);
	float upper = s.pass + (arc > 0 ? s.back - s.pass : s.pass - s.front) * arc;
	float lower = s.fold + (s.loose - s.fold) * (.5f + .5f * arc) + .10f * lift;
	if (gait == 2)
		lower -= .07f * side;
	float flare = s.spread + .10f * arc + .035f * bank * side;
	float hook = s.hook + .16f * arc;
	if (accent > 0) {
		upper -= accent * (.40f + .18f * arc);
		lower -= accent * (.20f + .26f * arc);
		flare += accent * .10f;
		hook += accent * .20f;
	} else if (accent < 0) {
		upper += accent * (.22f + .14f * arc);
		lower += accent * (.42f + .36f * arc);
		flare += accent * .09f;
		hook += accent * .40f;
	}
	return {{side * flare, std::sin(upper), -std::cos(upper)},
	        {side * hook, std::sin(lower), -std::cos(lower)}};
}

// Snapshot weights for the left and right shoulder. A narrow post need
// only be sampled once; don't pop the elbow back out on the next tick.
struct Wall {
	int frame = -1;
	Vec3 from, to, pose;
	void Sample(int tick, float left, float right, float lerp)
	{
		if (tick != frame) {
			if (tick != frame + 1)
				*this = {};
			frame = tick;
			from = to;
			to.x = from.x + std::clamp(left - from.x, -.5f, .8f);
			to.y = from.y + std::clamp(right - from.y, -.5f, .8f);
		}
		pose = from + (to - from) * Ease(lerp);
	}
};

inline Arm Shield(Arm base, int i, float weight)
{
	// Bring the near elbow behind the ribs and curl the wrist inwards.
	// Retain some of the running beat even at full contact.
	float side = i ? -1.f : 1.f;
	Vec3 upper(side * .035f, .49f, -.87f), lower(-side * .25f, -.94f, .22f);
	return {base.upper + (upper - base.upper) * (.86f * weight),
	        base.lower + (lower - base.lower) * (.9f * weight)};
}

struct Leg {
	Vec3 knee, foot; // offsets from the sampled clip, not absolute positions
};

// Hold a split silhouette at the apex instead of pedalling through another
// running cycle. Release on descent, before the hands take the landing.
inline Leg Tuck(Leg base, Vec3 pose, bool lead, Vec3 thigh, Vec3 shin)
{
	float w = Ease(pose.x - 2 * pose.y);
	if (!w)
		return base;
	auto aim = [w](Vec3 v, Vec3 goal) {
		return Normalize(Normalize(v) * (1 - w) + Normalize(goal) * w) * Length(v);
	};
	Vec3 upper = aim(thigh + base.knee, {0, lead ? -1.f : .16f, -.42f});
	Vec3 lower = aim(shin + base.foot - base.knee, {0, lead ? .52f : 1.f, lead ? -1.f : -.35f});
	return {upper - thigh, (upper - thigh) + (lower - shin)};
}

// Drive through the hip, fold the trailing shin, then release both rotations
// before contact. The sampled heel separation is the envelope, not a clock.
inline Leg SwingLeg(int gait, int i, bool run, float clearance, Vec3 thigh, Vec3 shin)
{
	if (clearance <= 2)
		return {};
	float t = Ease((clearance - 2) / (run ? 14 : 8));
	// Forward knee punch, asymmetric heel tuck, wide outside sweep.
	struct Arc { float drive, fold, out; };
	static constexpr Arc sprint[] = {{.28f, .06f, 0}, {.05f, .055f, 0}, {.12f, .16f, .14f}};
	static constexpr Arc march[] = {{.18f, .04f, 0}, {.025f, .04f, 0}, {.07f, .085f, .09f}};
	Arc a = (run ? sprint : march)[gait - 1];
	if (gait == 2 && i)
		a = run ? Arc{.09f, .27f, .035f} : Arc{.05f, .17f, .025f};
	float splay = (i ? -1 : 1) * a.out * t;
	float c = std::cos(splay), s = std::sin(splay);
	auto rotate = [=](Vec3 v, float pitch) {
		float cp = std::cos(pitch * t), sp = std::sin(pitch * t);
		float z = v.y * sp + v.z * cp;
		return Vec3(v.x * c - z * s, v.y * cp - v.z * sp, v.x * s + z * c);
	};
	Vec3 knee = rotate(thigh, -a.drive) - thigh;
	return {knee, knee + (rotate(shin, a.fold) - shin)};
}

inline Leg FitLeg(Vec3 thigh, Vec3 shin, Vec3 goal, Vec3 guide, float t)
{
	Vec3 heel = thigh + shin;
	float a = Length(thigh), b = Length(shin);
	if (a < .1f || b < .1f || Length(goal) < .1f)
		return {};
	// Keep the sampled bend plane at toe-off. Guide the knee forward as
	// the shin unfolds, limiting reach without snapping to a straight leg.
	float d = std::clamp(Length(goal), std::abs(a - b) + .05f * t, a + b - .1f * t);
	Vec3 axis = Normalize(goal);
	Vec3 pole = thigh + guide;
	float along = (d * d + a * a - b * b) / (2 * d);
	Vec3 bend = pole - axis * Dot(pole, axis);
	if (Length(bend) < .001f)
		return {};
	Vec3 knee = axis * along + Normalize(bend) * std::sqrt(std::max(0.f, a * a - along * along));
	return {knee - thigh, axis * d - heel};
}

// SPEC-721: visible wound overlays use the side of the underlying mesh.
// Combine masks rather than choosing a side by material iteration order.
inline int LegWound(std::string_view name)
{
	if (name.size() < 5 || name.substr(0, 3) != "GZ_" ||
	    (name.find("THIGH") == name.npos && name.find("CALF") == name.npos))
		return 0;
	return name[3] == 'L' ? 1 : name[3] == 'R' ? 2 : 0;
}

inline int ArmWound(std::string_view name)
{
	if (name.size() < 5 || name.substr(0, 3) != "GZ_" ||
	    (name.find("BICEP") == name.npos && name.find("FOREARM") == name.npos))
		return 0;
	return name[3] == 'L' ? 1 : name[3] == 'R' ? 2 : 0;
}

inline bool ChestWound(std::string_view name)
{
	if (name.substr(0, 3) != "GZ_" || name.find("CHEST") == name.npos)
		return false;
	// Shoulder overlays share the chest mesh but end in SHLDR.
	auto face = name.substr(name.size() - 2);
	return face == "_F" || face == "_B";
}

struct ChestHit {
	float last = -1, onset = -1;
	bool marked = false, forward = false;

	static bool Forward(std::string_view clip)
	{
		return clip == "STD_SUNHURT_FWD_MRS_2" || clip == "STD_SUNHURT_FWD_PK_N";
	}

	void Sample(float stamp, bool visible)
	{
		// An entry and an exit can surface in different snapshots. Treat
		// them as one mark, not two hits or a reliable shot direction.
		if (!visible || last < 0 || stamp < last || stamp - last > .21f)
			onset = -1;
		else if (!marked) {
			onset = stamp;
			forward = false;
		}
		last = stamp;
		marked = visible;
	}

	// Pitch in degrees. The head trails the shoulders on impact, catches
	// up as the ribs fold, then settles without restarting at a clip cut.
	float Nod(float now) const
	{
		float age = now - onset;
		if (onset < 0 || age <= 0 || age >= .5f)
			return 0;
		float lag = 13 * Ease(age / .09f) * Ease((.24f - age) / .15f);
		float catchUp = 9 * Ease((age - .09f) / .15f) * Ease((.39f - age) / .15f);
		float settle = 3 * Ease((age - .24f) / .15f) * Ease((.5f - age) / .11f);
		return (forward ? -1 : 1) * (lag - catchUp + settle);
	}

	Vec3 Shift(float now, int actor) const
	{
		float age = now - onset;
		if (onset < 0 || age <= 0 || age >= .5f)
			return {};
		float jolt = Ease(age / .10f) * Ease((.27f - age) / .17f);
		float fold = Ease((age - .10f) / .17f) * Ease((.5f - age) / .23f);
		return {(actor & 1 ? -1.6f : 1.6f) * (jolt - .45f * fold),
		        (forward ? -5.f : 5.f) * jolt - 2.1f * fold, .8f * jolt - 2.6f * fold};
	}
};

struct ArmGuard {
	int mask = -1;
	float onset = -1, last = -1;

	// A skin persists long after the shot. Only a newly visible wound on
	// a continuously tracked actor can start the protective gesture.
	void Sample(float stamp, int mark)
	{
		if (stamp < last || stamp - last > .21f || !mark || mark == 3 || (mask && mask != mark))
			onset = -1;
		else if (!mask)
			onset = stamp;
		mask = mark;
		last = stamp;
	}

	bool Flinch(float now) const
	{
		return onset >= 0 && now > onset && now - onset < 1.2f;
	}

	// Roll away from the injured shoulder as the elbow tucks in. The
	// head recentres before the arm releases, even across a clip cut.
	float Tilt(float now) const
	{
		float age = now - onset;
		if (!Flinch(now) || age >= .5f)
			return 0;
		float dodge = 15 * Ease(age / .11f) * Ease((.30f - age) / .19f);
		float settle = 4 * Ease((age - .11f) / .19f) * Ease((.50f - age) / .20f);
		return mask == 1 ? settle - dodge : dodge - settle;
	}

	Arm Apply(Arm base, float now, float beat) const
	{
		float age = now - onset, side = mask == 1 ? 1.f : -1.f;
		if (!Flinch(now))
			return base;
		// Draw the elbow in first; let the wrist trail it across the ribs.
		float elbow = Ease(age / .14f) * Ease((1.2f - age) / .38f);
		float wrist = Ease((age - .06f) / .19f) * Ease((1.2f - age) / .32f);
		Vec3 upper(side * .10f, -.25f + .06f * beat, -1), lower(-side * .66f, -.60f, .46f + .10f * beat);
		return {base.upper + (upper - base.upper) * (.94f * elbow),
		        base.lower + (lower - base.lower) * (.94f * wrist)};
	}
};

struct Limp {
	Vec3 drive;
	float side, load, lift;

	Leg Step(Vec3 thigh, Vec3 shin) const
	{
		if (lift <= 0)
			return {};
		// Trail the injured shoe outside the stride, never pull it down.
		Vec3 goal = thigh + shin + Vec3(side * 1.9f, 3.4f, .55f) * lift;
		return FitLeg(thigh, shin, goal, Vec3(side * 3, -2, 0) * lift, lift);
	}

	Arm Guard(Arm base, bool injured, float weight) const
	{
		// Guard the thigh. The free arm opens to catch the weight.
		Arm pose = injured ? Arm{{side * .12f, -.18f - .22f * load, -1},
		                         {-side * .44f, -.46f, -.85f + .35f * load}} :
		                     Arm{{-side * .72f, .45f, -.65f}, {-side * .24f, -.84f, -.54f}};
		float w = injured ? weight : load * .82f;
		return {base.upper + (pose.upper - base.upper) * w, base.lower + (pose.lower - base.lower) * w};
	}

	Arm Outrigger(Arm base, float beat) const
	{
		// Catch the fall with the elbow first. Sweep the wrist out and
		// back as the healthy knee passes; release on the next footfall.
		float sweep = Ease(.5f + .8f * beat);
		// Load is already eased. Let the arm lead the torso at light loads
		// rather than snapping the whole reach into the middle of the step.
		float reach = std::sqrt(load);
		Vec3 upper(-side, -.06f + .56f * sweep, -.52f);
		Vec3 lower(-side * (.36f + .4f * sweep), -.88f, .08f - .48f * sweep);
		// Retain some of the underlying guard even at full extension.
		return {base.upper + (upper - base.upper) * (.72f * reach * (2 - reach)),
		        base.lower + (lower - base.lower) * (.70f * reach)};
	}
};

inline Limp Hobble(int injured, float soleGap, float heelGap, float weight)
{
	float side = injured ? -1.f : 1.f;
	// Heel height tracks the weight transfer even when the toe grazes
	// the ground. Only the shoe itself needs the sole clearance gate.
	float load = Ease(-heelGap / 4.5f) * weight;
	float swing = Ease(heelGap / 4.5f) * weight;
	float lift = swing * Ease((soleGap - .5f) / 1.3f);
	return {{side * (2.4f * load - swing), -2.3f * load, -3.2f * load}, side, load, lift};
}

// The upright approach uses a slowed sprint. Unfold the trailing leg into
// a low pendulum, an uneven drag, or a bow-legged step. Use heel height
// rather than clip time, so the support foot survives blends unchanged.
inline Leg WalkLeg(int gait, int i, float gap, Vec3 thigh, Vec3 shin)
{
	if (gap <= 2)
		return {};
	float t = Ease((gap - 2) / 15);
	float side = i ? -1.f : 1.f;
	struct Step { float drop, gather, width; };
	static constexpr Step steps[] = {{.61f, .52f, .4f}, {.49f, .38f, 1.2f}, {.44f, .61f, 3.6f}};
	Step step = gait == 2 && i ? Step{.71f, .48f, 2.3f} : steps[gait - 1];
	Vec3 heel = thigh + shin;
	Vec3 goal = heel + Vec3(side * step.width, -step.gather * std::max(0.f, heel.y),
	                        -step.drop * (gap - 2)) * t;
	return FitLeg(thigh, shin, goal, Vec3(side * step.width, -8, 0) * t, t);
}

// A slow approach inherits the sprint's airborne frames. Transfer support
// between the actual soles, not the heel bolts. Up is one world unit in
// model space; cap the vertical reach before IK so the foot never slides XY.
inline Leg PlantSole(Leg base, Vec3 thigh, Vec3 shin, Vec3 up, float gap, float higher, float weight)
{
	float support = gap < 0 ? 1 : 1 - Ease((higher - 1.5f) / 3.5f);
	float dz = -std::clamp(gap, -5.f, 6.f) * support * weight;
	if (std::abs(dz) < .001f)
		return base;
	Vec3 heel = thigh + shin + base.foot;
	float reach = Length(thigh) + Length(shin) - .1f;
	if (dz < 0) {
		float spare = reach * reach - Dot(heel, heel);
		if (spare <= 0)
			return base;
		float h = Dot(heel, up);
		dz = std::max(dz, -spare / (std::sqrt(h * h + Dot(up, up) * spare) - h));
	}
	return FitLeg(thigh, shin, heel + up * dz, base.knee, 0);
}

// Once the knee is straight, take up the remaining gap at the hips.
// Stop as soon as either sole touches, even as the support side changes.
inline float Settle(float left, float right, float weight)
{
	return std::clamp(std::min(left, right), 0.f, 4.f) * weight;
}

// Gather the trailing toe under the body as the shoulders recoil. Let the
// ankle rise again as the chest lunges, then fade into the incoming clip.
inline Leg BraceLeg(int i, float gap, float ticks, float hold, Vec3 thigh, Vec3 shin, Leg walk = {})
{
	if (gap <= .25f || hold <= 0)
		return {};
	float plant = Ease(ticks / 2);
	float t = Ease((gap - .25f) / 2) * plant * (1 - .3f * Ease(ticks - 2)) * Ease(hold);
	// Fade from the approaching knee and ankle, not the unmodified sprint
	// underneath. Blend targets before solving so neither bone shortens.
	float carry = (1 - plant) * Ease(hold);
	if (!t && !Length(walk.foot))
		return {};
	Vec3 heel = thigh + shin;
	float width = i ? -1.f : 1.f;
	Vec3 goal = heel + Vec3(width, -.65f * std::max(0.f, heel.y - 5), .25f - gap) * t;
	walk.foot.z = std::max(walk.foot.z, .25f - gap);
	return FitLeg(thigh, shin, goal + walk.foot * carry, Vec3(width, -8, 0) * t + walk.knee * carry, t);
}

// A snapshot can already show contact when the slash first appears.
// Prepare on the approach without guessing which hand the server will use.
inline float ReadyWeight(Vec3 eyes, bool strike, float age, bool guarding = false)
{
	float range = std::sqrt(eyes.x * eyes.x + eyes.y * eyes.y);
	// A wounded approach can turn across a neighbour for a single tick.
	// Keep the hands up through that turn, but not for a target abreast.
	float facing = guarding ? Ease((-eyes.y - .18f * range) / (.32f * range + 1)) :
	                          Ease((-eyes.y - .35f * range) / (.45f * range + 1));
	float close = Ease((116 - range) / 56) * facing;
	close *= Ease((54 - std::abs(eyes.z - 20)) / 22);
	if (!strike)
		return close;
	// Release into the authored swing. Reload only after follow-through,
	// settling back to rest if a new attack never arrives.
	float prepare = 1 - Ease(age / .065f);
	float reload = Ease((age - .26f) / .36f) * Ease((1.12f - age) / .22f);
	return close * (prepare + reload);
}

// The free hand comes up first. Both hands must meet the regular
// attack entry, even if the next snapshot already contains contact.
inline std::array<float, 2> LimpReady(float close, int injured)
{
	// Flatten the last part of the lift: a small turn beside another
	// infected shouldn't pull the guarding hand down just before impact.
	float late = close * close;
	close += late * late * (1 - close);
	float lead = .65f * close * (1 - close);
	return {close + (injured ? lead : -lead), close + (injured ? -lead : lead)};
}

inline Arm ReadyArm(Arm base, float side, int gait, float weight)
{
	float high = gait == 2 ? -side : gait == 3 ? .55f * side : side;
	Vec3 up(side * (.36f + .04f * high), .225f - .055f * high, -.94f);
	Vec3 low(side * (.05f + .23f * high), -1, .055f + .16f * high);
	// Draw the elbow back before curling the wrist to avoid a false jab.
	float elbow = weight * (2 - weight);
	return {Normalize(base.upper) * (1 - elbow) + Normalize(up) * elbow,
	        Normalize(base.lower) * (1 - weight) + Normalize(low) * weight};
}

// Carry the rake back into guard. The elbow pulls back first; the wrist
// trails its arc. Clear both offsets before the earliest 8-tick repeat.
inline Arm Recover(Arm base, float side, bool lead, int style, float age, float ready)
{
	if (age <= .32f || age >= .79f || ready <= 0)
		return base;
	// Outward curl, cross-body drag, low scoop, wide chop, folded backhand.
	struct Arc { float flare, pull, curl, drop; };
	static constexpr Arc arcs[] = {
		{ .16f, .26f,  .21f, -.34f}, {-.12f, .34f, -.32f, -.16f},
		{ .06f, .28f, -.12f, -.52f}, { .32f, .23f,  .28f, -.22f},
		{ .23f, .39f, -.38f, -.07f}
	};
	Arc a = lead ? arcs[style] : Arc{.14f, .07f, -.08f, -.12f};
	float elbow = ready * Ease((age - .32f) / .2f) * Ease((.76f - age) / .19f);
	float wrist = ready * Ease((age - .39f) / .21f) * Ease((.79f - age) / .16f);
	base.upper += Vec3(side * a.flare, a.pull, 0) * elbow;
	base.lower += Vec3(side * a.curl, 0, a.drop) * wrist;
	return base;
}

// The short left slash releases the legs after three ticks. Carry only
// its arm track through the idle loop, whose own Play stamp can change.
struct ShortReturn {
	float play = 0, last = 0;
	int target = 0;

	float Sample(float now, float start, int prey, bool left, bool idle)
	{
		if (left && prey) {
			play = start;
			last = now;
			target = prey;
			return 0;
		}
		float age = now - play;
		if (!idle || !prey || target != prey || now < last || age < .18f || age >= 1.12f) {
			target = 0;
			return 0;
		}
		last = now;
		return Ease((1.12f - age) / .22f);
	}
};

// Play is replicated. Seven-tick bins advance by one or two at the
// 8/9-tick cadence and by two or three on the same hand two hits later.
// No local counter to desynchronise on a missed draw or a shadow pass.
inline int ComboStyle(int actor, float play)
{
	int beat = int(std::lround(play * 10) / 7 % 5);
	return (5 + 2 * actor + (actor & 1 ? -beat : beat)) % 5;
}

// Lateral and vertical offsets to the common lunge. Transfer the weight
// through contact, then unload before even the short slash changes clip.
// Preserve the forward component: the strike already reaches the target.
inline Vec3 Commit(int style, float side, float age)
{
	if (age <= 0 || age >= .24f)
		return {};
	struct Shift { float x, z, throughX, throughZ; };
	static constexpr Shift shifts[] = {
		{-1.6f, -1.1f, -1.4f, -2.5f}, // hammer: sink over the planted foot
		{ -.9f,   .8f, -3.8f,  -.6f}, // rake: cross the centre line
		{  .5f,  2.7f, -1.2f,  2.0f}, // hook: rise under the hand
		{ 1.1f, -1.6f, -2.5f, -2.6f}, // chop: fall diagonally
		{-2.8f,   .2f,  1.8f,   .5f}  // backhand: open out from the chest
	};
	const Shift &s = shifts[style];
	float weight = Ease(age / .085f) * Ease((.24f - age) / .08f);
	float sweep = Ease((age - .085f) / .075f);
	return Vec3(side * (s.x + sweep * (s.throughX - s.x)), 0,
	            s.z + sweep * (s.throughZ - s.z)) * weight;
}

// Strike poses, mirrored about the chest. Time zero is Play, not the first
// rendered frame. The contact pose straddles the server's next 100 ms tick.
inline Arm Strike(float age, float side, bool leading, int style)
{
	const Arm rest{{.28f, .16f, -1}, {-.08f, -.48f, -1}};
	const Arm brace{{.48f, .83f, -.85f}, {-.15f, -.54f, -.93f}};
	static constexpr float times[] = {-.10f, 0, .085f, .115f, .21f, .38f};
	// High hammer, cross-body rake, rising hook, downward chop and
	// inside-out backhand. The latter starts tucked across the chest.
	const Arm wind[] = {{{.68f, .14f, .41f}, {-.08f, -.48f, 1}},
	                    {{.98f, .40f, -.32f}, {.42f, -.72f, .48f}},
	                    {{.41f, .72f, -.90f}, {-.08f, -.85f, -.48f}},
	                    {{.90f, -.12f, .65f}, {-.48f, -.62f, .84f}},
	                    {{-.32f, -.84f, -.65f}, {-.97f, -.29f, .30f}}};
	const Arm hit[] = {{{.10f, -1, .20f}, {-.21f, -1, -.02f}},
	                   {{.30f, -1, -.09f}, {-.53f, -1, .18f}},
	                   {{.17f, -1, -.29f}, {-.18f, -1, .46f}},
	                   {{.32f, -1, .10f}, {-.48f, -1, -.45f}},
	                   {{-.26f, -1, -.24f}, {.45f, -1, .12f}}};
	const Arm follow[] = {{{.14f, -.77f, -.69f}, {-.30f, -.81f, -.62f}},
	                      {{-.17f, -.85f, -.39f}, {-.78f, -.51f, -.38f}},
	                      {{.23f, -.85f, -.08f}, {-.33f, -.56f, .80f}},
	                      {{-.32f, -.32f, -.95f}, {-.67f, -.80f, -.22f}},
	                      {{.92f, -.19f, -.62f}, {.86f, -.65f, -.08f}}};
	const Arm keys[] = {rest, wind[style], hit[style], hit[style], follow[style], rest};
	int k = 0;
	while (k < 4 && age > times[k + 1])
		++k;
	float t = Ease((age - times[k]) / (times[k + 1] - times[k]));
	if (!leading)
		t = Ease((age + .10f) / .19f) * Ease((.38f - age) / .26f);
	auto sample = [=](Vec3 a, Vec3 b) {
		// A high wind-up sweeps through more than a right angle. Interpolate
		// on the arc: normalizing a chord speeds up sharply at its midpoint.
		a = Normalize(a);
		b = Normalize(b);
		float dot = std::clamp(Dot(a, b), -1.0f, 1.0f);
		float angle = std::acos(dot) * t;
		Vec3 v = a * std::cos(angle) + Normalize(b - a * dot) * std::sin(angle);
		v.x *= side;
		return v;
	};
	if (!leading)
		return {sample(rest.upper, brace.upper), sample(rest.lower, brace.lower)};
	return {sample(keys[k].upper, keys[k + 1].upper), sample(keys[k].lower, keys[k + 1].lower)};
}

// The server uses the ordinary jump on leaving a ladder. Only join the
// clips if we saw the actual transition on consecutive snapshots.
struct Crest {
	static constexpr float end = 5;
	int last = -1, rung = -1;
	float ticks = 0;
	bool deck = false;

	float Sample(int frame, bool climb, bool jump, float dz, float lerp)
	{
		if (climb)
			rung = frame;
		else if (!jump || (last != frame && last + 1 != frame) ||
		         (frame == rung + 1 && dz <= 0) || std::abs(dz) > 26)
			rung = -1;
		if (rung < 0 || (climb && last != frame))
			deck = false;
		last = frame;
		ticks = rung >= 0 && jump ? std::clamp(frame - rung - 1 + lerp, 0.f, end) : 0;
		return ticks;
	}

	bool LeavingDeck() const { return deck && last > rung && ticks < 1; }
};

// If the exit outlasts the push, let the opposite knee bring the arm
// through. Keep the elbows out for balance until the landing clip takes over.
inline Arm Follow(int gait, int i, int lead, float kneeDelta)
{
	float beat = kneeDelta / std::sqrt(kneeDelta * kneeDelta + 196.f);
	Arm swing = Stride(gait, i, true, beat, 0, 0);
	return Balance(swing, {.28f, .65f, 0}, i, lead);
}

struct Push {
	Vec3 drive;
	float weight, ticks;
	int lead;

	Arm Apply(Arm base, int i) const
	{
		float side = i ? -1.f : 1.f;
		// One arm presses down while the other is already sweeping back.
		float press = Ease((ticks - (i == lead ? 1.f : .6f)) / 1.6f);
		Vec3 up(side * .48f, -.55f + 1.35f * press, -.72f);
		Vec3 low(-side * .18f, -1 + .94f * press, -.26f - .74f * press);
		// Recover into a split swing, not the jump's overhead guard.
		float release = Ease((ticks - 2.5f) / 1.5f);
		if (release > 0) {
			Arm swing = Stride(1, i, true, i == lead ? -.75f : .75f, 0, 0);
			up += (swing.upper - up) * release;
			low += (swing.lower - low) * release;
		}
		return {Normalize(base.upper) * (1 - weight) + Normalize(up) * weight,
		        Normalize(base.lower) * (1 - weight) + Normalize(low) * weight};
	}
};

inline Push PushOver(float ticks, int lead)
{
	float lean = Ease(ticks) * Ease((4 - ticks) / 1.5f);
	// Only return to the jump if still airborne past the fourth tick.
	float weight = Ease(ticks) * Ease(Crest::end - ticks);
	float over = Ease((ticks - .5f) / 1.5f);
	Vec3 drive(lead ? -1.8f : 1.8f, -2 - 4 * over, -1 - 3 * over);
	return {drive * lean, weight, ticks, lead};
}

// Two contacts per cycle. At 200 u/s a shorter reach would make the
// whole support phase disappear between two server snapshots.
constexpr float climbRise = 48;
inline float ClimbPhase(int i, float height)
{
	float phase = height / climbRise + .5f * i;
	return phase - std::floor(phase);
}

// Load the foot opposite the gripping hand. Withdraw the heel from the
// wall during recovery and open the knee to the outside for clearance.
inline Leg RungLeg(int i, float height, float scale, Vec3 hip, Vec3 thigh, Vec3 shin, float t)
{
	if (t <= 0 || scale < .5f)
		return {};
	float phase = ClimbPhase(1 - i, height);
	float release = Ease((phase - .43f) / .57f);
	float curl = 4 * release * (1 - release);
	float side = i ? -1.f : 1.f;
	Vec3 target(side * (5.5f + 1.5f * curl), -10.5f + 6 * curl,
	            (-9 + climbRise * (release - phase)) / scale);
	Vec3 heel = thigh + shin;
	Vec3 pole(side * 9, -10, 0);
	return FitLeg(thigh, shin, heel + (target - hip - heel) * t, (pole - thigh) * t, t);
}

// One high step relative to the lip, independent of the map's height.
// Fold the leading leg outside the elbow, then let the exit clip take
// the weight. The trailing heel rolls back instead of taking a second step.
inline Leg VaultLeg(int i, int lead, float top, Vec3 hip, Vec3 thigh, Vec3 shin)
{
	float t = Ease((30 - top) / 30) * Ease((top + 30) / 20);
	if (!t)
		return {};
	float side = i ? -1.f : 1.f;
	float lift = Ease((14 - top) / 24);
	Vec3 target = i == lead ? Vec3(side * 8, -3 - 6 * lift, -20 + 7 * lift)
	                        : Vec3(side * 5, -9 + 12 * lift, -27 - lift);
	Vec3 pole(side * (i == lead ? 10 : 4), -12, 0);
	Vec3 heel = thigh + shin;
	return FitLeg(thigh, shin, heel + (target - hip - heel) * t, (pole - thigh) * t, t);
}

// Unlike a ladder the deck only gives us one purchase. Reach over the lip,
// bear weight on both hands, then peel the leading elbow away first.
struct Ledge {
	Vec3 drive;
	int lead;

	static Ledge Released(int lead) { return {{lead ? -1.8f : 1.8f, -3, -2}, lead}; }

	Vec3 FreeHand(int i) const
	{
		return {i ? -11.f : 11.f, i == lead ? -9.f : -16.f, i == lead ? 2.f : -5.f};
	}

	Vec3 Goal(int i, float depth, float top) const
	{
		float side = i ? -1.f : 1.f;
		float reach = Ease((top - (i == lead ? 18 : 14)) / 16);
		float peel = Ease((-top - (i == lead ? 7 : 11)) / 17);
		Vec3 hand(side * (9 + reach * 2), 1 - depth + 6 * reach, std::clamp(top + 3, -6.f, 32.f));
		// Past a corner there is no second handhold. Counterbalance the
		// pulling shoulder, then fold in for the step onto the deck.
		if (!depth)
			hand = Vec3(side * 16, -8, std::clamp(top + 8, 1.f, 23.f));
		return hand + (FreeHand(i) - hand) * peel;
	}

	// Keep both shoulders on the same chest. Only take up the distance
	// beyond a bent arm's forward reach, fading before the hands peel off.
	float Press(int i, float depth, float top, const Vec3 *joint) const
	{
		if (!depth || top >= 24 || top <= -18)
			return 0;
		Vec3 delta = Goal(i, depth, top) - drive - joint[0];
		float arm = Length(joint[1] - joint[0]) + Length(joint[2] - joint[1]) - .1f;
		float forward = std::sqrt(std::max(0.f, arm * arm - delta.x * delta.x - delta.z * delta.z));
		return std::clamp(-delta.y - forward, 0.f, 2.5f) * Ease((24 - top) / 9) * Ease((top + 18) / 9);
	}
};

inline Ledge LedgePull(float top, int lead, float depth = 19)
{
	float load = Ease((21 - top) / 27);
	float release = Ease((-top - 10) / 19);
	// Reach with the shoulders, not by lengthening the arms. Ease in
	// while approaching and bound the bend above the fixed pelvis.
	float extra = std::max(0.f, depth - 19) * Ease((34 - top) / 16);
	Vec3 press(lead ? -1.f : 1.f, -std::min(10.f, 3 + 5 * load + extra), -6 * load);
	return {press + (Ledge::Released(lead).drive - press) * release, lead};
}

// Alternate support by actual height, so a stopped climber keeps its grip.
// While loaded, root rise cancels the hand's descent exactly. Release, pull
// away from the wall and close on the next rung with a bent two-link elbow.
inline Vec3 ClimbGoal(int i, float height)
{
	float side = i ? -1.0f : 1.0f;
	float phase = ClimbPhase(i, height);
	float release = Ease((phase - .54f) / .46f);
	float curl = 4 * release * (1 - release);
	return {side * (8 + 2 * curl), -15 + 6 * curl, 28 + climbRise * (release - phase)};
}

inline Vec3 Grip(Vec3 goal, float depth)
{
	// Preserve the pull-away arc. The hand bolt sits behind the fingers.
	if (depth >= 12 && depth <= 22)
		goal.y += 15 + 2.5f - depth;
	return goal;
}

// An elbow turn changes the hand's extent. Re-sample after correcting,
// retaining a clear solution if the next reach would cross the plane.
template<class Measure>
inline float FitGrip(float y, float desired, Measure measure, float &gap)
{
	float best = y;
	gap = measure(y);
	for (int pass = 0; pass < 3 && std::abs(gap - desired) > .1f; ++pass) {
		y += std::clamp(desired - gap, -3.f, 3.f);
		float next = measure(y);
		if (next < 0 && gap >= 0) {
			y = (y + best) * .5f;
			next = measure(y);
		}
		if (gap >= 0 && (next < 0 || std::abs(next - desired) >= std::abs(gap - desired)))
			break;
		best = y;
		gap = next;
	}
	return best;
}

inline Arm Climb(int i, Vec3 goal, const Vec3 *joint)
{
	float side = i ? -1.0f : 1.0f;
	Vec3 delta = goal - joint[0];
	float a = Length(joint[1] - joint[0]), b = Length(joint[2] - joint[1]);
	if (a < .1f || b < .1f || Length(delta) < .1f)
		return {joint[1] - joint[0], joint[2] - joint[1]};
	float d = std::clamp(Length(delta), std::abs(a - b) + .05f, a + b - .05f);
	Vec3 axis = Normalize(delta), pole(side * .68f, .42f, -1);
	float along = (d * d + a * a - b * b) / (2 * d);
	Vec3 elbow = axis * along + Normalize(pole - axis * Dot(axis, pole)) * std::sqrt(std::max(0.0f, a * a - along * along));
	return {elbow, axis * d - elbow};
}

} // namespace ghoul::zmotion
