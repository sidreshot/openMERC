// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone: c++ -std=c++17 tests/zmotion.cpp -o "$out" && "$out"
#include "../ghoul_zmotion.h"
#include <cassert>
#include <cstdio>

using namespace ghoul;

int main()
{
	// A slash must finish unloading before the short clip cuts to idle.
	for (int style = 0; style < 5; ++style) {
		Vec3 prev;
		for (int ms = -10; ms <= 350; ++ms) {
			float age = ms * .001f;
			Vec3 left = zmotion::Commit(style, 1, age);
			Vec3 right = zmotion::Commit(style, -1, age);
			assert(left.x == -right.x && left.y == 0 && right.y == 0 && left.z == right.z);
			assert(Length(left - prev) < .1f && Length(left) < 4.5f);
			if (ms <= 0 || ms >= 240) assert(Length(left) == 0);
			if (ms == 100) assert(Length(left) > .8f);
			prev = left;
		}
	}
	assert(zmotion::Commit(1, 1, .16f).x < -2 && zmotion::Commit(4, 1, .16f).x > 1);
	assert(zmotion::Commit(2, 1, .1f).z > 0 && zmotion::Commit(3, 1, .1f).z < 0);
	// Desynchronise repeated gaits, never both arms at once or at clip start.
	for (int actor = 53; actor <= 64; ++actor) {
		float prev[2] = {}, low = 0, high = 0;
		bool used[2] = {};
		for (int ms = 0; ms <= 5000; ++ms) {
			for (int i = 0; i < 2; ++i) {
				float w = zmotion::Accent(actor, i, ms * .001f);
				assert((ms || w == 0) && std::abs(w - prev[i]) < .01f);
				prev[i] = w;
				used[i] |= std::abs(w) > .99f;
				low = std::min(low, w);
				high = std::max(high, w);
			}
			assert(prev[0] * prev[1] == 0);
		}
		assert(used[0] && used[1] && low == -1 && high == 1);
	}
	for (int gait = 1; gait <= 3; ++gait)
		for (int i = 0; i < 2; ++i)
			for (float lift : {-1.f, 1.f})
				for (float w : {-1.f, -.5f, .5f, 1.f})
					for (int n = -100; n <= 100; ++n) {
						auto arm = zmotion::Rush(gait, i, n / 100.f, lift, 0, w);
						Vec3 up = Normalize(arm.upper), low = Normalize(arm.lower);
						Vec3 wrist = up * 10 + low * 12;
						assert(Dot(up, low) > -.7f && wrist.y > -14 && wrist.z < 0);
						if (n <= -65) assert(wrist.z > -9 && wrist.y < -5);
						if (n >= 65) assert(up.y > 0);
					}
	// A running hand rises to the chest, not into a straight-arm attack.
	for (int gait = 1; gait <= 3; ++gait)
		for (int i = 0; i < 2; ++i) {
			for (float lift : {-1.f, 0.f, 1.f}) {
				Vec3 prev;
				for (int n = -100; n <= 100; ++n) {
					auto arm = zmotion::Rush(gait, i, n / 100.f, lift, 0);
					Vec3 up = Normalize(arm.upper), low = Normalize(arm.lower);
					Vec3 wrist = up * 10 + low * 12;
					assert(Dot(up, low) > -.65f && wrist.y > -12 && wrist.z < -1);
					if (n <= -65) assert(wrist.z > -9 && wrist.y < -6);
					if (n >= 65) assert(up.y > .55f && wrist.z < -10);
					if (n > -100) assert(Length(wrist - prev) < .5f);
					prev = wrist;
				}
			}
		}
	// A slowed sprint can bury the planted shoe or leave both feet in the air.
	// Correct vertically only, even when a nearly straight leg runs out of reach.
	{
		Vec3 thigh(3, -3, -11), shin(-6, 8, -14), up(0, 0, 1);
		for (float gap : {-3.6f, 0.f, 2.f, 5.f}) {
			auto leg = zmotion::PlantSole({}, thigh, shin, up, gap, 0, 1);
			assert(std::abs(leg.foot.x) < .001f && std::abs(leg.foot.y) < .001f);
			assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
			assert(std::abs(Length(shin + leg.foot - leg.knee) - Length(shin)) < .001f);
			if (gap < 3) assert(std::abs(leg.foot.z + gap) < .001f);
			else assert(leg.foot.z < -2 && leg.foot.z > -gap);
		}
		auto high = zmotion::WalkLeg(2, 1, 16, thigh, shin);
		assert(!Length(zmotion::PlantSole(high, thigh, shin, up, 6, 6, 1).foot - high.foot));
		assert(!Length(zmotion::PlantSole({}, thigh, shin, up, -3, 0, 0).foot));
		// A straight leg cannot reach down farther. Transfer only the
		// remaining clearance of the lower shoe to the pelvis.
		float left = 5 + zmotion::PlantSole({}, thigh, shin, up, 5, 0, 1).foot.z;
		assert(left > .1f && std::abs(left - zmotion::Settle(left, 7, 1)) < .001f);
		assert(zmotion::Settle(7, left, 1) == zmotion::Settle(left, 7, 1));
		assert(zmotion::Settle(0, 4, 1) == 0 && zmotion::Settle(4, -1, 1) == 0);
		assert(zmotion::Settle(3, 4, 0) == 0 && zmotion::Settle(3, 4, .5f) == 1.5f);
		assert(zmotion::Settle(7, 6, 1) <= 4);
	}
	assert(zmotion::ChestWound("GZ_TIGHTCHEST_F") && zmotion::ChestWound("GZ_CHEST_B_T_B"));
	assert(!zmotion::ChestWound("GZ_TIGHTCHEST_LFSHLDR") && !zmotion::ChestWound("_TIGHTCHEST_F"));
	assert(!zmotion::ChestWound("GZ_RBICEP_T_B"));
	for (int actor : {63, 64}) {
		zmotion::ChestHit hit;
		hit.Sample(1, true); // already marked on first sight
		assert(hit.onset < 0);
		assert(hit.Nod(1) == 0);
		hit.Sample(1.1f, false);
		hit.Sample(1.2f, true);
		Vec3 last;
		for (int ms = 0; ms <= 700; ++ms) {
			float t = 1.2f + ms * .001f;
			if (!(ms % 100)) hit.Sample(t, true);
			Vec3 d = hit.Shift(t, actor);
			float nod = hit.Nod(t);
			assert(std::abs(nod - hit.Nod(t - .001f)) < .3f && std::abs(nod) <= 14);
			if (ms == 100) assert(nod > 10);
			if (ms == 240) assert(nod < -7);
			if (ms == 400) assert(nod > 1 && nod < 4);
			if (!ms || ms >= 500) assert(nod == 0);
			assert(Length(d - last) < .11f && hit.onset == 1.2f);
			if (ms == 100) assert(d.y > 4 && (actor == 63 ? d.x < 0 : d.x > 0));
			if (ms == 270) assert(d.y < -1 && d.z < -2);
			if (!ms || ms >= 500) assert(!Length(d));
			last = d;
		}
		hit.forward = zmotion::ChestHit::Forward("STD_SUNHURT_FWD_MRS_2");
		assert(hit.Nod(1.3f) < -10 && hit.Nod(1.44f) > 7);
		assert(hit.Shift(1.3f, actor).y < -4 && !zmotion::ChestHit::Forward("STD_SUNHURT_BK_PK_N"));
		hit.Sample(2, false);
		hit.Sample(2.1f, true);
		assert(hit.Shift(2.2f, actor).y > 4);
		hit.Sample(2.3f, false);
		hit.Sample(3, true);
		assert(hit.onset < 0);
		hit.Sample(3.1f, false);
		hit.Sample(2.9f, true);
		assert(hit.onset < 0);
	}
	assert(zmotion::ArmWound("GZ_RBICEP_T_B") == 2);
	assert(zmotion::ArmWound("GZ_LFOREARM_B_T") == 1);
	assert(!zmotion::ArmWound("_LFOREARM_B_T") && !zmotion::ArmWound("GZ_LCALF_T_B"));
	for (int mark : {1, 2}) {
		zmotion::ArmGuard g;
		g.Sample(1, mark); // already wounded on first sight
		assert(g.onset < 0);
		assert(!g.Flinch(1.1f));
		assert(!g.Tilt(1.1f));
		g.Sample(1.1f, 0);
		g.Sample(1.2f, mark);
		g.Sample(1.2f, mark);
		g.Sample(1.3f, mark);
		assert(g.onset == 1.2f);
		assert(!g.Flinch(1.19f) && g.Flinch(1.3f) && g.Flinch(1.6f));
		assert(!g.Flinch(2.5f));
		float prior = 0;
		for (int ms = -10; ms <= 600; ++ms) {
			float t = g.onset + ms * .001f;
			float roll = g.Tilt(t) * (mark == 1 ? -1 : 1);
			assert(roll == g.Tilt(t) * (mark == 1 ? -1 : 1));
			assert(std::abs(roll - prior) < .25f && std::abs(roll) <= 15);
			if (ms <= 0 || ms >= 500) assert(!roll);
			if (ms == 100) assert(roll > 13);
			if (ms == 300) assert(roll < -3);
			if (ms == 400) assert(roll > -3 && roll < 0);
			prior = roll;
		}
		zmotion::Arm rest{{0, 0, -1}, {0, 0, -1}};
		auto first = g.Apply(rest, 1.25f, 0);
		auto held = g.Apply(rest, 1.6f, 0);
		assert(first.upper.y < 0 && !first.lower.x);
		assert(held.lower.z > 0 && (held.lower.x < 0) == (mark == 1));
		assert(std::abs(g.Apply(rest, 2.25f, 0).lower.x) < std::abs(held.lower.x));
		assert(!g.Apply(rest, 2.5f, 0).lower.x);
		g.Sample(1.4f, 3);
		assert(!g.Tilt(1.41f));
		assert(g.onset < 0);
		g.Sample(1.5f, 0);
		g.Sample(2, mark);
		assert(g.onset < 0);
		g.Sample(2.1f, 0);
		g.Sample(1, mark);
		assert(g.onset < 0);
	}
	// Only an unambiguous, visible leg wound may redirect the guarded side.
	assert(zmotion::LegWound("GZ_RBULKYTHIGH_F") == 2);
	assert(zmotion::LegWound("GZ_LCALF_T_B") == 1);
	assert(!zmotion::LegWound("GZ_RTIGHTBICEP"));
	assert(!zmotion::LegWound("_RBULKYTHIGH"));
	for (int side = 0; side < 2; ++side) {
		Vec3 thigh(0, -5, -14), shin(0, 8, -13);
		// In the walk, the toe can skim the floor with its heel raised.
		auto planted = zmotion::Hobble(side, .12f, -3.58f, 1);
		assert(planted.drive.z < -2 && !Length(planted.Step(thigh, shin).foot));
		assert(!Length(zmotion::Hobble(side, .37f, 4.2f, 1).Step(thigh, shin).foot));
		assert(zmotion::Hobble(side, 1.35f, 5.64f, 1).Step(thigh, shin).foot.y > 2);
		for (int j = -60; j <= 60; ++j) {
			float gap = j * .1f;
			auto hurt = zmotion::Hobble(side, gap, gap, 1);
			auto base = zmotion::Stride(1, 1 - side, false, 0, 0, 0);
			auto free = hurt.Guard(base, false, 1);
			auto catchArm = hurt.Outrigger(free, -.65f);
			auto trail = hurt.Outrigger(free, .65f);
			if (gap >= 0) {
				assert(!Length(catchArm.upper - free.upper) && !Length(trail.lower - free.lower));
			} else if (gap <= -4.5f) {
				float outward = side ? 1.f : -1.f;
				assert(outward * (catchArm.upper.x - free.upper.x) > .2f);
				assert(outward * (trail.lower.x - free.lower.x) > .2f);
				assert(catchArm.upper.y + .35f < trail.upper.y);
				assert(catchArm.lower.z > free.lower.z + .35f);
			}
			auto arc = hurt.Step(thigh, shin);
			assert(std::abs(Length(thigh + arc.knee) - Length(thigh)) < .001f);
			assert(std::abs(Length(shin + arc.foot - arc.knee) - Length(shin)) < .001f);
			assert(arc.foot.z >= -.001f);
			if (j <= 5)
				assert(!Length(arc.knee) && !Length(arc.foot));
			if (j == -60)
				assert(hurt.drive.z < -2 && hurt.drive.x * (side ? -1 : 1) > 1);
			if (j == 60)
				assert(arc.foot.y > 2 && arc.foot.x * (side ? -1 : 1) > 1);
			auto fade = zmotion::Hobble(side, gap, gap, 0);
			assert(!Length(fade.drive) && !Length(fade.Step(thigh, shin).foot));
		}
	}
	// Approach a left jamb, brush past, release. Repainting one snapshot
	// cannot amplify the response. Do not carry it across a missing tick.
	zmotion::Wall wall;
	wall.Sample(1, 0, 0, 1);
	wall.Sample(2, 1, 0, 0);
	assert(!Length(wall.pose));
	wall.Sample(2, 1, 0, .5f);
	assert(wall.pose.x > .25f && wall.pose.x < .5f && !wall.pose.y);
	wall.Sample(2, 1, 0, 1);
	float first = wall.pose.x;
	wall.Sample(2, 1, 0, 1);
	assert(first == wall.pose.x);
	wall.Sample(3, 1, 0, 1);
	assert(wall.pose.x == 1);
	for (int i = 0; i < 2; ++i) {
		auto arm = zmotion::Stride(3, i, true, .7f, 0, 0);
		auto folded = zmotion::Shield(arm, i, 1);
		assert(std::abs(folded.upper.x) < std::abs(arm.upper.x));
		assert(folded.lower.y < arm.lower.y);
		assert(!Length(zmotion::Shield(arm, i, 0).upper - arm.upper));
	}
	wall.Sample(4, 0, 0, 1);
	assert(wall.pose.x > 0 && wall.pose.x < first);
	wall.Sample(5, 0, 0, 1);
	assert(!Length(wall.pose));
	wall.Sample(6, 0, 1, 1);
	assert(wall.pose.y == first && !wall.pose.x);
	wall.Sample(9, 0, 0, .5f);
	assert(!Length(wall.pose));
	// Samples from the low wall on nycctf1. A normal 16-unit step is not a jump.
	zmotion::Flight air;
	float dz[] = {0, 16, 16, 0, 19, 14, 6, -2, -5, 0, 0, 0};
	// Hold each sprint phase still to isolate the jump blend at both seams.
	for (int gait = 1; gait <= 3; ++gait)
		for (int i = 0; i < 2; ++i)
			for (float beat : {-1.f, 0.f, 1.f}) {
				auto base = zmotion::Rush(gait, i, beat, 0, 0);
				zmotion::Flight hop;
				Vec3 start = Normalize(base.upper) * 10 + Normalize(base.lower) * 12, prev = start;
				for (int ms = 0; ms < 1200; ++ms) {
					hop.Sample(ms / 100 + 1, dz[ms / 100], (ms % 100) * .01f);
					auto arm = zmotion::Balance(base, hop.pose, i, 0);
					Vec3 up = Normalize(arm.upper), low = Normalize(arm.lower);
					Vec3 wrist = up * 10 + low * 12;
					assert(Dot(up, low) > -.75f && Length(wrist - prev) < .65f);
					if (!Length(hop.pose)) assert(Length(wrist - start) < .001f);
					prev = wrist;
				}
			}
	for (int n = 0; n < 12; ++n) {
		Vec3 prev = air.pose;
		air.Sample(n+1, dz[n], 0);
		assert(Length(air.pose - prev) < .001f);
		air.Sample(n+1, dz[n], 1);
		Vec3 thigh(0, 4, -16), calf(0, 3, -15);
		for (int i = 0; i < 2; ++i) {
			auto leg = zmotion::Tuck({}, air.pose, i == 0, thigh, calf);
			assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
			assert(std::abs(Length(calf + leg.foot - leg.knee) - Length(calf)) < .001f);
			if (n == 6) {
				assert(leg.foot.z > 5);
				assert(i ? leg.foot.y > 3 : leg.foot.y < -8);
			}
			if (n < 4 || n >= 8) assert(!Length(leg.foot));
		}
		if (n < 4 || n == 11) assert(!Length(air.pose));
		if (n == 6) assert(air.pose.x > .9f);
		if (n == 9) assert(air.pose.z > .45f);
		std::printf("jump %d flight %.2f descend %.2f land %.2f\n", n, air.pose.x, air.pose.y, air.pose.z);
	}
	air.Sample(13, -8, 1);
	air.Sample(14, -16, 1);
	assert(air.pose.y > .3f);
	air.Sample(16, 0, 1);
	assert(!Length(air.pose));
	air.Sample(17, 120, 1);
	assert(!Length(air.pose));
	// A dedicated jump already poses the limbs. Only take its down-speed
	// into the first running step, including a clipped final displacement.
	for (float fall : {3.f, 8.f, 12.f, 24.f}) {
		zmotion::Flight drop;
		drop.Sample(1, 21, 1, true);
		drop.Sample(2, -fall, 1, true);
		assert(!Length(drop.pose));
		float prev = 0;
		for (int ms = 0; ms <= 300; ++ms) {
			int tick = 3 + ms / 100;
			for (int pass = 0; pass < 2; ++pass) {
				drop.Sample(tick, tick == 3 ? -2 : 0, ms % 100 * .01f);
				assert(!drop.pose.x && !drop.pose.y && std::abs(prev - drop.pose.z) < .02f);
				if (pass) assert(prev == drop.pose.z);
				if (ms == 100) {
					assert(std::abs(drop.pose.z - std::min(fall / 14, 1.f)) < .001f);
					std::printf("landing dz %.1f compression %.3f\n", -fall, drop.pose.z);
				}
				if (ms == 200) assert(std::abs(drop.pose.z - std::min(fall / 14, 1.f) * .5f) < .001f);
				if (ms == 300) assert(!drop.pose.z);
				prev = drop.pose.z;
			}
		}
	}
	air.Sample(18, -12, 1, true);
	air.Sample(20, 0, 1);
	assert(!Length(air.pose));
	air.Sample(21, 10, 1, true);
	air.Sample(22, 0, 1);
	assert(!Length(air.pose));
	air.Sample(23, -12, 1, true);
	air.Sample(24, -100, 1);
	assert(!Length(air.pose));
	// The held run frame can leave a shoe hanging toe down. Settle the
	// raised sole, not the heel bolt, then release without moving support.
	for (int i = 0; i < 2; ++i) {
		Vec3 thigh(0, 4, -15), shin(0, 16, 3), last, knee;
		auto walk = zmotion::WalkLeg(3, i, 16, thigh, shin);
		auto prev = walk;
		for (int ms = 0; ms <= 400; ++ms) {
			float age = std::min(ms, 300) * .01f;
			float hold = std::min(1.f, (400-ms) * .01f);
			auto entry = zmotion::BraceLeg(i, 11, age, hold, thigh, shin, walk);
			assert(Length(entry.foot - prev.foot) < .25f && Length(entry.knee - prev.knee) < .25f);
			if (!ms) assert(Length(entry.foot - walk.foot) < .001f && Length(entry.knee - walk.knee) < .001f);
			prev = entry;
			auto leg = zmotion::BraceLeg(i, 11, age, hold, thigh, shin);
			if (ms >= 200) assert(Length(entry.foot - leg.foot) < .001f && Length(entry.knee - leg.knee) < .001f);
			auto planted = zmotion::BraceLeg(1-i, -11, age, hold, thigh, shin);
			assert(!Length(planted.foot) && !Length(planted.knee));
			assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
			assert(std::abs(Length(shin + leg.foot - leg.knee) - Length(shin)) < .001f);
			assert(Length(leg.foot - last) < .25f && Length(leg.knee - knee) < .25f);
			assert(leg.foot.z >= -11);
			if (ms == 200) assert(leg.foot.z < -10 && leg.foot.y < -5);
			if (!ms || ms == 400) assert(!Length(leg.foot) && !Length(leg.knee));
			last = leg.foot;
			knee = leg.knee;
		}
	}
	for (int gait = 1; gait <= 3; ++gait) {
		// Hold three snapshots, then give the body back to the chase.
		for (int sign : {-1, 1}) {
			Vec3 last;
			for (int ms = 0; ms <= 400; ++ms) {
				float age = std::min(ms, 300) * .01f;
				float hold = std::min(1.f, (400-ms) * .01f);
				auto a = zmotion::Startle(gait, age, hold, sign * 45.f);
				assert(Length(a.drive - last) < .1f);
				if (!ms || ms == 400) assert(!Length(a.drive));
				if (ms == 100) assert(a.drive.y > 0);
				if (ms == 300) assert(a.drive.y < -2 && sign * a.drive.x > .5f);
				last = a.drive;
				for (int i = 0; i < 2; ++i) {
					zmotion::Arm base{{0, 0, -1}, {0, -.2f, -1}};
					auto arm = a.Apply(base, i);
					assert(Normalize(arm.upper).z < -.75f);
					if (!ms || ms == 400) assert(Length(arm.upper - base.upper) == 0);
				}
			}
		}
		for (int i = 0; i < 2; ++i) {
			float side = i ? -1.0f : 1.0f;
			// A tucked running heel should pass low in the approach, without
			// stretching either segment or perturbing the other contact.
			Vec3 hipToKnee(0, 4, -15), kneeToHeel(0, 16, 3), heel, knee;
			for (int n = -200; n <= 200; ++n) {
				float gap = .1f * n;
				auto arc = zmotion::WalkLeg(gait, i, gap, hipToKnee, kneeToHeel);
				if (gap <= 2) assert(!Length(arc.foot) && !Length(arc.knee));
				assert(Length(arc.foot - heel) < .25f && Length(arc.knee - knee) < .25f);
				assert(std::abs(Length(hipToKnee + arc.knee) - Length(hipToKnee)) < .001f);
				assert(std::abs(Length(kneeToHeel + arc.foot - arc.knee) - Length(kneeToHeel)) < .001f);
				heel = arc.foot;
				knee = arc.knee;
			}
			assert(heel.y < -5 && heel.z < -7 && heel.z > -14);
			if (gait == 1) assert(std::abs(heel.x) < 1);
			if (gait == 2) assert(i ? heel.z < -12 : heel.z > -10);
			if (gait == 3) assert(side * heel.x > 3);
			std::printf("walk %d side %d heel %.2f %.2f %.2f\n", gait, i, heel.x, heel.y, heel.z);
			for (int sprint = 0; sprint < 2; ++sprint) {
				// Swing arcs are additive: never alter the supporting foot or stretch a leg.
				Vec3 thigh(0, -9, -13), shin(0, 14, -8), lastFoot;
				for (int n = -10; n <= 200; ++n) {
					float clearance = n * .1f;
					auto leg = zmotion::SwingLeg(gait, i, sprint, clearance, thigh, shin);
					assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
					assert(std::abs(Length(shin + leg.foot - leg.knee) - Length(shin)) < .001f);
					if (clearance <= 2)
						assert(Length(leg.foot) == 0 && Length(leg.knee) == 0);
					assert(Length(leg.foot - lastFoot) < .21f);
					lastFoot = leg.foot;
				}
				std::printf("leg %d side %d sprint %d xyz %.2f %.2f %.2f\n", gait, i, sprint, lastFoot.x, lastFoot.y, lastFoot.z);
				assert(lastFoot.z > .5f && lastFoot.z < 6);
				if (gait == 1) assert(lastFoot.y < -1);
				if (gait == 2) assert(i ? lastFoot.z > 2 : lastFoot.z < 1.5f);
				if (gait == 3) assert(side * lastFoot.x > 1);
				float low = 100, high = -100;
				for (int n = 0; n <= 1000; ++n) {
					float a = n * .0062831853f;
					auto arm = zmotion::Stride(gait, i, sprint, .85f * std::sin(a), std::cos(a), 1);
					Vec3 upper = Normalize(arm.upper), lower = Normalize(arm.lower);
					assert(-upper.z >= .75f && std::abs(upper.x) < .42f);
					float reach = -10 * upper.y - 11 * lower.y;
					low = std::min(low, reach);
					high = std::max(high, reach);
				}
				std::printf("gait %d side %d sprint %d reach %.2f .. %.2f\n", gait, i, sprint, low, high);
				assert(high < 12 && high - low > 6);
			}
			Vec3 last;
			for (int ms = -100; ms <= 600; ++ms) {
				auto arm = zmotion::Strike(ms * .001f, side, true, gait - 1);
				Vec3 wrist = Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11;
				if (ms > -100)
					assert(Length(wrist - last) < 1);
				if (ms >= 85 && ms <= 115)
					assert(-wrist.y >= 18);
				if (ms >= 380)
					assert(-wrist.y < 6);
				last = wrist;
			}
		}
	}
	// Play, not the number of visible frames, selects a strike. The same
	// hand can lead twice after a wound, or every other swing normally.
	for (int actor = 53; actor <= 64; ++actor) {
		int mask = 0;
		for (int n = 0; n < 100; ++n) {
			float play = 17.808f + .1f * n;
			int style = zmotion::ComboStyle(actor, play);
			assert(style >= 0 && style < 5);
			mask |= 1 << style;
			assert(zmotion::ComboStyle(actor, play + .001f) == style);
			for (float dt : {.8f, .9f, 1.6f, 1.7f, 1.8f})
				assert(zmotion::ComboStyle(actor, play + dt) != style);
		}
		assert(mask == 31);
	}
	for (int style = 0; style < 5; ++style) {
		Vec3 last;
		for (int ms = -100; ms <= 500; ++ms) {
			auto wrist = [=](float side, bool lead) {
				auto arm = zmotion::Strike(ms * .001f, side, lead, style);
				return Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11;
			};
			Vec3 l = wrist(1, true), r = wrist(-1, true);
			assert(Length(l - Vec3(-r.x, r.y, r.z)) < .001f);
			if (ms > -100) assert(Length(l - last) < 1);
			if (ms >= 85 && ms <= 115) assert(-l.y >= 18 && wrist(-1, false).y - l.y >= 12);
			if (ms >= 380) assert(-l.y < 6);
			if (ms == 100 || ms == 210)
				std::printf("combo %d ms %d wrist %.2f %.2f %.2f\n", style, ms, l.x, l.y, l.z);
			last = l;
		}
	}
	// A close frontal target loads both arms, not a predicted attack hand.
	Vec3 nearEye(0, -48, 24);
	for (Vec3 v : {Vec3(0, -130, 24), Vec3(0, 32, 24), Vec3(40, -5, 24), Vec3(0, -36, 95)})
		assert(zmotion::ReadyWeight(v, false, 0) == 0);
	assert(zmotion::ReadyWeight(nearEye, false, 0) == 1);
	assert(zmotion::ReadyWeight(nearEye, true, .8f) == 1);
	assert(zmotion::ReadyWeight(nearEye, true, 1.2f) == 0);
	// Release the free arm first; meet the same two-handed pose at Play
	// from either injury. A retreat retraces the curve without a timer.
	// Turning around a nearby ally must not drop the guard for one tick.
	assert(zmotion::ReadyWeight({50, -40, 24}, false, 0, true) > .95f);
	assert(zmotion::ReadyWeight({50, -6, 24}, false, 0, true) == 0);
	assert(zmotion::ReadyWeight({0, 60, 24}, false, 0, true) == 0);
	for (int hurt = 0; hurt < 2; ++hurt) {
		// At the end of the approach a brief turn reduced the input to
		// .958 on NYCCTF1. Neither hand should fall out of the ready pose.
		assert(zmotion::LimpReady(.958f, hurt)[hurt] > .95f);
		Vec3 prev[2];
		for (int d = 130; d >= 45; --d) {
			float w = zmotion::ReadyWeight({0, -float(d), 24}, false, 0, true);
			auto load = zmotion::LimpReady(w, hurt);
			assert(load[1-hurt] >= load[hurt]);
			if (d == 88) assert(load[1-hurt] > load[hurt] + .2f);
			for (int i = 0; i < 2; ++i) {
				if (d >= 116) assert(load[i] == 0);
				if (d <= 60) assert(load[i] == 1);
				auto gait = zmotion::Hobble(hurt, 0, -5, 1);
				auto guard = gait.Guard({}, i == hurt, 1);
				auto arm = zmotion::ReadyArm(guard, i ? -1.f : 1.f, 1, load[i]);
				Vec3 wrist = Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11;
				assert(-wrist.y < 12 && wrist.z < -5);
				if (d < 130) assert(Length(wrist - prev[i]) < 1);
				prev[i] = wrist;
			}
		}
	}
	// Keep the loaded elbow low and wrist short of a melee contact even
	// on the longer arms. Sample the transition, not just its endpoints.
	for (int gait = 1; gait <= 3; ++gait)
		for (int i = 0; i < 2; ++i)
			for (float beat : {-1.f, 0.f, 1.f})
				for (int n = 1; n <= 20; ++n) {
					auto run = zmotion::Stride(gait, i, true, beat, 0, 0);
					auto arm = zmotion::ReadyArm(run, i ? -1.f : 1.f, gait, n / 20.f);
					Vec3 up = Normalize(arm.upper), low = Normalize(arm.lower);
					assert(-up.z >= .75f && std::abs(up.x) < .42f);
					assert(Dot(up, low) > -.342f && -(up * 10 + low * 12).z > 5);
					assert(-(up * 10 + low * 12).y <= 12);
					// A long forearm can already exceed 12 in the base sprint.
					float start = -(Normalize(run.upper) * 11 + Normalize(run.lower) * 13).y;
					assert(-(up * 11 + low * 13).y <= (n == 20 ? 12.f : std::max(12.f, start)));
				}
	for (int style = 0; style < 5; ++style) {
		for (bool lead : {false, true}) {
			Vec3 last;
			for (int ms = -100; ms <= 1200; ++ms) {
				float age = ms * .001f;
				auto base = zmotion::Strike(age, 1, lead, style);
				float w = zmotion::ReadyWeight(nearEye, true, age);
				auto arm = zmotion::ReadyArm(base, 1, 1, w);
				Vec3 wrist = Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11;
				if (ms > -100) assert(Length(wrist - last) < 1);
				if (ms >= 75 && ms <= 250) assert(w == 0);
				if (ms >= 380) assert(-wrist.y < 12);
				if (ms == 0 || ms == 800) assert(wrist.z > -10 && -wrist.y > 6);
				last = wrist;
			}
		}
	}
	// Recovery must not invent another jab or move the next attack entry.
	for (int gait = 1; gait <= 3; ++gait)
		for (int style = 0; style < 5; ++style)
			for (float side : {-1.f, 1.f})
				for (bool lead : {false, true}) {
					Vec3 last, loaded;
					for (int ms = 100; ms <= 900; ++ms) {
						float age = ms * .001f;
						float w = zmotion::ReadyWeight(nearEye, true, age);
						auto base = zmotion::ReadyArm(zmotion::Strike(age, side, lead, style), side, gait, w);
						auto arm = zmotion::Recover(base, side, lead, style, age, w);
						if (ms <= 320 || ms >= 790) {
							assert(Length(arm.upper - base.upper) == 0);
							assert(Length(arm.lower - base.lower) == 0);
						}
						Vec3 wrist = Normalize(arm.upper) * 11 + Normalize(arm.lower) * 13;
						if (ms >= 380) {
							assert(-wrist.y < 12 && wrist.z < -4);
							assert(Length(wrist - last) < .22f);
						}
						if (ms == 640) loaded = wrist;
						if (ms == 780) assert(Length(wrist - loaded) > (lead ? 2.f : .5f));
						last = wrist;
					}
				}
	// A short left slash switches to the idle loop during follow-through.
	// Its repeated Play calls and duplicate draws must not restart the guard.
	{
		zmotion::ShortReturn tail;
		assert(!tail.Sample(4, 4, 1, false, true));
		assert(!tail.Sample(4, 4, 1, true, false));
		for (int ms = 290; ms <= 1120; ++ms) {
			float t = 4 + .001f * ms;
			float w = tail.Sample(t, t, 1, false, true);
			assert(w == tail.Sample(t, t, 1, false, true));
			assert(std::abs(w - zmotion::Ease((1.12f - .001f * ms) / .22f)) < .00001f);
		}
		assert(!tail.Sample(5.13f, 5, 1, false, true));
		for (int interrupt = 0; interrupt < 4; ++interrupt) {
			tail.Sample(6, 6, 1, true, false);
			assert(tail.Sample(6.3f, 6.4f, 1, false, true) == 1);
			assert(!tail.Sample(interrupt == 0 ? 6.29f : 6.4f, 6.4f,
			                    interrupt == 1 ? 2 : interrupt == 2 ? 0 : 1, false, interrupt != 3));
			assert(!tail.Sample(6.5f, 6.4f, 1, false, true));
		}
	}
	// Only a rising ladder exit can start the push. Duplicate passes and
	// fractional frames cannot extend it into the next stride.
	zmotion::Crest crest;
	assert(crest.Sample(5, false, true, 20, 1) == 0);
	assert(crest.Sample(6, true, false, 21, 1) == 0);
	for (int tick = 7; tick <= 11; ++tick) {
		for (int f = 0; f <= 100; ++f) {
			float t = crest.Sample(tick, false, true, 21 - 8 * (tick - 7), f * .01f);
			assert(t == crest.Sample(tick, false, true, 21 - 8 * (tick - 7), f * .01f));
			assert(std::abs(t - (tick - 7 + f * .01f)) < .001f);
		}
	}
	for (int i = 0; i < 2; ++i) {
		zmotion::Arm rest{{0, 0, -1}, {0, -1, 0}};
		Vec3 last;
		for (int ms = 0; ms <= 500; ++ms) {
			auto pose = zmotion::PushOver(ms * .01f, i);
			auto a = pose.Apply(rest, i);
			Vec3 hand = Normalize(a.upper) * 10 + Normalize(a.lower) * 11 + pose.drive;
			if (ms) assert(Length(hand - last) < .7f);
			if (!ms || ms == 500) assert(Length(hand - Vec3(0, -11, -10)) < .001f);
			if (ms == 400) {
				// Don't flash the jump's raised fists just before the run.
				zmotion::Arm raised{{0, -1, 0}, {0, -1, .4f}};
				auto free = pose.Apply(raised, 1 - i);
				Vec3 wrist = Normalize(free.upper) * 10 + Normalize(free.lower) * 11;
				assert(Length(pose.drive) == 0 && hand.z < -12 && wrist.z < -12);
				assert(hand.y + 6 < wrist.y);
			}
			if (ms == 100) assert(-hand.y > 15);
			if (ms == 200) assert(hand.z < -17 && pose.drive.y < -4);
			last = hand;
		}
	}
	// Long exits: low wrists even after the push has completely faded.
	for (int gait = 1; gait <= 3; ++gait) {
		for (int i = 0; i < 2; ++i) {
			for (int lead = 0; lead < 2; ++lead) {
				Vec3 last;
				for (int ms = 400; ms <= 800; ++ms) {
					auto pose = zmotion::PushOver(std::min(5.f, ms * .01f), lead);
					auto swing = zmotion::Follow(gait, i, lead, 22 * std::sin(ms * .015f));
					auto arm = pose.Apply(swing, i);
					Vec3 hand = Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11;
					assert(hand.z < -12 && Length(pose.drive) == 0);
					if (ms > 400) assert(Length(hand - last) < .5f);
					last = hand;
				}
			}
		}
	}
	assert(!crest.Sample(12, false, false, 0, 1));
	assert(!crest.Sample(13, false, true, 18, 1));
	// The first jump frame should carry the peeled wrist, not the stock
	// overhead guard. Measure both arms through the first 100 ms.
	for (int i = 0; i < 2; ++i) {
		float x = i ? -7 : 7;
		Vec3 joint[] = {{x, -3, 15}, {x, -13, 15}, {x, -13, 26}};
		zmotion::Arm guard{joint[1] - joint[0], joint[2] - joint[1]};
		auto peeled = zmotion::Ledge::Released(0);
		auto base = zmotion::Climb(i, peeled.FreeHand(i) - peeled.drive, joint);
		Vec3 last = zmotion::LedgePull(-30, 0).Goal(i, 21, -30);
		for (int ms = 0; ms <= 100; ++ms) {
			auto pose = zmotion::PushOver(ms * .01f, 0);
			auto arm = pose.Apply(ms < 100 ? base : guard, i);
			pose.drive += peeled.drive * (1 - pose.weight);
			Vec3 wrist = joint[0] + Normalize(arm.upper) * 10 + Normalize(arm.lower) * 11 + pose.drive;
			assert(Length(wrist - last) < .5f);
			last = wrist;
		}
	}
	crest.Sample(9, true, false, 22, 1);
	crest.deck = true;
	crest.Sample(9, true, false, 22, 1);
	assert(!crest.LeavingDeck());
	crest.Sample(10, false, true, 19, 0);
	assert(crest.LeavingDeck());
	crest.Sample(10, false, true, 19, .9f);
	assert(crest.LeavingDeck());
	crest.Sample(10, false, true, 19, 1);
	assert(!crest.LeavingDeck());
	crest.Sample(12, true, false, 22, 1);
	assert(!crest.deck);
	crest.deck = true;
	assert(!crest.Sample(13, false, true, -3, 1));
	assert(!crest.LeavingDeck());
	crest.Sample(14, true, false, 22, 1);
	assert(!crest.Sample(16, false, true, 20, 1));
	crest.Sample(17, true, false, 22, 1);
	assert(!crest.Sample(18, false, true, 100, 1));
	crest.Sample(19, true, false, 22, 1);
	assert(!crest.Sample(20, false, false, 20, 1));
	assert(!crest.Sample(21, false, true, 20, 1));
	// A rotating fist can overshoot the wall on the first correction.
	// Recheck the surface, and never prefer a clipped pose to a clear one.
	float gap = 0;
	float y = zmotion::FitGrip(-18, .35f, [&](float d) { return 1.5f * (d + 20); }, gap);
	assert(y > -20 && gap >= 0 && gap < 1);
	assert(zmotion::FitGrip(-18, .35f, [](float) { return 3.f; }, gap) == -18);
	assert(zmotion::FitGrip(-18, 6.35f, [](float d) { return d + 22; }, gap) > -16);
	// At 200 units/s a hand must stay planted for at least one server tick.
	for (int i = 0; i < 2; ++i) {
		float x = i ? -7 : 7;
		Vec3 joint[] = {{x, -3, 15}, {x, -3, 5}, {x, -14, 5}};
		// A deck has one fixed edge, not a succession of higher rungs.
		for (float top : {14.f, 4.f, -6.f}) {
			auto pull = zmotion::LedgePull(top, 0);
			Vec3 goal = pull.Goal(i, 17, top);
			auto bent = zmotion::Climb(i, goal - pull.drive, joint);
			Vec3 hand = joint[0] + bent.upper + bent.lower + pull.drive;
			assert(std::abs(hand.z - top - 3) < .1f && std::abs(hand.y + 16) < .1f);
			assert(std::abs(Length(bent.upper) - 10) < .001f && std::abs(Length(bent.lower) - 11) < .001f);
		}
		assert(zmotion::LedgePull(-30, i).Goal(i, 17, -30).z > -10);
		assert(zmotion::LedgePull(30, i).Goal(i, 17, 30).y > -16);
		// A trailing shoulder at a deeper lip has to come forward before
		// the elbow can bend. Do not stretch the forearm to make contact.
		Vec3 back[] = {{x, 2, 12}, {x, 2, 2}, {x, -9, 2}};
		auto far = zmotion::LedgePull(13, 0, 24);
		Vec3 target = far.Goal(i, 24, 13) - far.drive;
		auto reach = zmotion::Climb(i, target, back);
		assert(Length(back[0] + reach.upper + reach.lower - target) < .1f);
		assert(far.drive.y >= -10 && zmotion::LedgePull(-30, 0, 24).drive.y == -3);
		// At the far lip a trailing shoulder can still miss on the first
		// loaded frame. Carry the chest forward, not the hand alone.
		Vec3 trailing[] = {{x, 7, 12}, {x, 7, 2}, {x, -4, 2}};
		auto grip = far.Goal(i, 24, 13);
		Vec3 chest = far.drive;
		chest.y -= far.Press(i, 24, 13, trailing);
		assert(!far.Press(i, 0, 13, trailing) && !far.Press(i, 24, -25, trailing));
		assert(!far.Press(i, 24, 13, back) && !far.Press(i, 24, 26, trailing));
		auto planted = zmotion::Climb(i, grip - chest, trailing);
		assert(Length(trailing[0] + planted.upper + planted.lower + chest - grip) < .1f);
		assert(Length(chest - far.drive) <= 2 && chest.z == far.drive.z);
		// At the corner the unsupported arm spreads, then comes back in.
		Vec3 free = zmotion::LedgePull(-6, i).Goal(i, 0, -6);
		assert(std::abs(free.x) > 13 && free.y > -10 && free.z < 6);
		assert(std::abs(zmotion::LedgePull(-30, i).Goal(i, 0, -30).x) < 12);
		float last = 0;
		int held = 0, longest = 0;
		for (int z = -240; z < 0; ++z) {
			Vec3 goal = zmotion::ClimbGoal(i, float(z));
			auto arm = zmotion::Climb(i, goal, joint);
			for (float depth : {13.f, 16.f, 19.f}) {
				Vec3 grip = zmotion::Grip(goal, depth);
				auto fixed = zmotion::Climb(i, grip, joint);
				Vec3 wrist = joint[0] + fixed.upper + fixed.lower;
				assert(std::abs(Length(fixed.upper) - 10) < .001f);
				assert(std::abs(Length(fixed.lower) - 11) < .001f);
				assert(depth + wrist.y >= 2.49f);
				if (zmotion::ClimbPhase(i, float(z)) <= .54f)
					assert(std::abs(depth + wrist.y - 2.5f) < .001f);
				if (goal.y > -10) assert(depth + wrist.y > 7);
			}
			for (float miss : {0.f, 5.f, 30.f})
				assert(!Length(zmotion::Grip(goal, miss) - goal));
			assert(std::abs(Length(arm.upper) - 10) < .001f);
			assert(std::abs(Length(arm.lower) - 11) < .001f);
			float h = z + (joint[0] + arm.upper + arm.lower).z;
			held = std::abs(h - last) < .001f ? held + 1 : 0;
			longest = std::max(longest, held);
			last = h;
		}
		std::printf("hand %d support %d units\n", i, longest);
		assert(longest >= 20);
		float side = i ? -1.f : 1.f;
		Vec3 hip(4 * side, -4, -3.5f), thigh(2 * side, -12, -5), shin(-side, 4, -17);
		Vec3 heel = hip + thigh + shin, prev;
		// Single lip: no alternating feet on imaginary rungs. Bring the
		// leading knee up once and blend both feet back to the exit clip.
		for (int lead : {0, 1}) {
			Vec3 before;
			for (int n = 320; n >= -320; --n) {
				auto leg = zmotion::VaultLeg(i, lead, .1f * n, hip, thigh, shin);
				assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
				assert(std::abs(Length(shin + leg.foot - leg.knee) - Length(shin)) < .001f);
				if (n == 320 || n <= -300)
					assert(!Length(leg.knee) && !Length(leg.foot));
				if (n == -80) {
					assert(i == lead ? (heel + leg.foot).z > -17 : (heel + leg.foot).z < -25);
					assert(i == lead ? (hip + thigh + leg.knee).z > -5 : (hip + thigh + leg.knee).z < -9);
				}
				assert(Length(leg.foot - before) < .25f);
				before = leg.foot;
			}
		}
		held = longest = 0;
		for (int n = -2400; n <= 0; ++n) {
			float z = n * .1f;
			auto leg = zmotion::RungLeg(i, z, .99f, hip, thigh, shin, 1);
			assert(std::abs(Length(thigh + leg.knee) - Length(thigh)) < .001f);
			assert(std::abs(Length(shin + leg.foot - leg.knee) - Length(shin)) < .001f);
			Vec3 foot = heel + leg.foot;
			float h = z + .99f * foot.z;
			if (n > -2400)
				assert(Length(foot - prev) < .35f);
			held = std::abs(h - last) < .0001f ? held + 1 : 0;
			longest = std::max(longest, held);
			// At the opposite hand's mid-support the shoe is in, not swinging out.
			if ((n + 2400) % 480 == (i ? 100 : 340))
				assert(held >= 99 && foot.y < -10);
			if ((n + 2400) % 480 == (i ? 340 : 100))
				assert(foot.y > -6);
			prev = foot;
			last = h;
		}
		std::printf("foot %d support %.1f units\n", i, longest * .1f);
		assert(longest >= 200);
		auto off = zmotion::RungLeg(i, -40, 1, hip, thigh, shin, 0);
		assert(!Length(off.knee) && !Length(off.foot));
	}
	std::puts("motion tracks passed");
}
