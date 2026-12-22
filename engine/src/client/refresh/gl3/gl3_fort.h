// SPDX-License-Identifier: GPL-2.0-or-later
// gm_fort: local +X forward, +Y left. Geometry shares the sentry FX batch.
static void
FortRod(const sentryPose_t *p, int color, float x, float y, float z,
        float X, float Y, float Z, float width)
{
	sentryPose_t q = *p;
	VectorMA(p->pivot, .5f*(x+X), p->f, q.pivot);
	VectorMA(q.pivot, -.5f*(y+Y), p->right, q.pivot);
	VectorMA(q.pivot, .5f*(z+Z), p->u, q.pivot);
	VectorScale(p->f, X-x, q.f);
	VectorMA(q.f, y-Y, p->right, q.f);
	VectorMA(q.f, Z-z, p->u, q.f);
	float length = VectorNormalize(q.f);
	CrossProduct(q.f, fabsf(q.f[2]) > .95f ? p->f : p->u, q.right);
	VectorNormalize(q.right);
	CrossProduct(q.right, q.f, q.u);
	SentryBox(&q, color, 0, 0, 0, length+.08f, width, width);
}

static void
FortWire(const sentryPose_t *p, int frame)
{
	float sag = frame >= 215 && frame < 220 ? (220-frame)*.18f : 1;
	float shake = frame == 214 ? .85f*sinf(r_newrefdef.time*46) : 0;
	for (int i = -1; i <= 1; i += 2) {
		float y = i*28;
		SentryBox(p, 0x443932, 0,y,9, 2,1.6f,18);
		SentryBox(p, 0x918273, 0,y,16, 2.4f,2,1);
		FortRod(p, 0x786457, -8,y,1, 0,y,8, 1.2f);
		FortRod(p, 0x786457, 8,y,1, 0,y,8, 1.2f);
		FortRod(p, 0xba391f, 0,y,14, -2,y-i*5,11+shake, 2);
		FortRod(p, 0x942811, -2,y-i*5,11+shake, -1,y-i*7,7+shake, 1.2f);
		FortRod(p, 0x99948a, 0,y,14, 0,0,14*sag+shake, .43f);
	}
	float x = 8, z = 9;
	for (int i = 1; i <= 72; ++i) {
		float t = i*(6.2831853f/12), y = i*(56.f/72)-28;
		float X = 8*cosf(t), Z = 1+(8+7.8f*sinf(t)+shake)*sag;
		FortRod(p, i%3 ? 0x8c8b89 : 0xc5c1b6, x,y-56.f/72,z, X,y,Z, .46f);
		if (i%4 == 0)
			FortRod(p, 0x696561, X*.72f,y-1,Z-1, X*1.26f,y+1,Z+1, .42f);
		x = X; z = Z;
	}
}

static void
FortBag(const sentryPose_t *p, float y, float z, float half, int id)
{
	/* Three octagonal rings: pinched edges and a bulging middle seam. */
	static const float corners[8][2] = {{-.7f,-1},{.7f,-1},{1,-.76f},{1,.76f},
	                                    {.7f,1},{-.7f,1},{-1,.76f},{-1,-.76f}};
	static const int colors[] = {0xad9366,0xb19c72,0x99885d,0xbaa578};
	int rgb = p->ghost ? (p->ghost == 201 ? 0x21ffcd : 0xff3930) : colors[id%4];
	gl3fxvtx_t v[3][8] = {0};
	for (int j = 0; j < 3; ++j) {
		for (int i = 0; i < 8; ++i) {
			float scale = j == 1 ? 1 : .87f;
			float shade = (.53f + j*.225f) * (1 + .06f*corners[i][0]);
			gl3fxvtx_t *a = &v[j][i];
			VectorMA(p->pivot, 9.9f*scale*corners[i][0], p->f, a->pos);
			VectorMA(a->pos, -y-half*scale*corners[i][1], p->right, a->pos);
			a->pos[2] += z + 4*j + (j == 1 ? .32f*corners[i][1] : 0);
			for (int k = 0; k < 3; ++k)
				a->rgba[k] = ((rgb >> (16-8*k)) & 255) * (shade/255) * p->light[k];
			a->rgba[3] = p->ghost ? .36f : 1;
		}
	}
	for (int i = 0; i < 8; ++i) {
		int next = (i+1)%8;
		for (int j = 0; j < 2; ++j) {
			gl3fxvtx_t face[] = {v[j][i], v[j+1][i], v[j+1][next], v[j][next]};
			GL3_FX_Add(face, 4, GL_TRIANGLE_FAN);
		}
	}
	gl3fxvtx_t top[8];
	for (int i = 0; i < 8; ++i) top[i] = v[2][7-i];
	GL3_FX_Add(top, 8, GL_TRIANGLE_FAN);
	GL3_FX_Add(v[0], 8, GL_TRIANGLE_FAN);
	if (!p->ghost) for (int i = -1; i <= 1; i += 2) {
		FortRod(p, 0x725c3f, i*9.85f,y-half*.75f,z+3.68f, i*9.85f,y+half*.75f,z+4.32f,.24f);
		SentryBox(p, 0x776445, i*9.8f,y+half*.48f,z+4, .6f,.42f,1.25f);
	}
}

