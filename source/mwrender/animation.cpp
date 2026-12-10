#include "mwrender/animation.hpp"

#include <sys/stat.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "mwrender/objects.hpp"
#include "platform/linear.hpp"
#include "platform/console.hpp"
#include "components/debug/debuglog.hpp"
#include "platform/memstat.hpp"
#include "components/files/zfile.hpp"

// ---- 3x4 matrices: rows [r00 r01 r02 tx | r10 r11 r12 ty | r20 r21 r22 tz]

static void mul34(const float* a, const float* b, float* out)
{
	float r[12];
	for (int i = 0; i < 3; i++)
	{
		const float* ar = a + i * 4;
		for (int j = 0; j < 3; j++)
			r[i * 4 + j] = ar[0] * b[j] + ar[1] * b[4 + j] + ar[2] * b[8 + j];
		r[i * 4 + 3] = ar[0] * b[3] + ar[1] * b[7] + ar[2] * b[11] + ar[3];
	}
	memcpy(out, r, sizeof(r));
}

static inline void xform(const float* m, const float* v, float* out)
{
	out[0] = m[0] * v[0] + m[1] * v[1] + m[2] * v[2] + m[3];
	out[1] = m[4] * v[0] + m[5] * v[1] + m[6] * v[2] + m[7];
	out[2] = m[8] * v[0] + m[9] * v[1] + m[10] * v[2] + m[11];
}

// ---- loading

template <typename T> static bool rd(FILE* f, T& v) { return fread(&v, sizeof(T), 1, f) == 1; }

static bool readBatchBuffers(FILE* f, ActorMesh& m, ActorSet& set, const u8* tint)
{
	u32 vbytes = m.numVerts * 24, ibytes = m.numIndices * 2;
	m.verts = lockedLinearAlloc(vbytes);
	m.indices = (u16*)lockedLinearAlloc(ibytes);
	if (!m.verts || !m.indices)
		return false;
	fread(m.verts, vbytes, 1, f);
	fread(m.indices, ibytes, 1, f);
	// Library meshes are lit evenly: the placement's tint (x 64) brings the light where it stands
	if (tint)
		for (u32 i = 0; i < m.numVerts; i++)
		{
			u8* c = (u8*)m.verts + i * 24 + 20;
			for (int k = 0; k < 3; k++)
			{
				u32 v = c[k] * tint[k] / 64;
				c[k] = v > 255 ? 255 : v;
			}
		}
	// Out of the CPU's data cache before the GPU reads them (rigid meshes are never re-written)
	GSPGPU_FlushDataCache(m.verts, vbytes);
	GSPGPU_FlushDataCache(m.indices, ibytes);
	if (m.numIndices & 1)
		fseek(f, 2, SEEK_CUR);
	set.bytes += vbytes + ibytes;
	// (tryResize on the heap-side arrays: a fragmented heap fails the mesh cleanly, the cell waits for room)
	if (!tryResize(m.src, m.numVerts * 3))
		return false;
	for (u32 i = 0; i < m.numVerts; i++)
		memcpy(&m.src[i * 3], (u8*)m.verts + i * 24, 12);
	return true;
}

std::vector<Skeleton> g_sharedSkeletons;
static void sampleVec(const std::vector<VecKey>& keys, float t, float* v);

// The file's keys (f32 time, w, x, y, z) into RotKey's 16-bit parts
static void readRotKeys(FILE* f, std::vector<RotKey>& out, u32 count)
{
	out.resize(count);
	float k[5];
	for (u32 i = 0; i < count && fread(k, 4, 5, f) == 5; i++)
	{
		auto part = [](float v) { return (s16)lroundf(fmaxf(-1.0f, fminf(1.0f, v)) * 32767.0f); };
		out[i] = { k[0], part(k[1]), part(k[2]), part(k[3]), part(k[4]) };
	}
}

// sounds: each skeleton's sound keys follow its groups (an 'MWS2' file: actors.py write_skeletons)
static void readSkeletons(FILE* f, std::vector<Skeleton>& out, u32 count, bool sounds = false)
{
	out.resize(count);
	for (auto& sk : out)
	{
		u32 n = 0;
		rd(f, n);
		sk.bones.resize(n);
		for (auto& b : sk.bones)
		{
			fread(b.name, 32, 1, f);
			rd(f, b.parent);
			fread(b.rest, 4, 12, f);
		}
		rd(f, n);
		sk.tracks.resize(n);
		sk.trackOfBone.assign(sk.bones.size(), -1);
		for (u32 i = 0; i < n; i++)
		{
			Track& t = sk.tracks[i];
			u32 k = 0;
			rd(f, t.bone);
			rd(f, k);
			readRotKeys(f, t.rot, k);
			rd(f, k); t.trans.resize(k); fread(t.trans.data(), sizeof(VecKey), k, f);
			rd(f, k); t.scale.resize(k); fread(t.scale.data(), sizeof(ScaleKey), k, f);
			if (t.bone >= 0 && t.bone < (int)sk.bones.size())
				sk.trackOfBone[t.bone] = i;
		}
		rd(f, n);
		sk.groups.resize(n);
		fread(sk.groups.data(), sizeof(AnimGroup), n, f);
		if (sounds)
		{
			rd(f, n);
			sk.sounds.resize(n);
			for (auto& k : sk.sounds)
			{
				rd(f, k.time);
				fread(k.id, 32, 1, f);
				k.id[31] = 0;
				if (k.id[0] != '!')
					sk.plainSounds = true;
			}
		}
		sk.numIdle = 0;
		while (sk.numIdle < (int)sk.groups.size() && strncmp(sk.groups[sk.numIdle].name, "Idle", 4) == 0)
			sk.numIdle++;
		sk.accumBone = -1;
		for (size_t i = 0; i < sk.bones.size() && sk.accumBone < 0; i++)
			if (strcasecmp(sk.bones[i].name, "bip01") == 0 || strcasecmp(sk.bones[i].name, "root bone") == 0)
				sk.accumBone = i;
		sk.headBone = -1;
		for (size_t i = 0; i < sk.bones.size(); i++)
			if (strcasecmp(sk.bones[i].name, "bip01 head") == 0)
				sk.headBone = i;
		// How far each group's root walks a second (its loop): walk / run cycles are played at the
		// actor's own speed, so feet don't slide. Only the movement groups (walk, run, sneak, swim: OpenMW's movement
		// states carry the speed multiplier): an idle or a one-shot whose root drifts a little was slowed to half pace
		// with the actor standing, and Sinnammu Mirpal, there to be escorted, never set out
		sk.groupSpeed.assign(sk.groups.size(), 0.0f);
		int at = sk.accumBone >= 0 ? sk.trackOfBone[sk.accumBone] : -1;
		if (at >= 0 && !sk.tracks[at].trans.empty())
			for (size_t g = 0; g < sk.groups.size(); g++)
			{
				const AnimGroup& ag = sk.groups[g];
				if (strncasecmp(ag.name, "walk", 4) != 0 && strncasecmp(ag.name, "run", 3) != 0
					&& strncasecmp(ag.name, "sneak", 5) != 0 && strncasecmp(ag.name, "swim", 4) != 0)
					continue;
				float t0 = ag.loopStart < ag.loopStop ? ag.loopStart : ag.start, t1 = ag.loopStart < ag.loopStop ? ag.loopStop : ag.stop;
				if (t1 - t0 < 0.1f)
					continue;
				float a[3], b[3];
				sampleVec(sk.tracks[at].trans, t0, a);
				sampleVec(sk.tracks[at].trans, t1, b);
				sk.groupSpeed[g] = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1])) / (t1 - t0);
			}
	}
}

