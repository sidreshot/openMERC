// SPDX-License-Identifier: GPL-2.0-or-later
// Campaign enemies: a small position-based solver. The server alone advances time.
#pragma once
#include "ghb_file.h"
#include <algorithm>
#include <array>
#include <vector>

namespace ghoul {
struct RagPose {
	static constexpr int count = 13;
	using Points = std::array<Vec3, count>;
	using Sweep = int (*)(void *, const float *, const float *, float, float *, float *);
	Points bind{}, previous{}, current{};
	uint32_t frame = 0;
	float fraction = 1;
	int sample = 0;
	bool debug = false;

	bool Bind(const GhbFile &f, uint32_t at)
	{
		if (at >= f.frames || !f.hasGeometry) return false;
		static const char *const names[] = {
			"GBOLT_CAP_CHEST_LBICEP_TIGHT", "GBOLT_CAP_LBICEP_LFOREARM_T", "WBOLT_HAND_L",
			"GBOLT_CAP_HIPS_LTHIGH_TIGHT", "GBOLT_CAP_LTHIGH_LCALF_TIGHT", "SBOLT_HEEL_L",
			"GBOLT_CAP_CHEST_RBICEP_TIGHT", "GBOLT_CAP_RBICEP_RFOREARM_T", "WBOLT_HAND_R",
			"GBOLT_CAP_HIPS_RTHIGH_TIGHT", "GBOLT_CAP_RTHIGH_RCALF_TIGHT", "SBOLT_HEEL_R",
			"GBOLT_HEAD_F", "GBOLT_HEAD_B"};
		FramePair pose;
		pose.a = pose.b = at;
		for (int j = 0; j < 14; j++) {
			int n = f.FindNode(names[j]);
			if (n < 0) return false;
			Matrix4 m;
			f.NodeMatrixPose(f.nodes[n], pose, m);
			if (j == 13) bind[12] = (bind[12] + Vec3(m.m[3])) * .5f;
			else bind[j] = Vec3(m.m[3]);
		}
		for (int j : {0,1,3,4,6,7,9,10}) {
			float len = Length(bind[j+1] - bind[j]);
			if (!(len > 3 && len < 35)) return false;
		}
		frame = at;
		previous = current = bind;
		return Length(bind[6]-bind[0]) > 6 && Length(bind[12]-bind[3]) > 15;
	}

