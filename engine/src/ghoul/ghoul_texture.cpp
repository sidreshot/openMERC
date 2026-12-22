// SPDX-License-Identifier: GPL-2.0-or-later
// OpenMerc Ghoul model system - image lists (.ifl / single .tga), TGA decoding, mip chains and texture upload
// through the renderer's GL table.
// Implements: SPEC-012 section 8 "Textures" (lookup order, COMSKIN fallback, DEFAULT.TGA, CUSTOM/ entries,
//             clamped image index, TGA rules, gamma, 2x2 mip chain, upload level, _NOMIP, wrap), statistics
//             40/41; SPEC-AMEND-002 item 6 (.ifl answers); SPEC-121 (.ifl use)

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>

#include "ghoul_gl.h"
#include "ghoul_internal.h"
#include "header/om_tess.h"

namespace ghoul {

int g_drawRole = OM_GHOUL_CLIENT; // set by instance drawing: menu objects upload at full detail

static bool LoadBytes(const std::string &path, std::vector<uint8_t> &out)
{
	if (!Host().load_file)
		return false;
	void *d = nullptr;
	int n = Host().load_file(Host().ctx, path.c_str(), &d);
	if (n < 0 || !d)
	{
		if (d && Host().free_file)
			Host().free_file(Host().ctx, d);
		return false;
	}
	out.assign((const uint8_t *)d, (const uint8_t *)d + n);
	if (Host().free_file)
		Host().free_file(Host().ctx, d);
	return true;
}

// Guns, bolted and dropped weapons, turrets and thrown charges. Not the briefcase, not a scope lens,
// not the arms skin (that one lives in comskin and is a different texture on the same view model).
static bool IsWeaponMetal(const std::string &u)
{
	size_t slash = u.find_last_of('/');
	const std::string base = slash == std::string::npos ? u : u.substr(slash + 1);
	if (u.find("/WEAPON/") != std::string::npos)
		return base != "WINDOW";
	if (base.compare(0, 2, "W_") == 0 && base.find("BRIEFCASE") == std::string::npos)
		return true;
	if (u.find("/GUN_AUTO/") != std::string::npos || u.find("/GUN_BIG/") != std::string::npos)
		return true;
	return base == "GRENADE" || base == "CLAYMORE" || base == "C4" || base == "SHELL" || base == "SHELL_SHOTGUN";
}

// openMERC GFX-modern (r_om_tess): the models that are round in truth (barrels, bins, cans, cones, pots) and may
// be drawn curved - Ghoul/om_round.txt, one folder or name part per line (upper case compare, '#' comments)
static bool IsRound(const std::string &upper)
{
	static std::vector<std::string> parts;
	static bool loaded;
	if (!loaded)
	{
		std::vector<uint8_t> d;
		loaded = true;
		if (LoadBytes("Ghoul/om_round.txt", d))
		{
			std::string line;
			d.push_back('\n');
			for (uint8_t c : d)
			{
				if (c == '\n' || c == '\r')
				{
					size_t h = line.find('#');
					if (h != std::string::npos)
						line.erase(h);
					size_t a = line.find_first_not_of(" \t"), b = line.find_last_not_of(" \t");
					if (a != std::string::npos)
						parts.push_back(Upper(line.substr(a, b - a + 1)));
					line.clear();
				}
				else
					line.push_back((char)(c == '\\' ? '/' : c));
			}
		}
	}
	const char *ptrs[128];
	int n = (int)parts.size();
	int i;
	if (n > 128)
		n = 128;
	for (i = 0; i < n; i++)
		ptrs[i] = parts[(size_t)i].c_str();
	if (OM_TessNameRound(upper.c_str(), ptrs, n))
		return true;
	/* a list longer than the stack block: the tail is still a name match */
	for (size_t k = 128; k < parts.size(); k++)
		if (upper.find(parts[k]) != std::string::npos)
			return true;
	return false;
}

static std::string StripExt(const std::string &n)
{
	size_t slash = n.find_last_of('/');
	size_t dot = n.find_last_of('.');
	if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
		return n.substr(0, dot);
	return n;
}

static std::string ComskinDir(const std::string &d)
{
	// D cut after "GHOUL" + one character, then "COMSKIN/"
	return d.size() >= 6 ? d.substr(0, 6) + "COMSKIN/" : std::string("GHOUL/COMSKIN/");
}

static void ParseIfl(const std::vector<uint8_t> &data, std::vector<std::string> &out)
{
	std::string cur;
	auto flush = [&]() {
		size_t e = cur.find_last_not_of(" \t\f\v");
		std::string s = e == std::string::npos ? std::string() : cur.substr(0, e + 1); // leading kept
		if (!s.empty())
			out.push_back(StripExt(NormalizeName(s)));
		cur.clear();
	};
	for (uint8_t c : data)
	{
		if (c == '\n' || c == '\r' || c == 0)
			flush();
		else
			cur.push_back((char)c);
	}
	flush();
}

// try <dir><N>.IFL, then <dir><N>.TGA
static bool TryList(const std::string &dir, const std::string &n, ImageList &l)
{
	std::vector<uint8_t> d;
	if (LoadBytes(dir + n + ".IFL", d))
	{
		std::vector<std::string> imgs;
		ParseIfl(d, imgs);
		if (!imgs.empty())
		{
			l.images = imgs;
			l.dir = dir;
			return true;
		}
	}
	// openMERC: only whether the image is there - its length, not the whole file read and copied
	if (Host().file_length ? Host().file_length(Host().ctx, (dir + n + ".TGA").c_str()) >= 0
	                       : LoadBytes(dir + n + ".TGA", d))
	{
		l.images.assign(1, n);
		l.dir = dir;
		return true;
	}
	return false;
}

ImageList *AcquireImageList(const std::string &modelDir, const std::string &name)
{
	if (name.empty())
		return nullptr;
	std::string n = NormalizeName(name);
	if (n.size() > 4 && n[n.size() - 4] == '.')
		n = n.substr(0, n.size() - 4);
	std::string d = NormalizeName(modelDir);
	if (!d.empty() && d.back() != '/')
		d.push_back('/');
	std::string key = d + n;
	auto it = G().imageLists.find(key);
	if (it == G().imageLists.end())
	{
		std::unique_ptr<ImageList> l(new ImageList());
		l->key = key;
		if (TryList(d, n, *l) || TryList(ComskinDir(d), n, *l))
			l->found = true;
		else
			Print("Ghoul :%s%s not found\n", ComskinDir(d).c_str(), n.c_str());
		l->textures.assign(l->images.size(), nullptr);
		it = G().imageLists.insert(std::make_pair(key, std::move(l))).first;
	}
	ImageList *l = it->second.get();
	l->refs++;
	return l->found ? l : nullptr;
}

void ReleaseImageList(ImageList *l)
{
	if (l)
		l->refs--;
}

int ImageListAddCustom(ImageList *l, const std::string &upperName)
{
	if (!l)
		return -1;
	l->images.push_back(upperName);
	l->textures.push_back(nullptr);
	return (int)l->images.size() - 1;
}

static Texture *GetTexture(const std::string &name)
{
	auto it = G().textures.find(name);
	if (it != G().textures.end())
		return it->second.get();
	std::unique_ptr<Texture> t(new Texture());
	t->name = name;
	Texture *r = t.get();
	G().textures[name] = std::move(t);
	return r;
}

static bool Pow2(int v);

/* png/jpg are top row first. The TGA path stores bottom-up and flips; this copies straight and applies the same gamma. */
static bool DecodeRGBA(const uint8_t *px, int w, int h, const std::string &name, Texture &out)
{
	if (!Pow2(w) || !Pow2(h))
		return false;
	out.width = w;
	out.height = h;
	out.rgba.resize((size_t)w * h * 4);
	const unsigned char *gamma = G().gamma;
	unsigned opaque = 255;
	for (int y = 0; y < h; y++)
	{
		const uint8_t *src = px + (size_t)y * w * 4;
		uint8_t *dst = &out.rgba[(size_t)y * w * 4];
		for (int x = 0; x < w; x++, src += 4, dst += 4)
		{
			dst[0] = gamma[src[0]];
			dst[1] = gamma[src[1]];
			dst[2] = gamma[src[2]];
			dst[3] = src[3];
			opaque &= src[3];
		}
	}
	out.hasAlpha = opaque != 255;
	out.nomip = name.find("_NOMIP") != std::string::npos;
	return true;
}

/* a replacement of a Ghoul skin: a loose .tga/.png/.jpg (directory mounts, so base/ghoul wins over the pak), else a
   .png/.jpg anywhere in the search. The pak .tga is left for the caller. kind 0 = tga, 1 = png/jpg. */
static bool LoadReplacement(const std::string &name, void **data, int *n, int *kind)
{
	static const char *looseExt[] = {".TGA", ".PNG", ".JPG"};
	*data = nullptr;
	*n = -1;
	*kind = 0;
	if (Host().load_loose)
	{
		for (const char *e : looseExt)
		{
			void *d = nullptr;
			int len = Host().load_loose(Host().ctx, (name + e).c_str(), &d);
			if (len >= 0 && d)
			{
				*data = d;
				*n = len;
				*kind = e[1] == 'T' ? 0 : 1;
				return true;
			}
		}
	}
	if (!Host().load_file)
		return false;
	static const char *alt[] = {".PNG", ".JPG"};
	for (const char *e : alt)
	{
		void *d = nullptr;
		int len = Host().load_file(Host().ctx, (name + e).c_str(), &d);
		if (len >= 0 && d)
		{
			*data = d;
			*n = len;
			*kind = 1;
			return true;
		}
	}
	return false;
}

static bool DecodeLoaded(Texture *t, void *d, int n, int kind)
{
	if (kind == 0)
		return DecodeTGA((const uint8_t *)d, (size_t)n, t->name, *t);
	if (!Host().decode_image)
		return false;
	int w = 0, h = 0;
	unsigned char *px = Host().decode_image(Host().ctx, d, n, &w, &h);
	if (!px)
		return false;
	bool ok = DecodeRGBA(px, w, h, t->name, *t);
	free(px);
	return ok;
}

// openMERC: decoded from the host's buffer (LoadBytes copied the whole file first)
static bool DecodeFile(Texture *t)
{
	if (!Host().load_file && !Host().load_loose)
		return false;
	void *d = nullptr;
	int n = -1, kind = 0;
	bool repl = LoadReplacement(t->name, &d, &n, &kind);
	bool ok = repl && DecodeLoaded(t, d, n, kind);
	if (d && Host().free_file)
		Host().free_file(Host().ctx, d);
	if (ok)
		return true;
	if (!Host().load_file)
		return false;
	d = nullptr;
	n = Host().load_file(Host().ctx, (t->name + ".TGA").c_str(), &d);
	ok = n >= 0 && d && DecodeTGA((const uint8_t *)d, (size_t)n, t->name, *t);
	if (d && Host().free_file)
		Host().free_file(Host().ctx, d);
	return ok;
}

Texture *ListTexture(ImageList *l, int index, bool load)
{
	if (!l || l->images.empty())
		return nullptr;
	if (index < 0)
		index = 0;
	if (index >= (int)l->images.size())
		index = (int)l->images.size() - 1; // clamped, no wrap-around
	Texture *&slot = l->textures[index];
	if (!slot)
	{
		const std::string &e = l->images[index];
		std::string full = e.compare(0, 7, "CUSTOM/") == 0 ? "GHOUL/" + e : l->dir + e;
		slot = GetTexture(full);
	}
	Texture *t = slot;
	t->usedSincePurge = true;
	if (load && G().gl && !t->decoded)
	{
		if (!t->missing && DecodeFile(t))
			t->decoded = true;
		else if (t->name != "GHOUL/COMSKIN/DEFAULT")
		{
			if (!t->missing)
				Print("Ghoul :%s not found\n", t->name.c_str());
			t->missing = true;
			Texture *def = GetTexture("GHOUL/COMSKIN/DEFAULT");
			if (!def->decoded && !DecodeFile(def))
				Fatal("Default Texture Not Found");
			def->decoded = true;
			def->usedSincePurge = true;
			slot = def;
			t = def;
		}
		else
			Fatal("Default Texture Not Found");
	}
	t->refs = std::max(t->refs, 1);
	return t;
}

// openMERC: the textures an object is about to decode one by one (Object::Prepare), decoded at once on all cores - a
// character's first spawn was mostly its skins' decoding. The files are read here on the calling thread (the host's
// file system is not shared), only the decoding runs on the workers, and only for files whose header DecodeTGA
// accepts (its fatal errors stay on the calling thread, in ListTexture). Anything not decoded here is decoded by
// ListTexture as before; the result is the same texture either way.
static bool Pow2(int v);
void DecodeAhead(const std::vector<std::pair<ImageList *, int>> &want)
{
	struct job_t
	{
		Texture *t;
		void *data;
		int n;
	};
	std::vector<job_t> jobs;
	size_t texels = 0;

	if (!G().gl || !Host().load_file)
		return;
	for (const auto &w : want)
	{
		Texture *t = ListTexture(w.first, w.second, false);
		bool dup = false;
		if (!t || t->decoded || t->missing)
			continue;
		for (const job_t &j : jobs)
			dup |= (j.t == t);
		if (dup)
			continue;
		void *repl = nullptr;
		int rn = -1, rkind = 0;
		if (LoadReplacement(t->name, &repl, &rn, &rkind))
		{
			t->decoded = DecodeLoaded(t, repl, rn, rkind);
			if (repl && Host().free_file)
				Host().free_file(Host().ctx, repl);
			if (t->decoded)
				continue;
		}
		void *d = nullptr;
		int n = Host().load_file(Host().ctx, (t->name + ".TGA").c_str(), &d);
		const uint8_t *h = (const uint8_t *)d;
		if (n < 18 || !d || (h[2] != 2 && h[2] != 10) || h[1] != 0 || (h[16] != 24 && h[16] != 32) ||
		    !Pow2(h[12] | (h[13] << 8)) || !Pow2(h[14] | (h[15] << 8)))
		{
			if (d && Host().free_file)
				Host().free_file(Host().ctx, d);
			continue; // ListTexture decides (default texture, fatal error) as before
		}
		texels += (size_t)(h[12] | (h[13] << 8)) * (h[14] | (h[15] << 8));
		jobs.push_back({t, d, n});
	}
	if (jobs.empty())
		return;

	std::atomic<size_t> next(0);
	auto work = [&]() {
		for (size_t k; (k = next.fetch_add(1)) < jobs.size();)
		{
			job_t &j = jobs[k];
			j.t->decoded = DecodeTGA((const uint8_t *)j.data, (size_t)j.n, j.t->name, *j.t);
		}
	};
	// threads only where there is work for them (a thread costs some tens of microseconds)
	unsigned hw = std::max(1u, std::thread::hardware_concurrency());
	unsigned nt = (unsigned)std::min<size_t>(std::min<size_t>(hw, 8), jobs.size());
	if (texels < 256 * 256 * 2)
		nt = 1;
	std::vector<std::thread> pool;
	for (unsigned i = 1; i < nt; i++)
		pool.emplace_back(work);
	work();
	for (std::thread &th : pool)
		th.join();
	for (job_t &j : jobs)
		if (Host().free_file)
			Host().free_file(Host().ctx, j.data);
}

// ------------------------------------------------------------------ TGA (SPEC-012 TGA rules)

// fb5: up to 8192 (HD packs); the original stopped at 1024 with a fatal error
static bool Pow2(int v) { return v > 0 && v <= 8192 && (v & (v - 1)) == 0; }

bool DecodeTGA(const uint8_t *d, size_t n, const std::string &name, Texture &out)
{
	if (n < 18)
		return false;
	int idlen = d[0], cmap = d[1], type = d[2];
	int w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bpp = d[16];
	if (type != 2 && type != 10)
		Fatal("LoadTGA: Only type 2 and 10 targa RGB images supported: %s", name.c_str());
	if (cmap != 0 || (bpp != 24 && bpp != 32))
		Fatal("LoadTGA: Only 32 or 24 bit images supported (no colormaps): %s", name.c_str());
	if (!Pow2(w) || !Pow2(h))
		Fatal("LoadTGA: Bitmap is not a power of 2 (1,2,4,8,16,32,64,128,256): %s", name.c_str());
	int bytes = bpp / 8;
	size_t p = 18 + (size_t)idlen;
	std::vector<uint8_t> px((size_t)w * h * 4, 0);
	size_t count = (size_t)w * h;
	auto put = [&](size_t i, const uint8_t *s) {
		uint8_t *o = &px[i * 4];
		o[0] = s[2];
		o[1] = s[1];
		o[2] = s[0];
		o[3] = bytes == 4 ? s[3] : 255;
	};
	if (type == 2)
	{
		for (size_t i = 0; i < count; i++, p += bytes)
		{
			if (p + bytes > n)
				break;
			put(i, d + p);
		}
	}
	else
	{
		size_t i = 0;
		while (i < count && p < n)
		{
			int hdr = d[p++];
			int run = (hdr & 0x7f) + 1;
			if (hdr & 0x80)
			{
				if (p + bytes > n)
					break;
				for (int k = 0; k < run && i < count; k++)
					put(i++, d + p);
				p += bytes;
			}
			else
			{
				for (int k = 0; k < run && i < count; k++, p += bytes)
				{
					if (p + bytes > n)
						break;
					put(i++, d + p);
				}
			}
		}
		std::swap(w, h); // original quirk: RLE images are decoded with width and height exchanged
	}
	// rows are always treated as stored bottom-up: the last stored row is the top (v = 0)
	out.width = w;
	out.height = h;
	out.rgba.resize((size_t)w * h * 4); // every texel written below
	// openMERC: the gamma table read once - G() is a call into another unit (a guarded static) and was made three
	// times per texel, most of a character's first spawn
	const unsigned char *gamma = G().gamma;
	unsigned opaque = 255;
	for (int y = 0; y < h; y++)
	{
		const uint8_t *src = &px[(size_t)(h - 1 - y) * w * 4];
		uint8_t *dst = &out.rgba[(size_t)y * w * 4];
		for (int x = 0; x < w; x++, src += 4, dst += 4)
		{
			dst[0] = gamma[src[0]];
			dst[1] = gamma[src[1]];
			dst[2] = gamma[src[2]];
			dst[3] = src[3];
			opaque &= src[3];
		}
	}
	out.hasAlpha = opaque != 255;
	out.nomip = name.find("_NOMIP") != std::string::npos;
	return true;
}

// ------------------------------------------------------------------ upload and binding

static void Downsample(const std::vector<uint8_t> &src, int w, int h, std::vector<uint8_t> &dst, int &nw, int &nh)
{
	nw = w > 1 ? w / 2 : 1;
	nh = h > 1 ? h / 2 : 1;
	dst.assign((size_t)nw * nh * 4, 0);
	for (int y = 0; y < nh; y++)
		for (int x = 0; x < nw; x++)
			for (int c = 0; c < 4; c++)
			{
				int x0 = (2 * x) % w, x1 = (2 * x + 1) % w, y0 = (2 * y) % h, y1 = (2 * y + 1) % h;
				int s = src[((size_t)y0 * w + x0) * 4 + c] + src[((size_t)y0 * w + x1) * 4 + c] +
					src[((size_t)y1 * w + x0) * 4 + c] + src[((size_t)y1 * w + x1) * 4 + c];
				dst[((size_t)y * nw + x) * 4 + c] = (uint8_t)((s + 2) >> 2);
			}
}

static void Upload(Texture *t)
{
	const GhoulGLTable *g = G().gl;
	if (!t->glName)
		g->GenTextures(1, &t->glName);
	g->BindTexture(gl::TEXTURE_2D, t->glName);
	int start = g_drawRole == OM_GHOUL_MENU ? 0 : G().textureDetail;
	if (start < 0)
		start = 0;
	std::vector<uint8_t> cur = t->rgba, next;
	int w = t->width, h = t->height, level = 0, glLevel = 0;
	int internal = t->hasAlpha ? (int)gl::RGBA : (int)gl::RGB;
	for (;;)
	{
		bool use = level >= start && w <= G().maxTextureSize && h <= G().maxTextureSize;
		if (use)
		{
			g->TexImage2D(gl::TEXTURE_2D, glLevel, internal, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, cur.data());
			glLevel++;
			if (t->nomip)
				break;
		}
		if (w == 1 && h == 1)
			break;
		int nw, nh;
		Downsample(cur, w, h, next, nw, nh);
		cur.swap(next);
		w = nw;
		h = nh;
		level++;
	}
	if (t->nomip)
	{
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
	}
	else
	{
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR_MIPMAP_NEAREST);
		g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
	}
	// openMERC GFX-modern (r_om_beams): a painted light cone (".../BEAM") is announced to the renderer,
	// which may draw a volumetric beam in its place; renderers that do not know the hint ignore it
	{
		// also the rotating emergency lights' cones (".../EMERGENCY.../4X16") and the police car siren cones
		std::string u = t->name;
		for (char &c : u)
			c = (char)toupper((unsigned char)c);
		auto ends = [&u](const char *s) {
			size_t n = strlen(s);
			return u.size() >= n && u.compare(u.size() - n, n, s) == 0;
		};
		if (ends("/BEAM") || ends("/REDCONE") || ends("/BLUECONE") ||
		    (ends("/4X16") && u.find("EMERGENCY") != std::string::npos))
			g->TexParameteri(gl::TEXTURE_2D, gl::OM_BEAM_HINT, 1);
		// r_om_coronas: the painted halo of a lamp ("comskin/glow1", "lamp_hang/glow_spike", ".../glow"), param 2;
		// the renderer may let its bloom make the halo instead
		else
		{
			size_t slash = u.find_last_of('/');
			if (u.compare(slash == std::string::npos ? 0 : slash + 1, 4, "GLOW") == 0)
				g->TexParameteri(gl::TEXTURE_2D, gl::OM_BEAM_HINT, 2);
			// r_om_tess: a texture of a round model (Ghoul/om_round.txt), param 3; the renderer may draw the
			// whole model curved
			else if (IsRound(u))
				g->TexParameteri(gl::TEXTURE_2D, gl::OM_BEAM_HINT, 3);
		}
		// param 4: a weapon texture. The view gun shares its model with the hands, so the metal
		// is the texture, not the whole entity. A scope lens stays glass.
		if (IsWeaponMetal(u))
			g->TexParameteri(gl::TEXTURE_2D, gl::OM_BEAM_HINT, 4);
		// A zero-valued private hint is a no-op on older renderers.
		if (ends("/GENERIC/SOFA_CHAIR/CHAIR") || ends("/GENERIC/SOFA/SOFA") || ends("/GENERIC/SOFA/SOFA3"))
			g->TexParameteri(gl::OM_BEAM_HINT + 1, gl::OM_BEAM_HINT, 0);
		else if (ends("/ENEMY/MESO/B_XSAM") || ends("/ENEMY/MESO/B_DCMALEPOL"))
			g->TexParameteri(gl::OM_BEAM_HINT + 2, gl::OM_BEAM_HINT, 0);
		// Only these two layouts have a sleeve above the hand strip.
		else if (t->width == 64 && t->height == 128 && (ends("/ENEMY/MESO/A_XSAM") || ends("/ENEMY/MESO/A_DCMALEPOL")))
			g->TexParameteri(gl::OM_BEAM_HINT + 3, gl::OM_BEAM_HINT, 0);
	}
	t->uploaded = true;
}