bool skeletonsLoadInto(const char* path, std::vector<Skeleton>& out)
{
	FILE* f = zopen(path);
	if (!f)
		return false;
	char magic[4];
	u32 count = 0;
	fread(magic, 4, 1, f);
	rd(f, count);
	if (memcmp(magic, "MWS1", 4) == 0 || memcmp(magic, "MWS2", 4) == 0)
		readSkeletons(f, out, count, magic[3] == '2');
	zclose(f);
	return !out.empty();
}

static std::string s_skelDir;
static std::vector<bool> s_skelLoaded;
static LightLock s_skelLock;

void skeletonEnsure(int i)
{
	if (s_skelDir.empty() || i < 0 || i >= (int)s_skelLoaded.size())
		return;
	CellScopeOff heap;             // (shared by every cell: outlives the one reading it)
	LightLock_Lock(&s_skelLock);
	if (!s_skelLoaded[i])
	{
		std::vector<Skeleton> one;
		char path[256];
		snprintf(path, sizeof(path), "%s/skel_%d.skl", s_skelDir.c_str(), i);
		if (skeletonsLoadInto(path, one))
			g_sharedSkeletons[i] = std::move(one[0]);
		else
			logf("actors: cannot read %s", path);
		s_skelLoaded[i] = true;
	}
	LightLock_Unlock(&s_skelLock);
}

int skeletonsTrim(const std::vector<int>& keep)
{
	if (s_skelDir.empty())
		return 0;
	LightLock_Lock(&s_skelLock);
	size_t freed = 0;
	for (size_t i = 0; i < s_skelLoaded.size(); i++)
	{
		if (!s_skelLoaded[i] || std::find(keep.begin(), keep.end(), (int)i) != keep.end())
			continue;
		Skeleton& sk = g_sharedSkeletons[i];
		freed += sk.bones.size() * sizeof(SkelBone) + sk.groups.size() * sizeof(AnimGroup);
		for (auto& t : sk.tracks)
			freed += t.rot.size() * sizeof(RotKey) + t.trans.size() * sizeof(VecKey) + t.scale.size() * sizeof(ScaleKey);
		sk = Skeleton();
		s_skelLoaded[i] = false;
	}
	LightLock_Unlock(&s_skelLock);
	return (int)(freed / 1024);
}

bool skeletonsLoad(const char* path)
{
	// One file per skeleton next to it: only count them now, read each when first needed
	std::string dir = path;
	dir = dir.substr(0, dir.rfind('/'));
	struct stat st;
	int files = 0;
	char one[256];
	while (snprintf(one, sizeof(one), "%s/skel_%d.skl", dir.c_str(), files), stat(one, &st) == 0)
		files++;
	if (files > 0)
	{
		LightLock_Init(&s_skelLock);
		s_skelDir = dir;
		g_sharedSkeletons.assign(files, Skeleton());
		s_skelLoaded.assign(files, false);
		logf("actors: %d shared skeletons (read as needed)", files);
		return true;
	}
	FILE* f = zopen(path);
	if (!f)
		return false;
	char magic[4];
	u32 count = 0;
	fread(magic, 4, 1, f);
	rd(f, count);
	if (memcmp(magic, "MWS1", 4) == 0 || memcmp(magic, "MWS2", 4) == 0)
		readSkeletons(f, g_sharedSkeletons, count, magic[3] == '2');
	zclose(f);
	logf("actors: %d shared skeletons", (int)g_sharedSkeletons.size());
	return !g_sharedSkeletons.empty();
}

bool g_gpuSkinning = true;

// A skinned mesh made ready for the GPU: positions and texture coordinates packed into shorts (scaled by the mesh's
// largest), the four palette entries and weights beside them, in place of the vertex buffer the CPU rewrote each
// re-skin (same 24 bytes a vertex). Weights are bytes summing to 255. False (left to the CPU) if no memory
static bool gpuSkinMesh(ActorMesh& m, const std::vector<u8>& inf)
{
	struct __attribute__((packed)) PackedSkinVertex { s16 x, y, z, w; s16 u, v; u8 c[4]; u8 idx[4]; u8 wt[4]; };
	static_assert(sizeof(PackedSkinVertex) == 24, "skin vertex layout");
	const u8* in = (const u8*)m.verts;
	float maxP = 1e-3f, maxUV = 1e-3f;
	for (u32 v = 0; v < m.numVerts; v++)
	{
		float p[5];
		memcpy(p, in + v * 24, 20);
		for (int k = 0; k < 3; k++)
			maxP = fmaxf(maxP, fabsf(p[k]));
		maxUV = fmaxf(maxUV, fmaxf(fabsf(p[3]), fabsf(p[4])));
	}
	PackedSkinVertex* out = (PackedSkinVertex*)lockedLinearAlloc(m.numVerts * sizeof(PackedSkinVertex));
	if (!out)
		return false;
	m.posQ = maxP / 32767.0f;
	m.uvQ = maxUV / 32767.0f;
	for (u32 v = 0; v < m.numVerts; v++)
	{
		float p[5];
		memcpy(p, in + v * 24, 20);
		PackedSkinVertex& o = out[v];
		o.x = (s16)lroundf(p[0] / m.posQ);
		o.y = (s16)lroundf(p[1] / m.posQ);
		o.z = (s16)lroundf(p[2] / m.posQ);
		o.w = 0;
		o.u = (s16)lroundf(p[3] / m.uvQ);
		o.v = (s16)lroundf(p[4] / m.uvQ);
		memcpy(o.c, in + v * 24 + 20, 4);
		int sum = 0, best = 0;
		for (int k = 0; k < 4; k++)
		{
			o.wt[k] = inf[v * 8 + 4 + k];
			o.idx[k] = o.wt[k] && inf[v * 8 + k] < m.palBone.size() ? inf[v * 8 + k] : 0;
			if (o.idx[k] == 0 && inf[v * 8 + k] >= m.palBone.size())
				o.wt[k] = 0;
			sum += o.wt[k];
			if (o.wt[k] > o.wt[best])
				best = k;
		}
		// (whole: a rounding short of 255 shrank the vertex toward the actor's root)
		if (sum > 0)
			o.wt[best] = (u8)(o.wt[best] + 255 - sum);
		else
			o.wt[0] = 255;
	}
	GSPGPU_FlushDataCache(out, m.numVerts * sizeof(PackedSkinVertex));
	lockedLinearFree(m.verts);
	m.verts = out;
	m.gpuSkin = true;
	std::vector<float>().swap(m.src);
	std::vector<u8>().swap(m.infIndex);
	std::vector<u8>().swap(m.infWeight);
	std::vector<u8>().swap(m.infCount);
	return true;
}