	// Translate rigid links in the torso's rotating frame. Reuse the same
	// transform on server triangles, client normals and bolt attachments.
	struct Axes {
		Vec3 x,y,z,origin;
		explicit Axes(const Points &p) {
			origin = (p[3]+p[9])*.5f;
			z = Normalize((p[0]+p[6])*.5f-origin);
			y = Normalize(Cross(z,p[6]-p[0]));
			x = Cross(y,z);
		}
	};
	struct Rotation {
		Vec3 axis;
		float factor;
		void Set(Vec3 a, Vec3 b) {
			a = Normalize(a); b = Normalize(b);
			axis = Cross(a,b);
			float d = Dot(a,b);
			if (d < -.9999f) {
				axis = Normalize(Cross(a, std::fabs(a.x) < .8f ? Vec3(1,0,0) : Vec3(0,1,0)));
				factor = -1;
			} else factor = 1 / (1+d);
		}
		Vec3 Turn(Vec3 v) const {
			if (factor < 0) return axis*(2*Dot(v,axis))-v;
			Vec3 d = Cross(axis,v);
			return v+d+Cross(axis,d)*factor;
		}
	};
	struct Skin {
		const Points &src;
		Points dst;
		Axes a,b;
		Rotation links[count];
		static Points Blend(const RagPose &r) {
			Points d;
			for (int i=0; i<count; ++i) d[i]=r.previous[i]+(r.current[i]-r.previous[i])*r.fraction;
			return d;
		}
		explicit Skin(const RagPose &r) : src(r.bind),dst(Blend(r)),a(src),b(dst) {
			for (int j : {0,1,3,4,6,7,9,10}) links[j].Set(Body(src[j+1]-src[j]),dst[j+1]-dst[j]);
			links[12].Set(Body(src[12]-(src[0]+src[6])*.5f),dst[12]-(dst[0]+dst[6])*.5f);
		}
		Vec3 Body(Vec3 d) const { return b.x*Dot(a.x,d)+b.y*Dot(a.y,d)+b.z*Dot(a.z,d); }
		static int Part(const std::string &n) {
			if (n.find("HEAD")!=n.npos || n.find("FACE")!=n.npos || n.find("HAIR")!=n.npos || n.find("NECK")!=n.npos) return 12;
			if (n.find("HAND_R")!=n.npos) return 7;
			if (n.find("HAND_L")!=n.npos) return 1;
			if (n.find("HEEL_R")!=n.npos) return 10;
			if (n.find("HEEL_L")!=n.npos) return 4;
			auto side=n.rfind('_');
			if (n.compare(0,3,"GZ_")==0) side=2;
			else if (n[0]=='_') side=0;
			if (side==n.npos || side+1>=n.size()) return -1;
			int base=n[side+1]=='R' ? 6 : 0;
			if (n.find("FOREARM")!=n.npos || n.find("OPEN")!=n.npos || n.find("CLOSED")!=n.npos) return base+1;
			if (n.find("BICEP")!=n.npos) return base;
			if (n.find("FOOT")!=n.npos || n.find("CALF")!=n.npos) return base+4;
			if (n.find("THIGH")!=n.npos) return base+3;
			return -1;
		}
		Vec3 Transform(int j,Vec3 v,bool normal=false) const {
			Vec3 body=normal ? Body(v) : b.origin+Body(v-a.origin);
			if (j<0) return body;
			if (normal) return links[j].Turn(body);
			Vec3 moved=dst[j]+links[j].Turn(Body(v-src[j]));
			if (j==12) return moved;
			float w=std::clamp((Length(v-src[j])-1)/5,0.f,1.f);
			if (j%3) body=dst[j-1]+links[j-1].Turn(Body(v-src[j-1]));
			return body+(moved-body)*w;
		}
	};
	void Mesh(const GhbFile &f,std::vector<float> &pos,std::vector<float> *norm=nullptr) const {
		Skin skin(*this);
		const auto &geo=f.geo;
		std::vector<unsigned char> seen(geo.nApos+geo.nAnorm);
		for (auto &sf:geo.surfaces) {
			if (sf.node<0) continue;
			int j=Skin::Part(f.nodes[sf.node].nameUpper);
			for (uint16_t c:sf.tris) {
				int pi=geo.corners[3*c],ni=geo.corners[3*c+1];
				if (pi>=0 && !seen[pi]) {
					seen[pi]=1;
					skin.Transform(j,Vec3(&pos[3*pi])).Store(&pos[3*pi]);
				}
				if (norm && ni>=0 && !seen[geo.nApos+ni]) {
					seen[geo.nApos+ni]=1;
					skin.Transform(j,Vec3(&(*norm)[3*ni]),true).Store(&(*norm)[3*ni]);
				}
			}
		}
	}
};

struct RagSim : RagPose {
	Points rest{},p{},old{};
	Matrix4 world, inverse;
	static constexpr float dt=1.f/100;
	int ticks=0,still=0,contacts=0;
	bool asleep=false,hybrid=false;
	bool collide=false,campaign=false,arms=false;
	int pairs=0;
	static float Radius(int j) { return j==12 ? 5.7f : j%3==0 ? 5.6f : j%6==2 ? 2.3f : 3.4f; }
	static float MassInv(int j) { return j%3==0 && j!=12 ? .45f : 1; }
	void Kick(Vec3 pt,Vec3 impulse) {
		for(int j=0;j<count;j++) {
			Vec3 d=p[j]-pt;
			old[j]=old[j]-impulse*(dt*(.06f+.94f*144/(144+Dot(d,d))));
		}
		still=0; asleep=false;
	}
	void Link(int i,int j,float low,float high,float k=1) {
		Vec3 d=p[j]-p[i]; float len=Length(d);
		if (len<.001f) return;
		float a=MassInv(i),b=MassInv(j);
		Vec3 corr=d*((len-std::clamp(len,low,high))*k/(len*(a+b)));
		p[i]+=corr*a; p[j]+=corr*(-b);
	}
	// Pelvis-relative cone, then a single knee hinge with a little lateral play.
	// The running frames already carry a deep tuck. Relax it progressively
	// rather than snapping the entire stride into a standing pose on impact.
	void Leg(int hip,const Axes &body) {
		constexpr float deg=.017453293f;
		const int knee=hip+1, heel=hip+2;
		float side=hip==3 ? -1.f : 1.f;
		Vec3 a=Normalize(p[knee]-p[hip]),b=Normalize(p[heel]-p[knee]);
		float tuck=std::max(0.f,1-ticks/45.f);
		float pitch=std::clamp(std::atan2(Dot(a,body.y),-Dot(a,body.z)),-22*deg,(60+34*tuck)*deg);
		float spread=std::clamp(side*Dot(a,body.x),-.09f,.55f);
		Vec3 axis=(body.y*std::sin(pitch)-body.z*std::cos(pitch))*std::sqrt(1-spread*spread)+body.x*(side*spread);
		Vec3 hinge=Normalize(body.x-axis*Dot(body.x,axis));
		Vec3 pole=Cross(hinge,axis);
		float flex=std::clamp(std::atan2(-Dot(b,pole),Dot(b,axis)),3*deg,(87+35*tuck)*deg);
		float lateral=std::clamp(Dot(b,hinge),-.11f,.11f);
		Vec3 shin=(axis*std::cos(flex)-pole*std::sin(flex))*std::sqrt(1-lateral*lateral)+hinge*lateral;
		Vec3 thighError=(axis-a)*Length(rest[knee]-rest[hip]);
		Vec3 shinError=(shin-b)*Length(rest[heel]-rest[knee]);
		// Give the pelvis the reaction too: a trapped foot must not get
		// dragged through the floor in order to meet an angular constraint.
		p[hip]+=thighError*(-.42f*MassInv(hip));
		p[knee]+=(thighError-shinError)*.42f;
		p[heel]+=shinError*.42f;
	}