static void
GL3_DrawFort(const entity_t *e)
{
	int frame = e->frame;
	if ((frame > 224 && frame < 230) || frame > 237) return;
	sentryPose_t p = {0};
	VectorCopy(e->origin, p.pivot);
	AngleVectors(e->angles, p.f, p.right, p.u);
	p.ghost = frame >= 234 ? 202 : frame >= 230 ? 201 : 0;
	gl3fxstate_t st;
	GL3_FX_DefaultState(&st);
	st.alphatest = false;
	st.culling = true;
	st.blend = p.ghost ? 1 : 0;
	st.depthwrite = !p.ghost;
	GL3_FX_SetState(&st);
	VectorSet(p.light, 1, 1, 1);
	if (!p.ghost) {
		vec3_t at;
		VectorMA(p.pivot, 12, p.u, at);
		GL3_SoF_LightPoint(at, p.light, 255);
		for (int i = 0; i < 3; ++i) p.light[i] = .47f + .55f*fminf(1.4f,p.light[i]);
	}
	int rows = p.ghost ? (frame-230)%4 : frame < 214 ? frame-210 : 0;
	if (!rows && frame < 220) FortWire(&p, frame);
	if (!rows && p.ghost) FortWire(&p, frame);
	for (int j = p.ghost ? 2*rows-2 : 0; j >= 0 && j < rows*2; ++j) {
		float start = -30;
		for (int i = 0; start < 30; ++i) {
			float width = j%2 && (!i || i == 3) ? 10 : 20;
			FortBag(&p, start+width*.5f, j*8, width*.5f, j*3+i);
			start += width;
		}
	}
	if (p.ghost) {
		float h = rows ? rows*16-15.6f : .4f, w = rows ? 10 : 18;
		for (int i = -1; i <= 1; i += 2) {
			SentryBox(&p, 0, 0,i*30,h, 2*w,.9f,.6f);
			SentryBox(&p, 0, i*w,0,h, .9f,60,.6f);
		}
		h += 19;
		if (p.ghost == 201) {
			FortRod(&p, 0, 0,5,h+4, 0,1,h, 1.6f);
			FortRod(&p, 0, 0,1,h, 0,-6,h+8, 1.6f);
		} else for (int i = -1; i <= 1; i += 2)
			FortRod(&p, 0, 0,5*i,h, 0,-5*i,h+9, 1.6f);
	} else if (frame >= 220 || (rows && e->skinnum)) {
		float t = frame >= 220 ? (frame-219)*.2f : (6-e->skinnum)*.2f;
		for (int i = 0; i < 28; ++i) {
			float h = rows*16 + 8 + (i%7)*1.4f - t*t*24;
			if (h > 0) SentryBox(&p, 0xe2c18d, (i%2 ? 1 : -1)*(10+t*(i%9)),
			                     (i*23)%59-29,h, .8f,.8f,1.6f-t);
		}
	}
}