void actorSkinPalette(const Actor& a, const ActorMesh& m, float* out)
{
	const std::vector<float>& pose = a.skinPose.size() == a.pose.size() ? a.skinPose : a.pose;
	for (size_t p = 0; p < m.palBone.size(); p++)
		mul34(&pose[m.palBone[p] * 12], &m.palMat[p * 12], out + p * 12);
}

// One mesh after its texture: render state, buffers, skinning, morphs
static bool readMesh(FILE* f, ActorMesh& m, ActorSet& set, const u8* tint)
{
		u8 more = 0;           // 1 morphs, 2 visibility keys follow; 4 a torch, 8 a shield; 16 a glow follows; 32 fade keys
		                       // follow; 64 blended and writing depth (actors.py write_mesh)
		rd(f, m.flags); rd(f, m.alphaRef); rd(f, m.kind); rd(f, more);
		m.hasMorph = more & 1;
		m.zwrite = (more & 64) != 0;
		m.hand = (more & 4) ? 1 : (more & 8) ? 2 : 0;
		rd(f, m.bone);
		rd(f, m.numVerts);
		rd(f, m.numIndices);
		if (!readBatchBuffers(f, m, set, tint))
		{
			logf("actors: out of linear memory");
			return false;
		}
		if (m.kind == ACTOR_SKINNED)
		{
			u32 pal = 0;
			rd(f, pal);
			m.palBone.resize(pal);
			m.palMat.resize(pal * 12);
			for (u32 p = 0; p < pal; p++)
			{
				rd(f, m.palBone[p]);
				fread(&m.palMat[p * 12], 4, 12, f);
			}
			std::vector<u8> inf;
			// (fresh vectors: resize zero-fills, as the assigns did)
			if (!tryResize(inf, m.numVerts * 8) || !tryResize(m.infIndex, m.numVerts * 4)
				|| !tryResize(m.infWeight, m.numVerts * 4) || !tryResize(m.infCount, m.numVerts))
				return false;
			fread(inf.data(), 1, inf.size(), f);
			for (u32 v = 0; v < m.numVerts; v++)
			{
				int n = 0;
				for (int k = 0; k < 4; k++)
					if (inf[v * 8 + 4 + k])
					{
						m.infIndex[v * 4 + n] = inf[v * 8 + k];
						m.infWeight[v * 4 + n] = inf[v * 8 + 4 + k];
						n++;
					}
				m.infCount[v] = n;
			}
			// (a skinned head that also morphs stays on the CPU: the morph rewrites its vertices)
			if (g_gpuSkinning && !m.hasMorph && pal <= (u32)kSkinBones && gpuSkinMesh(m, inf))
				set.skinnedGpu++;
			else
				set.skinnedCpu++;
		}
		// A rigid mesh that doesn't morph is never rewritten: its source positions aren't needed
		if (m.kind != ACTOR_SKINNED && !m.hasMorph)
			std::vector<float>().swap(m.src);
		if (m.hasMorph)
		{
			fread(m.talk, 4, 2, f);
			fread(m.blink, 4, 2, f);
			u32 nm = 0;
			rd(f, nm);
			m.morphs.resize(nm);
			for (auto& mt : m.morphs)
			{
				u32 nk = 0;
				rd(f, nk);
				if (!tryResize(mt.keys, nk * 2) || !tryResize(mt.delta, m.numVerts * 3))
					return false;
				fread(mt.keys.data(), 4, nk * 2, f);
				fread(mt.delta.data(), 4, mt.delta.size(), f);
			}
		}
		if (more & 2)
		{
			u32 nv = 0;
			rd(f, nv);
			if (!tryResize(m.vis, nv * 2))
				return false;
			fread(m.vis.data(), 4, nv * 2, f);
		}
		if (more & 32)
		{
			u32 nf = 0;
			rd(f, nf);
			if (!tryResize(m.fade, nf * 2))
				return false;
			fread(m.fade.data(), 4, nf * 2, f);
		}
		if (more & 16)
			rd(f, m.glow);           // enchanted: shimmers in this colour
	return true;
}

std::string actorRandomGroup(const ActorSet& set, const Actor& a, const char* prefix)
{
	const Skeleton& sk = actorSkeleton(set, a.skeleton);
	int n = 0;
	while (actorFindGroup(sk, (std::string(prefix) + std::to_string(n + 1)).c_str()) >= 0)
		n++;
	return n ? std::string(prefix) + std::to_string(rand() % n + 1) : std::string();
}

// Its NiVisController's say at the actor's animation time (a Bonelord's robe goes as it dies): the last key at or
// before it, the first one before them all
bool actorMeshShown(const Actor& a, const ActorMesh& m)
{
	// (the torch while it's held out, the shield while it isn't)
	if ((m.hand == 1 && !a.torchOut) || (m.hand == 2 && (a.torchOut || a.bothHands)))
		return false;
	// (faded out altogether: Azura's ghost before she shows, the Heart's flash before it dies)
	if (!m.fade.empty() && actorMeshFade(a, m) < 0.004f)
		return false;
	if (m.vis.empty())
		return true;
	float on = m.vis[1];
	for (size_t k = 0; k + 1 < m.vis.size() && m.vis[k] <= a.time; k += 2)
		on = m.vis[k + 1];
	return on > 0.5f;
}

// Its material's NiAlphaController at the actor's animation time: linear between its keys, held before the first and
// after the last (the controller's clamp)
float actorMeshFade(const Actor& a, const ActorMesh& m)
{
	if (m.fade.size() < 2)
		return 1.0f;
	if (a.time <= m.fade[0])
		return m.fade[1];
	for (size_t k = 2; k + 1 < m.fade.size(); k += 2)
		if (a.time < m.fade[k])
		{
			float t0 = m.fade[k - 2], t1 = m.fade[k];
			float f = t1 > t0 ? (a.time - t0) / (t1 - t0) : 1.0f;
			return m.fade[k - 1] + (m.fade[k + 1] - m.fade[k - 1]) * f;
		}
	return m.fade[m.fade.size() - 1];
}

// 'MWL1' library file: an NPC / creature record's meshes, textures by name (looked up in the cell's list)
// A torch's spray quad, known by its picture: fire and flames flicker, smoke, steam and sparks climb (BATCH_RISE)
bool sprayRises(const std::string& texName)
{
	std::string low = texName;
	for (char& c : low)
		c = (char)tolower((unsigned char)c);
	bool fire = (low.find("fire") != std::string::npos || low.find("flame") != std::string::npos) && low.find("ash") == std::string::npos;
	return fire || low.find("smoke") != std::string::npos || low.find("steam") != std::string::npos || low.find("spark") != std::string::npos;
}