	// Dampen motion relative to the turning chest, not the flight of the body.
	void DampArms() {
		Axes a(old),b(p);
		for (int i : {0,6}) for (int j : {i+1,i+2}) {
			Vec3 d=p[j]-p[i];
			Vec3 carried=old[i]+a.x*Dot(b.x,d)+a.y*Dot(b.y,d)+a.z*Dot(b.z,d);
			old[j]+=(carried-old[j])*(j==i+1 ? .25f : .32f);
		}
	}
	void Arm(int i,const Axes &body) {
		Vec3 upper=Normalize(p[i+1]-p[i]),lower=Normalize(p[i+2]-p[i+1]);
		float side=i==0 ? -1.f : 1.f;
		// Keep the elbow outside the ribs. Allow a raised weapon pose at release.
		float release=std::min(1.f,ticks/30.f);
		Vec3 axis=Normalize(upper+body.x*(side*std::max(0.f,.03f-side*Dot(upper,body.x)))
		                    -body.z*std::max(0.f,Dot(upper,body.z)-(.72f-.56f*release))
		                    +body.y*std::max(0.f,-.48f-Dot(upper,body.y)));
		// Carry the bend direction with the upper arm. Crossing the shoulder
		// line must not flip the hinge when a hand hits a wall.
		Rotation swing;
		swing.Set(body.z*(-1.f),axis);
		Vec3 pole=swing.Turn(body.y);
		Vec3 hinge=Cross(axis,pole);
		float forward=std::max(.10f,Dot(lower,pole));
		float roll=std::clamp(side*Dot(lower,hinge),-1.8f*forward,forward);
		Vec3 bend=Normalize(pole*forward+hinge*(side*roll));
		// old is fixed at the start of this step across solver iterations.
		float prev=Dot(Normalize(old[i+1]-old[i]),Normalize(old[i+2]-old[i+1]));
		float flex=std::acos(std::clamp(prev,-.45f,.994f));
		float c=std::clamp(Dot(lower,axis),std::cos(flex+6.f*dt),std::cos(flex-6.f*dt));
		Vec3 fore=axis*c+bend*std::sqrt(std::max(0.f,1-c*c));
		Vec3 a=(axis-upper)*Length(rest[i+1]-rest[i]);
		Vec3 b=(fore-lower)*Length(rest[i+2]-rest[i+1]);
		p[i]+=a*(-.18f*MassInv(i));
		p[i+1]+=(a-b)*.18f;
		p[i+2]+=b*.18f;
	}