// openMERC (hitch hunt): upload a decoded texture now (model preparation at map load) instead of at its first draw -
// the mip chain is built on the CPU, 20-25 ms for one HD texture of a lamp seen for the first time
void PreloadTexture(Texture *t, int role)
{
	if (!t || !t->decoded || t->uploaded || !G().gl)
		return;
	int keep = g_drawRole;
	g_drawRole = role;
	Upload(t);
	g_drawRole = keep;
}

bool BindTexture(Texture *t, bool tileU, bool tileV)
{
	const GhoulGLTable *g = G().gl;
	if (!g || !t || !t->decoded)
		return false;
	if (!t->uploaded)
		Upload(t);
	else
		g->BindTexture(gl::TEXTURE_2D, t->glName);
	g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, tileU ? gl::REPEAT : gl::CLAMP);
	g->TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, tileV ? gl::REPEAT : gl::CLAMP);
	Stats &s = G().stats;
	if (t->statFrame != s.renderFrame)
	{
		t->statFrame = s.renderFrame;
		s.textures++;
		s.textureBytes += t->width * t->height * 2;
	}
	t->usedSincePurge = true;
	return true;
}

void ReleaseAllTextures()
{
	const GhoulGLTable *g = G().gl;
	for (auto &e : G().textures)
	{
		Texture *t = e.second.get();
		if (t->uploaded && g && t->glName)
			g->DeleteTextures(1, &t->glName);
		t->glName = 0;
		t->uploaded = false;
	}
	ReleaseShadowTextures(g);
	G().gl = nullptr;
}

void PurgeImages()
{
	const GhoulGLTable *g = G().gl;
	for (auto &e : G().textures)
	{
		Texture *t = e.second.get();
		if (!t->usedSincePurge)
		{
			if (t->uploaded && g && t->glName)
				g->DeleteTextures(1, &t->glName);
			t->glName = 0;
			t->uploaded = false;
			t->decoded = false;
			t->rgba.clear();
			t->rgba.shrink_to_fit();
		}
		t->usedSincePurge = false;
	}
	for (auto it = G().imageLists.begin(); it != G().imageLists.end();)
		it = it->second->refs <= 0 ? G().imageLists.erase(it) : std::next(it);
}

} // namespace ghoul