static bool readLibrary(ActorSet& set, Actor& a, const std::string& path, const std::vector<std::string>& texNames,
	const u8* tint, Cell* addTo = nullptr, TextureCache* cache = nullptr, const char* dataDir = nullptr)
{
	FILE* f = zopen(path.c_str());
	if (!f)
	{
		logf("actors: no %s", path.c_str());
		return true;              // drawn without meshes, but the cell still loads
	}
	char magic[4];
	u32 version = 0, count = 0;
	fread(magic, 4, 1, f);
	rd(f, version);
	rd(f, count);
	if (memcmp(magic, "MWL1", 4) != 0)
	{
		zclose(f);
		return true;
	}
	a.meshes.resize(count);
	for (auto& m : a.meshes)
	{
		u16 len = 0;
		rd(f, len);
		std::string name(len, '\0');
		fread(&name[0], 1, len, f);
		m.tex = -1;
		for (size_t k = 0; k < texNames.size() && !name.empty(); k++)
			if (texNames[k] == name)
				m.tex = k;
		// Placed while playing: a texture the cell doesn't have yet joins its list
		if (m.tex < 0 && !name.empty() && addTo && cache)
		{
			m.tex = addTo->textureNames.size();
			addTo->textureNames.push_back(name);
			addTo->textures.push_back(cache->acquire(dataDir, name));
		}
		if (!readMesh(f, m, set, tint))
		{
			zclose(f);
			return false;
		}
		// A carried torch's fire flickers and its smoke climbs as the world's do (BATCH_RISE, shaders/cell.v.pica's offset): the
		// quads meshes.py makes of its sprays, known by their picture as it knows them (the flag's bit is the weapon's here)
		if (m.hand == 1 && !name.empty())
			m.rise = sprayRises(name);
	}
	zclose(f);
	return true;
}

int actorsAddFromLibrary(ActorSet& set, Cell& cell, TextureCache& cache, const char* dataDir, const std::string& lib,
	int ref, int skeleton, const float place[12], const u8* tint)
{
	CellScope scope;               // (its meshes go with the cell: the cells' arena, platform/cellarena.hpp)
	if (set.skeletons.empty())
		skeletonEnsure(skeleton);
	set.actors.emplace_back();
	Actor& a = set.actors.back();
	a.ref = ref;
	a.skeleton = skeleton;
	memcpy(a.place, place, sizeof(a.place));
	memset(a.idle, 0, sizeof(a.idle));
	u8 light[4] = { 64, 64, 64, 0 };     // (none given: the library's even light)
	if (tint && (tint[0] || tint[1] || tint[2]))
	{
		// (lit as a placement there is, no lamps of its own: Actor::lampNow brings those near where it stands)
		memcpy(light, tint, 3);
		memcpy(a.tint, tint, 3);
		memset(a.lamp, 0, sizeof(a.lamp));
		a.lampSplit = true;
	}
	if (!readLibrary(set, a, std::string(dataDir) + "/" + lib, cell.textureNames, light, &cell, &cache, dataDir)
		|| a.meshes.empty())
	{
		// a read that broke off midway (memory short): the meshes it did load give their buffers back
		for (auto& m : a.meshes)
		{
			lockedLinearFree(m.verts);
			lockedLinearFree(m.indices);
		}
		set.actors.pop_back();
		return -1;
	}
	const Skeleton& sk = actorSkeleton(set, a.skeleton);
	a.pose.assign(sk.bones.size() * 12, 0.0f);
	for (auto& m : a.meshes)
		a.skinned |= m.kind == ACTOR_SKINNED;
	a.time = sk.groups.empty() ? 0.0f : sk.groups[0].start;
	a.blinkTimer = 1.0f;
	return set.actors.size() - 1;
}

bool actorsLoad(ActorSet& set, const char* path, const char* dataDir, const std::vector<std::string>& texNames)
{
	FILE* f = zopen(path);
	if (!f)
	{
		logf("actors: no %s", path);
		return false;
	}
	char magic[4];
	u32 version = 0, numSkeletons = 0;
	fread(magic, 4, 1, f);
	rd(f, version);
	rd(f, numSkeletons);
	if (memcmp(magic, "MWA1", 4) != 0)
	{
		zclose(f);
		return false;
	}
	readSkeletons(f, set.skeletons, numSkeletons);

	u32 numActors = 0;
	rd(f, numActors);
	set.actors.resize(numActors);
	for (auto& a : set.actors)
	{
		// (a cancelled stream, World::freeAll: the cell is thrown away, its people not read)
		if (g_streamCancel && threadGetCurrent())
		{
			zclose(f);
			return false;
		}
		rd(f, a.ref);
		rd(f, a.skeleton);
		if (set.skeletons.empty())
			skeletonEnsure(a.skeleton);
		fread(a.place, 4, 12, f);
		fread(a.idle, 1, 8, f);
		if (version >= 3)
		{
			// The meshes are in the record's library file, shared by every placement
			u8 tint[4];
			fread(tint, 1, 4, f);
			if (version >= 4)
			{
				u8 lamp[4];
				fread(lamp, 1, 4, f);
				memcpy(a.lamp, lamp, 3);
				a.lampSplit = true;
			}
			u16 len = 0;
			rd(f, len);
			std::string lib(len, '\0');
			fread(&lib[0], 1, len, f);
			memcpy(a.tint, tint, 3);
			if (!readLibrary(set, a, std::string(dataDir) + "/" + lib, texNames, tint))
			{
				zclose(f);
				return false;
			}
		}
		else
		{
			u32 numMeshes = 0;
			rd(f, numMeshes);
			a.meshes.resize(numMeshes);
			for (auto& m : a.meshes)
			{
				rd(f, m.tex);
				if (!readMesh(f, m, set, nullptr))
				{
					zclose(f);
					return false;
				}
			}
		}
		const Skeleton& sk = actorSkeleton(set, a.skeleton);
		a.pose.assign(sk.bones.size() * 12, 0.0f);
		for (auto& m : a.meshes)
			a.skinned |= m.kind == ACTOR_SKINNED;
		// Desynchronize idles so actors don't breathe in unison
		a.time = sk.groups.empty() ? 0.0f : sk.groups[0].start + (rand() % 1000) / 1000.0f * (sk.groups[0].stop - sk.groups[0].start);
		a.blinkTimer = 1.0f + (rand() % 3000) / 1000.0f;
	}
	// The cell's daylight (or room light) without lamps, as a placement there is lit: for people placed while playing
	if (version >= 5)
	{
		u8 light[4] = { 0, 0, 0, 0 };
		if (fread(light, 1, 4, f) == 4)
			memcpy(set.cellLight, light, 3);
	}
	zclose(f);
	logf("actors: %d actors, %d skeletons, %lu KB, skinned meshes %lu on the GPU, %lu on the CPU", (int)set.actors.size(),
		(int)set.skeletons.size(), set.bytes / 1024, set.skinnedGpu, set.skinnedCpu);
	return true;
}