	struct Capsule { int a,b; float radius; };
	static constexpr Capsule links[]={
		{3,4,3.7f},{4,5,3.0f},{9,10,3.7f},{10,11,3.0f},
		{0,1,2.7f},{1,2,2.3f},{6,7,2.7f},{7,8,2.3f},
		{0,6,5.8f},{3,9,5.6f},{0,3,5.f},{6,9,5.f},{12,12,5.6f}};
	// Closest points on two finite segments, including parallel and point cases.
	// Other bodies are read-only during this instance's tick. Never write into
	// an already published (or sleeping) pose from a different edict's think.
	void Separate(Capsule a,const RagSim &other,Capsule b) {
		float radius=a.radius+b.radius;
		for (int i=0;i<3;i++) {
			float l=p[a.a][i],m=p[a.b][i],r=other.p[b.a][i],s=other.p[b.b][i];
			if (std::min(l,m)>std::max(r,s)+radius || std::min(r,s)>std::max(l,m)+radius) return;
		}
		Vec3 u=p[a.b]-p[a.a],v=other.p[b.b]-other.p[b.a],w=p[a.a]-other.p[b.a];
		float aa=Dot(u,u),bb=Dot(v,v),ab=Dot(u,v),aw=Dot(u,w),bw=Dot(v,w);
		float det=aa*bb-ab*ab;
		auto sat=[](float t){return std::clamp(t,0.f,1.f);};
		float s=det>.001f ? sat((ab*bw-bb*aw)/det) : 0;
		float t=bb>.001f ? sat((bw+s*ab)/bb) : 0;
		s=aa>.001f ? sat((t*ab-aw)/aa) : 0;
		Vec3 d=w+u*s-v*t;
		float dist2=Dot(d,d);
		if (dist2>=radius*radius || dist2<.000001f) return;
		bool self=this==&other;
		float dist=std::sqrt(dist2);
		Vec3 delta=d*(std::min(.65f,(radius-dist)*(self ? .35f : .42f))/dist);
		p[a.a]+=delta*(1-s); p[a.b]+=delta*s;
		if (self) {
			p[b.a]+=delta*(t-1); p[b.b]+=delta*(-t);
		} else pairs++;
	}
	void Constraints(const std::vector<const RagSim *> &nearby,int iteration) {
		Axes body(p);
		Leg(3,body); Leg(9,body);
		if (arms) { Arm(0,body); Arm(6,body); }
		for (int i=0;i<4;i++) {
			if (i<2) for (int j=2;j<4;j++) Separate(links[i],*this,links[j]);
			for (int j=5;j<=7;j+=2) Separate(links[i],*this,links[j]);
		}
		if (iteration%3==0) for (const RagSim *other:nearby)
			for (auto a:links) for (auto b:links) Separate(a,*other,b);
	}
	void Step(void *ent,Sweep sweep,const std::vector<const RagSim *> &nearby) {
		Points start=p,plane{},normal{};
		if (arms) DampArms();
		float limit=100.f*dt;
		for (int i=0;i<count;i++) {
			Vec3 v=(p[i]-old[i])*(collide && i%6>=3 ? .972f : .985f);
			if (collide) limit=std::max(limit,Length(v)+800*dt*dt);
			p[i]+=v+Vec3(0,0,-800*dt*dt);
			// Solve contact and bone lengths together. Clipping only after
			// the last iteration compressed knees into planted shins.
			if (sweep(ent,&start[i].x,&p[i].x,Radius(i),&plane[i].x,&normal[i].x))
				p[i]=plane[i];
		}
		old=start;
		// A fading drive holds the upper body for the first part of a hit.
		float tone=hybrid ? std::max(0.f,1-ticks/18.f) : 0;
		for (int iteration=0;iteration<(collide ? 10 : 7);iteration++) {
			if (collide) Constraints(nearby,iteration);
			auto rigid=[&](int i,int j){float l=Length(rest[j]-rest[i]);Link(i,j,l,l);};
			for (int i:{0,3,6,9}) {
				rigid(i,i+1); rigid(i+1,i+2);
				float span=Length(rest[i+1]-rest[i])+Length(rest[i+2]-rest[i+1]);
				Link(i,i+2,span*(i%6 ? .51f : .38f),span*.997f);
				if (tone>0) for (int j:{i+1,i+2}) p[j]+=(p[i]-p[j]+rest[j]-rest[i])*(tone*.035f);
			}
			Link(4,10,7,33); Link(5,11,6,45); Link(2,8,5,80);
			for (int i:{0,6}) {
				Link(i+1,i+3,12,50); Link(i+2,i+3,8,50);
				Link(i+4,i,22,55); Link(i+2,12,8,60);
				rigid(i,12); rigid(i,i+3);
			}
			rigid(0,6); rigid(3,9); rigid(0,9); rigid(6,3);
			for (int i:{3,9}) { float l=Length(rest[12]-rest[i]); Link(i,12,l*.94f,l*1.02f); }
			for (int i=0;i<count;i++) {
				float depth=Dot(plane[i]-p[i],normal[i]);
				if (depth>0) p[i]+=normal[i]*depth;
			}
		}
		contacts=0;
		float travel=0;
		for (int i=0;i<count;i++) {
			Vec3 hit,n=normal[i];
			if (sweep(ent,&start[i].x,&p[i].x,Radius(i),&hit.x,&n.x)) p[i]=hit;
			else if (Dot(p[i]-plane[i],n)>.05f) n=Vec3();
			if (Dot(n,n)>.5f) {
				Vec3 v=p[i]-start[i];
				p[i]+=n*.04f;
				Vec3 slide=v-n*Dot(v,n);
				old[i]=p[i]-slide*(Length(slide)<.1f ? 0.f : .67f);
				if (n.z>.45f) contacts++;
			}
			// Depenetrating a live pose in a door jamb can move a joint
			// several units in one step. Don't launch the body on the next.
			if (collide) {
				Vec3 v=p[i]-old[i];
				if (Dot(v,v)>limit*limit) old[i]=p[i]-Normalize(v)*limit;
			}
			travel=std::max(travel,Length(p[i]-start[i]));
		}

		ticks++;
		still=(contacts>=3 && travel<.11f) ? still+1 : 0;
		asleep=still>=20;
	}
};
} // namespace ghoul