void actorsFree(ActorSet& set)
{
	for (auto& a : set.actors)
		for (auto& m : a.meshes)
		{
			lockedLinearFree(m.verts);
			lockedLinearFree(m.indices);
		}
	set = ActorSet();
}

// ---- animation

int actorFindGroup(const Skeleton& sk, const char* name)
{
	for (size_t i = 0; i < sk.groups.size(); i++)
		if (strncmp(sk.groups[i].name, name, sizeof(sk.groups[i].name)) == 0)
			return i;
	return -1;
}

bool actorPlay(ActorSet& set, Actor& a, const char* group, AnimMode mode)
{
	if (a.frozen || a.scripted)
		return true;

	// Swimming: the water's versions of walking every way, standing, being hit and dying (when the skeleton has them;
	// a death while down or out: SwimDeathKnockDown / SwimDeathKnockOut, as OpenMW's hitStateToDeathState, else
	// SwimDeath). Moving back or sideways in the water played the land groups
	if (a.swimming)
	{
		static const char* kSwim[][3] = { { "WalkForward", "SwimWalkForward" }, { "RunForward", "SwimRunForward" },
			{ "WalkBack", "SwimWalkBack" }, { "WalkLeft", "SwimWalkLeft" }, { "WalkRight", "SwimWalkRight" },
			{ "RunBack", "SwimRunBack" }, { "RunLeft", "SwimRunLeft" }, { "RunRight", "SwimRunRight" },
			{ "Idle", "IdleSwim" }, { "Hit1", "SwimHit1" }, { "Hit2", "SwimHit2" }, { "Hit3", "SwimHit3" },
			{ "Hit4", "SwimHit4" }, { "Hit5", "SwimHit5" }, { "Death1", "SwimDeath" }, { "Death2", "SwimDeath" },
			{ "Death3", "SwimDeath" }, { "Death4", "SwimDeath" }, { "Death5", "SwimDeath" },
			{ "DeathKnockDown", "SwimDeathKnockDown", "SwimDeath" }, { "DeathKnockOut", "SwimDeathKnockOut", "SwimDeath" },
			{ "KnockDown", "SwimKnockDown" }, { "KnockOut", "SwimKnockOut" },
			{ "TurnLeft", "SwimTurnLeft" }, { "TurnRight", "SwimTurnRight" } };
		for (auto& s : kSwim)
			if (strcasecmp(group, s[0]) == 0)
			{
				for (int k = 1; k < 3 && s[k]; k++)
					if (actorFindGroup(actorSkeleton(set, a.skeleton), s[k]) >= 0)
					{
						group = s[k];
						break;
					}
				break;
			}
	}
	int g = actorFindGroup(actorSkeleton(set, a.skeleton), group);
	if (g < 0)
		return false;
	if (g == a.group && a.mode == mode && mode != ANIM_ONCE)
		return true;                   // already playing
	// A movement cycle (walking, running, sneaking, swimming) left off is taken up where it stopped when the same group
	// plays next (OpenMW's refreshMovementAnims: "start it from the point it ended"). A fighter's short side steps and a
	// chase taken up again started the cycle over each time, its first quick steps over and over: a shuffle
	const Skeleton& sk = actorSkeleton(set, a.skeleton);
	auto moving = [&](int k) {
		const char* n = sk.groups[k].name;
		return strncasecmp(n, "Walk", 4) == 0 || strncasecmp(n, "Run", 3) == 0 || strncasecmp(n, "Sneak", 5) == 0
			|| strncasecmp(n, "SwimWalk", 8) == 0 || strncasecmp(n, "SwimRun", 7) == 0;
	};
	if (a.mode == ANIM_LOOP && a.group >= 0 && a.group < (int)sk.groups.size() && moving(a.group))
	{
		a.lastMove = a.group;
		a.lastMoveTime = a.time;
	}
	a.group = g;
	a.mode = mode;
	a.loopsLeft = -1;
	a.groupStarts++;
	a.legGroup = -1;                    // (a new group takes the whole body again)
	a.time = mode == ANIM_LOOP && g == a.lastMove && a.lastMoveTime >= sk.groups[g].start && a.lastMoveTime < sk.groups[g].stop
		? a.lastMoveTime : sk.groups[g].start;
	// Both hands busy: fists, a spell, a two-handed weapon, a bow or crossbow (their groups: AttackHH, IdleSpell,
	// CastTarget, RunForward2c, AttackBow ...); the shield is put away then (OpenMW's updateCarriedLeftVisible: the
	// hand-to-hand and spell weapon types count as two-handed)
	char name[sizeof(actorSkeleton(set, a.skeleton).groups[g].name) + 1] = {};
	memcpy(name, actorSkeleton(set, a.skeleton).groups[g].name, sizeof(name) - 1);
	size_t n = strlen(name);
	auto ends = [&](const char* t) { size_t k = strlen(t); return n >= k && strcasecmp(name + n - k, t) == 0; };
	a.bothHands = ends("HH") || ends("2c") || ends("2w") || ends("Bow") || ends("Spell") || strncasecmp(name, "Cast", 4) == 0
		|| strncasecmp(name, "Spell", 5) == 0;
	return true;
}

void actorSetPlacement(Actor& a, float x, float y, float z, float yaw)
{
	float sxy = sqrtf(a.place[0] * a.place[0] + a.place[4] * a.place[4] + a.place[8] * a.place[8]);
	float sz = sqrtf(a.place[2] * a.place[2] + a.place[6] * a.place[6] + a.place[10] * a.place[10]);
	float c = cosf(yaw), s = sinf(yaw);
	float m[12] = { c * sxy, s * sxy, 0, x,
	                -s * sxy, c * sxy, 0, y,
	                0, 0, sz, z };
	memcpy(a.place, m, sizeof(m));
}

template <typename K>
static size_t keyBefore(const std::vector<K>& keys, float t)
{
	// last key with time <= t (keys sorted by time)
	size_t lo = 0, hi = keys.size();
	while (hi - lo > 1)
	{
		size_t mid = (lo + hi) / 2;
		if (keys[mid].t <= t) lo = mid; else hi = mid;
	}
	return lo;
}

static void sampleRot(const std::vector<RotKey>& keys, float t, float* q)
{
	const float kPart = 1.0f / 32767.0f;
	size_t i = keyBefore(keys, t);
	const RotKey& ka = keys[i];
	float a[4] = { ka.w * kPart, ka.x * kPart, ka.y * kPart, ka.z * kPart };
	if (i + 1 >= keys.size() || t <= ka.t)
	{
		memcpy(q, a, sizeof(a));
		return;
	}
	const RotKey& kb = keys[i + 1];
	float b[4] = { kb.w * kPart, kb.x * kPart, kb.y * kPart, kb.z * kPart };
	float f = (t - ka.t) / fmaxf(kb.t - ka.t, 1e-6f);
	float s = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]) < 0.0f ? -1.0f : 1.0f;
	for (int k = 0; k < 4; k++)
		q[k] = a[k] + (s * b[k] - a[k]) * f;
	float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	for (int k = 0; k < 4; k++)
		q[k] /= len;
}

static void sampleVec(const std::vector<VecKey>& keys, float t, float* v)
{
	size_t i = keyBefore(keys, t);
	const VecKey& a = keys[i];
	if (i + 1 >= keys.size() || t <= a.t)
	{
		v[0] = a.x; v[1] = a.y; v[2] = a.z;
		return;
	}
	const VecKey& b = keys[i + 1];
	float f = (t - a.t) / fmaxf(b.t - a.t, 1e-6f);
	v[0] = a.x + (b.x - a.x) * f;
	v[1] = a.y + (b.y - a.y) * f;
	v[2] = a.z + (b.z - a.z) * f;
}

static float sampleScale(const std::vector<ScaleKey>& keys, float t)
{
	size_t i = keyBefore(keys, t);
	if (i + 1 >= keys.size() || t <= keys[i].t)
		return keys[i].s;
	float f = (t - keys[i].t) / fmaxf(keys[i + 1].t - keys[i].t, 1e-6f);
	return keys[i].s + (keys[i + 1].s - keys[i].s) * f;
}

static float sampleWeight(const std::vector<float>& keys, float t)
{
	size_t n = keys.size() / 2;
	if (n == 0)
		return 0.0f;
	if (t <= keys[0])
		return keys[1];
	for (size_t i = 0; i + 1 < n; i++)
		if (t <= keys[(i + 1) * 2])
		{
			float t0 = keys[i * 2], t1 = keys[(i + 1) * 2];
			float f = (t - t0) / fmaxf(t1 - t0, 1e-6f);
			return keys[i * 2 + 1] + (keys[(i + 1) * 2 + 1] - keys[i * 2 + 1]) * f;
		}
	return keys[(n - 1) * 2 + 1];
}

// The idles' and blinks' own dice, apart from the game's rand(): how often an actor is posed follows the console and
// its distance, and the game's rolls (awareness, combat, a test's SEED) must not move with that
static u32 s_animDice = 1;
static int animRand()
{
	s_animDice = s_animDice * 1103515245u + 12345u;
	return (s_animDice >> 16) & 0x7fff;
}

// Next idle as Morrowind's wander AI picks it: most of the time the plain Idle; otherwise each
// Idle2..9 rolls against its chance and the highest successful roll wins.
static int pickIdle(const Skeleton& sk, const Actor& a)
{
	if ((animRand() % 1000) / 1000.0f > 0.75f)      // fIdleChanceMultiplier
		return 0;
	int best = 0;
	float bestRoll = 0.0f;
	for (int i = 0; i < 8; i++)
	{
		float roll = (animRand() % 1000) / 10.0f;
		if (roll <= a.idle[i] && roll > bestRoll && i + 1 < sk.numIdle)
		{
			best = i + 1;
			bestRoll = roll;
		}
	}
	return best;
}

// A group still playing (OpenMW's Animation::isPlaying): short of its Stop, or going round with loops left and no
// script's group waiting
bool actorGroupPlaying(const Skeleton& sk, const Actor& a)
{
	if (a.group < 0 || a.group >= (int)sk.groups.size())
		return false;
	return (a.mode == ANIM_LOOP && a.loopsLeft != 0 && a.queued < 0) || a.time < sk.groups[a.group].stop;
}

// The script's group that waited for the one before to end starts (OpenMW's updateAnimQueue: the next in the queue);
// PlayGroup Idle's ends the scripted animations
static void startQueued(ActorSet& set, Actor& a)
{
	const Skeleton& sk = actorSkeleton(set, a.skeleton);
	int q = a.queued;
	a.queued = -1;
	a.scripted = false;
	if (a.queuedMode == ANIM_IDLE || q < 0 || q >= (int)sk.groups.size())
	{
		actorPlay(set, a, "Idle", ANIM_IDLE);
		return;
	}
	char name[sizeof(sk.groups[q].name) + 1] = {};
	memcpy(name, sk.groups[q].name, sizeof(name) - 1);
	if (q == a.group)
		a.mode = ANIM_ONCE;                // (the same group again: from its start)
	a.scripted = actorPlay(set, a, name, a.queuedMode);
	if (a.scripted && a.queuedMode == ANIM_LOOP && a.queuedLoops >= 0)
		a.loopsLeft = a.queuedLoops;
}

void actorAnimate(ActorSet& set, Actor& a, float dt)
{
	if (a.frozen)
		dt = 0.0f;
	const Skeleton& sk = actorSkeleton(set, a.skeleton);
	if (!sk.groups.empty())
	{
		// a walk / run cycle keeps pace with the actor (its root's speed at the actor's scale), as OpenMW's speed
		// multiplier: any cycle whose root moves at all (over 1 a second, OpenMW's test). Over 20 only, the Kwama
		// Forager's slow crawl (14 a second, the actor 20) played at its own pace: its wriggle lagged OpenMW's
		float gs = a.group < (int)sk.groupSpeed.size() ? sk.groupSpeed[a.group] : 0.0f;
		float x = a.place[3], y = a.place[7];
		if (gs > 1.0f && dt > 0.0f && a.lastXY[0] < 1e8f)
		{
			float moved = sqrtf((x - a.lastXY[0]) * (x - a.lastXY[0]) + (y - a.lastXY[1]) * (y - a.lastXY[1])) / dt;
			float scale = sqrtf(a.place[0] * a.place[0] + a.place[4] * a.place[4] + a.place[8] * a.place[8]);
			float want = fmaxf(0.5f, fminf(1.8f, moved / (gs * scale)));
			a.rate += (want - a.rate) * fminf(1.0f, dt * 6.0f);
		}
		else
			a.rate = 1.0f;
		a.moveSpeed = dt > 0.0f && a.lastXY[0] < 1e8f ? sqrtf((x - a.lastXY[0]) * (x - a.lastXY[0]) + (y - a.lastXY[1]) * (y - a.lastXY[1])) / dt : 0.0f;
		a.lastXY[0] = x;
		a.lastXY[1] = y;
		a.time += dt * a.rate;
		const AnimGroup& g = sk.groups[a.group];
		// A looping group with its own Loop Stop before Stop goes round from there back to Loop Start while loops are
		// left, then plays on to Stop (OpenMW's AnimState); equal loop keys hold that frame (the jump in the air). A
		// script's group waiting for it stops it going round (OpenMW's updateAnimQueue: setLoopingEnabled), and starts
		// at its Stop
		if (a.mode == ANIM_LOOP && a.loopsLeft != 0 && a.queued < 0 && g.loopStop < g.stop && g.loopStart <= g.loopStop
			&& a.time >= g.loopStop)
		{
			if (a.loopsLeft > 0)
				a.loopsLeft--;
			a.time = g.loopStart;
		}
		else if (a.time >= g.stop)
		{
			if (a.queued >= 0)
				startQueued(set, a);
			else if (a.mode == ANIM_LOOP && a.loopsLeft != 0)
			{
				if (a.loopsLeft > 0)
					a.loopsLeft--;
				a.time = g.loopStart < g.stop ? g.loopStart : g.start;
			}
			else if (a.mode == ANIM_HOLD)
				a.time = g.stop;
			else if (sk.numIdle > 0)
			{
				a.scripted = false;          // (a LoopGroup's loops run out)
				a.mode = ANIM_IDLE;
				a.group = pickIdle(sk, a);
				a.time = sk.groups[a.group].start;
			}
			else
				a.time = g.start;
		}
	}
	// Blinks (OpenMW's HeadAnimationTime): the head's Blink keys played through, every 2 to 7 seconds (2 + a roll of 0..5),
	// none while talking
	if (a.talkLevel <= 0.01f)
	{
		a.blinkTimer -= dt;
		if (a.blinkTimer <= 0.0f && a.blinkTime < 0.0f)
			a.blinkTime = 0.0f;
	}
	if (a.blinkTime >= 0.0f)
	{
		a.blinkTime += dt;
		float len = 0.0f;
		for (const ActorMesh& m : a.meshes)
			if (m.hasMorph)
				len = fmaxf(len, m.blink[1] - m.blink[0]);
		if (a.blinkTime > len)
		{
			a.blinkTime = -1.0f;
			a.blinkTimer = 2.0f + (float)(animRand() % 6);
		}
	}

	// A torch held out: the left arm plays the Torch group over and over on its own time (OpenMW's character.cpp:
	// playBlendedAnimation "torch", Priority_Torch, the left arm only: above weapons, blocks and knockdowns, below deaths)
	if (sk.torchGroup == -2)
	{
		sk.torchGroup = -1;
		for (size_t g = 0; g < sk.groups.size(); g++)
			if (strncasecmp(sk.groups[g].name, "Torch", sizeof(sk.groups[g].name)) == 0)
				sk.torchGroup = (int)g;
		sk.leftArm.assign(sk.bones.size(), 0);
		sk.upper.assign(sk.bones.size(), 0);
		for (size_t i = 0; i < sk.bones.size(); i++)
		{
			sk.leftArm[i] = strcasecmp(sk.bones[i].name, "Bip01 L Clavicle") == 0
				|| (sk.bones[i].parent >= 0 && sk.leftArm[sk.bones[i].parent]);
			sk.upper[i] = strcasecmp(sk.bones[i].name, "Bip01 Spine1") == 0 || (sk.bones[i].parent >= 0 && sk.upper[sk.bones[i].parent]);
		}
	}
	bool dying = !sk.groups.empty() && strncasecmp(sk.groups[a.group].name, "Death", 5) == 0;
	const AnimGroup* torch = a.torchOut && sk.torchGroup >= 0 && !dying ? &sk.groups[sk.torchGroup] : nullptr;
	if (torch)
	{
		a.torchTime = a.torchTime < torch->start || a.torchTime > torch->stop ? torch->start : a.torchTime + dt;
		if (a.torchTime >= torch->stop)
			a.torchTime = torch->start + fmodf(a.torchTime - torch->start, fmaxf(0.01f, torch->stop - torch->start));
	}
	else
		a.torchTime = -1.0f;

	// A blow while it walks on (a fighter closing in on a foe backing away): the legs run on their own time, the blow plays
	// on the upper body (OpenMW blends the two: the lower body keeps its movement group, the upper plays the attack)
	const AnimGroup* legs = a.legGroup >= 0 && a.legGroup < (int)sk.groups.size() && a.mode == ANIM_ONCE && !dying && !sk.upper.empty()
		? &sk.groups[a.legGroup] : nullptr;
	if (legs)
	{
		a.legFrames++;
		float gs = a.legGroup < (int)sk.groupSpeed.size() ? sk.groupSpeed[a.legGroup] : 0.0f;
		float scale = sqrtf(a.place[0] * a.place[0] + a.place[4] * a.place[4] + a.place[8] * a.place[8]);
		float rate = gs > 1.0f ? fmaxf(0.5f, fminf(1.8f, a.moveSpeed / (gs * scale))) : 1.0f;
		a.legTime = a.legTime < legs->start || a.legTime > legs->stop ? legs->start : a.legTime + dt * rate;
		if (a.legTime >= legs->stop)
			a.legTime = legs->start + fmodf(a.legTime - legs->start, fmaxf(0.01f, legs->stop - legs->start));
	}
	for (size_t i = 0; i < sk.bones.size(); i++)
	{
		const SkelBone& b = sk.bones[i];
		float local[12];
		memcpy(local, b.rest, sizeof(local));
		int ti = sk.trackOfBone[i];
		float bt = legs && !sk.upper[i] ? a.legTime : torch && sk.leftArm[i] ? a.torchTime : a.time;
		if (ti >= 0)
		{
			const Track& tr = sk.tracks[ti];
			float scale = tr.scale.empty() ? sqrtf(b.rest[0] * b.rest[0] + b.rest[4] * b.rest[4] + b.rest[8] * b.rest[8])
			                               : sampleScale(tr.scale, bt);
			if (!tr.rot.empty())
			{
				float q[4];
				sampleRot(tr.rot, bt, q);
				float w = q[0], x = q[1], y = q[2], z = q[3];
				float r[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y),
				               2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
				               2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) };
				for (int row = 0; row < 3; row++)
					for (int col = 0; col < 3; col++)
						local[row * 4 + col] = r[row * 3 + col] * scale;
			}
			if (!tr.trans.empty())
			{
				float v[3];
				sampleVec(tr.trans, bt, v);
				if ((int)i == sk.accumBone)
				{
					v[0] = b.rest[3];        // the walked distance stays out: only the bob up and down
					v[1] = b.rest[7];
				}
				local[3] = v[0]; local[7] = v[1]; local[11] = v[2];
			}
		}
		float* out = &a.pose[i * 12];
		if (b.parent >= 0)
			mul34(&a.pose[b.parent * 12], local, out);
		else
			memcpy(out, local, sizeof(local));
		// the head turned toward the player: its rotation turned around the actor's up axis (the
		// bones under it follow, being worked out after it)
		if ((int)i == sk.headBone && a.headYaw != 0.0f)
		{
			float c = cosf(a.headYaw), s = sinf(a.headYaw);
			for (int col = 0; col < 3; col++)
			{
				float x = out[col], y = out[4 + col];
				out[col] = c * x - s * y;
				out[4 + col] = s * x + c * y;
			}
		}
		// ... and tilted up or down to them (around the actor's side axis, after the turn: OpenMW's head pitch)
		if ((int)i == sk.headBone && a.headPitch != 0.0f)
		{
			float c = cosf(a.headPitch), s = sinf(a.headPitch);
			for (int col = 0; col < 3; col++)
			{
				float y = out[4 + col], z = out[8 + col];
				out[4 + col] = c * y - s * z;
				out[8 + col] = s * y + c * z;
			}
		}
	}
	a.poseSerial++;
}

float actorMorphWeight(const Actor& a)
{
	float best = 0.0f;
	for (auto& m : a.meshes)
		for (auto& mt : m.morphs)
			best = fmaxf(best, sampleWeight(mt.keys, a.driveT));
	return best;
}

u32 actorPoseEvery(float dist2)
{
	return dist2 < 1600.0f * 1600.0f ? 1 : dist2 < 3000.0f * 3000.0f ? 2 : 3;
}

// Re-skin at 30 Hz up close, then every third frame to 3000 units and every fourth beyond (a pose is made at least
// every third frame there, so these follow it): the wild's creatures and people are seen at those distances
u32 actorSkinEvery(float dist2)
{
	// (the console's rates: an Old 3DS, a CPU a third as fast at 30 fps at best, every second frame up close, then
	// every fourth and every sixth)
	const unsigned* every = g_profile.skinEvery;
	return dist2 < 1600.0f * 1600.0f ? every[0] : dist2 < 3000.0f * 3000.0f ? every[1] : every[2];
}

void actorDeform(ActorSet& set, Actor& a)
{
	// Skins are redone only for a new pose, head morphs only when the mouth or eyes moved
	bool newPose = !a.deformed || a.skinSerial != a.poseSerial;
	a.skinSerial = a.poseSerial;
	if (!a.deformed || newPose)
	{
		// Rigid parts ride the pose the skins are built from, not the newer one: re-skinning is throttled, and
		// a hand (skinned) lagging behind its forearm (rigid) looked detached
		bool skinned = false;
		for (auto& m : a.meshes)
			skinned |= m.kind == ACTOR_SKINNED;
		a.skinned = skinned;
		if (skinned)
			a.skinPose = a.pose;
		else
			a.skinPose.clear();
	}
	for (auto& m : a.meshes)
	{
		if (m.kind == ACTOR_SKINNED)
		{
			if (!newPose || m.gpuSkin)
				continue;
			// world = place x bone pose x skin-to-bone, blended by the vertex weights
			size_t pal = m.palBone.size();
			static std::vector<float> mats;
			if (mats.size() < pal * 12)
				mats.resize(pal * 12);
			for (size_t p = 0; p < pal; p++)
			{
				float boneWorld[12];
				// Actor space: the placement is applied when drawing (actorMeshMatrix), so an actor that
				// only moves or turns needs no new skinning
				memcpy(boneWorld, &a.pose[m.palBone[p] * 12], sizeof(boneWorld));
				mul34(boneWorld, &m.palMat[p * 12], &mats[p * 12]);
			}
			u8* out = (u8*)m.verts;
			const float* s = m.src.data();
			const u8* ix = m.infIndex.data();
			const u8* wt = m.infWeight.data();
			for (u32 v = 0; v < m.numVerts; v++, s += 3, ix += 4, wt += 4)
			{
				float* o = (float*)(out + v * 24);
				int n = m.infCount[v];
				if (n == 1)
				{
					xform(&mats[ix[0] * 12], s, o);
					continue;
				}
				float acc[3] = { 0, 0, 0 };
				for (int k = 0; k < n; k++)
				{
					float p[3], wk = wt[k] * (1.0f / 255.0f);
					xform(&mats[ix[k] * 12], s, p);
					acc[0] += p[0] * wk; acc[1] += p[1] * wk; acc[2] += p[2] * wk;
				}
				o[0] = acc[0]; o[1] = acc[1]; o[2] = acc[2];
			}
			GSPGPU_FlushDataCache(m.verts, m.numVerts * 24);
		}
		else if (m.hasMorph)
		{
			// Head: mouth follows voice loudness over the "Talk" range, else the blink range
			float t;
			if (a.driveMorph)
				t = a.driveT;
			// A body that morphs on the animation's own timeline (no Talk / Blink keys: the Kwama Forager's wriggle, its
			// NiGeomMorpherController run by the playing group's time, as OpenMW drives a mesh's controllers). It was held
			// at time 0: the forager slid along stiff
			else if (m.talk[1] <= m.talk[0] && m.blink[1] <= m.blink[0])
				t = a.time;
			else if (a.talkLevel > 0.01f)
				t = m.talk[0] + (m.talk[1] - m.talk[0]) * fminf(1.0f, a.talkLevel * 2.0f);
			else if (a.blinkTime >= 0.0f)
				t = fminf(m.blink[0] + a.blinkTime, m.blink[1]);
			else
				t = m.talk[0];
			if (t == m.morphT && a.deformed)
				continue;
			m.morphT = t;
			u8* out = (u8*)m.verts;
			float w[8] = {};
			size_t nm = m.morphs.size() < 8 ? m.morphs.size() : 8;
			for (size_t k = 0; k < nm; k++)
				w[k] = sampleWeight(m.morphs[k].keys, t);
			for (u32 v = 0; v < m.numVerts; v++)
			{
				float p[3] = { m.src[v * 3], m.src[v * 3 + 1], m.src[v * 3 + 2] };
				for (size_t k = 0; k < nm; k++)
					if (w[k] != 0.0f)
					{
						const float* d = &m.morphs[k].delta[v * 3];
						p[0] += d[0] * w[k]; p[1] += d[1] * w[k]; p[2] += d[2] * w[k];
					}
				memcpy(out + v * 24, p, 12);
			}
			GSPGPU_FlushDataCache(m.verts, m.numVerts * 24);
		}
	}
}

void actorMeshMatrix(const Actor& a, const ActorMesh& m, C3D_Mtx* out)
{
	float w[12];
	if (m.bone >= 0 && m.kind != ACTOR_SKINNED)
		mul34(a.place, &(a.skinPose.size() == a.pose.size() ? a.skinPose : a.pose)[m.bone * 12], w);
	else
		memcpy(w, a.place, sizeof(w));
	// further along its track at the weapon's time (an arrow drawn back with the string), samples blended
	size_t n = m.track.size() / 12;
	if (m.driven && n > 0)
	{
		float f = fmaxf(0.0f, a.driveT) * kVfxFps;
		size_t i = (size_t)f < n - 1 ? (size_t)f : n - 1, j = i + 1 < n ? i + 1 : i;
		float k = i == j ? 0.0f : f - i, t[12], base[12];
		for (int c = 0; c < 12; c++)
			t[c] = m.track[i * 12 + c] + (m.track[j * 12 + c] - m.track[i * 12 + c]) * k;
		memcpy(base, w, sizeof(base));
		mul34(base, t, w);
	}
	for (int r = 0; r < 3; r++)
		out->r[r] = FVec4_New(w[r * 4], w[r * 4 + 1], w[r * 4 + 2], w[r * 4 + 3]);
	out->r[3] = FVec4_New(0, 0, 0, 1);
}

// A session ending: the shared skeletons go now, not when the next session's replace them (both at once
// don't fit next to the game data)
void skeletonsFree()
{
	std::vector<Skeleton>().swap(g_sharedSkeletons);
	std::vector<bool>().swap(s_skelLoaded);
}
