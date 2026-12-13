// The water surface's animated frames and their slide (OpenMW's Water)

#include <algorithm>
#include <citro3d.h>
#include <cmath>
#include <cstring>

#include "mwrender/renderhelpers.hpp"

float rendererWaterScroll()
{
	return kWaterScroll;
}

// ---- Enchanted items: Morrowind's shimmer, the 32 frames of textures\magicitem\caust played over the item and
// added in the colour of its enchantment's first effect (OpenMW's addEnchantedGlow; it maps them by the view,
// here by the item's own texture coordinates)

// The water surface's frames (art/water/waterNN.t3x, the converter's from Morrowind.ini [Water]) and their rate
int rendererWaterFrameCount()
{
	return g_gpu.waterCount;
}

// ---- What the surface looks like this hour (rendererSetSunLook, once a frame)
//
// Morrowind's sea is not a flat sheet of one colour: it takes the sky's colour where a ripple turns its face up, and
// stays dark between. OpenMW shades it per pixel against the sky and a reflection; the PICA has neither to spare, so
// two combiner stages stand in. The water's own body is the ripple picture in the baked colour, as it always was, and
// the sky and the sun are added on top of it through the same picture:
//
//     body    = ripple x baked x deep
//     surface = body + ripple.g x crest
//
// Both terms carry the picture, so the ripples are there at every hour: at night the crest is nearly nothing and what
// is left is the dark rippled body, which is what OpenMW shows. An earlier pass laid a flat body under a stretched
// crest mask instead, and the sea went dead flat the moment the sun was down (side-by-side build/sidebyside/water,
// round 0: our night measured a standard deviation of 0.003 against OpenMW's 0.023).
//
// The picture is spread by the converter (tools/convert/artassets.py), which is what carries the contrast: Morrowind
// ships it dark and nearly flat (water00 runs 0.25 to 0.44 with a mean of 0.31). Not over the whole range, onto a
// floor: spread the whole way the sea churned, black troughs between white crests. Data converted before that still
// draws, a good deal flatter; GameData::waterBlack / waterGain tell the sun road where its crests begin either way.
//
// A sea is blue for two reasons, and neither of them is a number anyone chose. It mirrors the sky, which is blue; and
// the water itself swallows red long before blue, so what comes back up out of it is blue-green. The two terms here
// are those two reasons, and each takes its colour from the game rather than from me.
//
// The crest is the sky, at the sky's own hue, only dimmed: it was dimmed and tilted towards blue by hand, which left
// the blue depending on my tilt rather than on the sky. Which sky matters. Close by, a surface mirrors what is
// overhead; far off it mirrors the horizon's haze, and Morrowind's haze at noon is 206, 227, 255, near enough white,
// while its sky is 117, 141, 164 - the blue-grey. We cannot tell the two apart without the view angle the PICA has no
// room to work out per pixel, so the crest is mostly the sky with some haze in it
// Half and half. Weighted towards the sky it is bluer at noon by a hair, and wrong at dusk, where the sky overhead
// has already gone blue while the horizon you are actually looking at is orange: the sea stayed cool under a sunset
// (side by side build/sidebyside/water, round 13, against OpenMW's warm one)
static const float kSkyShare = 0.5f;      // of the mirror: the sky overhead, the rest the horizon's haze
static const float kCrestSky = 0.58f;     // share of that a crest shows
static const float kCrestSun = 0.05f;     // ... and of the sun's own colour, at full glare (near white: it greys the
                                          // mirror, so it is kept small and the road carries the sun instead)
// How much of that sky the surface gives back at every angle alike. Small: the mirror proper is the ring's fresnel
// term below, which is angle for angle what it should be, and this is only the little the water scatters back
// whichever way it is facing. It used to carry the whole of the sky, which is why the sea looked the same brightness
// underfoot as out at the horizon
static const float kCrest = 0.20f;
// The body is the water: Morrowind's own Underwater Color (12, 30, 37), the one place the game says what colour water
// is, taken to its brightest channel so it tints the light rather than darkening it. It is a blue-green, not a blue,
// so on its own the sea came out grey-green (side by side build/sidebyside/water, round 9); the blue belongs to the
// sky above it. kWaterTint is how far down the light is carried towards it - all the way is a swimming pool, none is
// wet stone
// Morrowind's water colour has nearly as much green in it as blue (30 against 37), and that order is kept. Holding
// the green down to force a bluer sea was tried and is what a sea must never be: with green under red and blue well
// over both, the surface went violet - lavender at noon, mauve at dusk, a royal blue at night (side by side
// build/sidebyside/water, round 12). Water is blue-green or it is grey; it is never purple
static const float kWaterColour[3] = { 12.0f / 37.0f, 30.0f / 37.0f, 1.0f };
static const float kWaterTint = 0.40f;
static const float kDeep = 0.72f;         // and the water's share of the light on it

void rendererSetSunLook(const float dir[3], const float rgb[3], float glare)
{
	memcpy(g_gpu.sunDir, dir, sizeof(g_gpu.sunDir));
	memcpy(g_gpu.sunRgb, rgb, sizeof(g_gpu.sunRgb));
	g_gpu.sunGlare = glare;
	for (int c = 0; c < 3; c++)
	{
		g_gpu.waterMirror[c] = g_gpu.waterSky[c] * kSkyShare + g_gpu.dayFogRgb[c] * (1.0f - kSkyShare);
		g_gpu.waterCrest[c] = fminf(1.0f, (g_gpu.waterMirror[c] * kCrestSky + rgb[c] * glare * kCrestSun) * kCrest);
	}
}

// The light on the water's body this hour and this weather, and the sky it mirrors (World::waterLook). Set before
// rendererSetSunLook, which builds the crest colour out of the sky
void rendererSetWaterLook(const float body[3], const float sky[3])
{
	memcpy(g_gpu.waterSky, sky, sizeof(g_gpu.waterSky));
	for (int c = 0; c < 3; c++)
		g_gpu.waterBody[c] = body[c] * kDeep * (1.0f - kWaterTint + kWaterTint * kWaterColour[c]);
}

// How the water pictures are spread before they are used (GameData::waterBlack / waterGain, from the converter)
void rendererSetWaterBlack(const float black[3], float gain)
{
	memcpy(g_gpu.waterBlack, black, sizeof(g_gpu.waterBlack));
	g_gpu.waterGain = gain;
}

// The combiner's scale nearest the gain asked for (it does 1, 2 or 4)
static GPU_TEVSCALE rippleScale(float gain)
{
	return gain >= 3.0f ? GPU_TEVSCALE_4 : gain >= 1.5f ? GPU_TEVSCALE_2 : GPU_TEVSCALE_1;
}

void rendererSetWaterPlane(bool on, float z)
{
	g_gpu.waterPlane = on;
	g_gpu.waterPlaneZ = z;
}

static u32 packRgb(const float rgb[3], float scale, u8 a)
{
	u32 out = (u32)a << 24;
	for (int c = 0; c < 3; c++)
		out |= (u32)(fminf(1.0f, fmaxf(0.0f, rgb[c] * scale)) * 255.0f + 0.5f) << (c * 8);
	return out;
}

// The crest mask the sun road sparkles through: everything below `cut` gone, what is left opened back up. It is a
// height, not a colour, so it is read from the picture's green alone and spread over rgb (GPU_TEVOP_RGB_SRC_G).
// Taken channel by channel it carried ETC1's block colour error into the result, and the road came out mottled
// green and magenta
static void crestMaskStage(C3D_TexEnv* env, float cut)
{
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT);
	C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_G, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_SUBTRACT);
	// (a high cut leaves little of the range: twice the gain the pictures themselves ask for, to open it back up)
	C3D_TexEnvScale(env, C3D_RGB, rippleScale(g_gpu.waterGain * 2.0f));
	float level[3] = { cut, cut, cut };
	C3D_TexEnvColor(env, packRgb(level, 1.0f, 255));
}

// The surface's two stages: the water's own body (the picture in the light on the water now), then the sky and the
// sun added through the same picture.
//
// Both stages read the picture's green alone and spread it over rgb (GPU_TEVOP_RGB_SRC_G). The ripples are a shape,
// not a colour - every colour on the sea comes from the two constants - and taken channel by channel the picture
// brought ETC1's block colour error with it. Spread over the whole range by the converter, that error is spread with
// them: close up the sea was speckled green and magenta where OpenMW's is smooth (side by side
// build/sidebyside/water, round 15, zoom.png). Morrowind's water pictures are grey to begin with, so nothing is lost
// by taking one channel.
//
// The body's colour is this stage's constant, not the quad's own vertex colour, which the converter baked under one
// weather: see World::waterLook. The vertex colour is still what carries the surface's alpha
void waterSurfaceStages()
{
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT);
	C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_G, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvColor(env, packRgb(g_gpu.waterBody, 1.0f, 255));
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	env = C3D_GetTexEnv(kTevTorch);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_PREVIOUS);
	C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_G, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_MULTIPLY_ADD);
	C3D_TexEnvColor(env, packRgb(g_gpu.waterCrest, 1.0f, 255));
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
}

// ---- The light on the water: what the surface sends back to the eye, and from where
//
// The surface's own two stages give it one colour wherever you look, and that is the whole of what separates this
// from a PC's water. A real surface changes with the angle: out at the horizon it is a mirror and takes the sky, and
// straight down under your feet it is glass and takes the dark of the water instead. OpenMW's shader does that per
// pixel against a reflection it renders for the purpose; a PICA has neither the pass nor the per-pixel view ray.
//
// What it does have is this: the water is a level plane, so for any point on it the geometry is known from the eye
// alone, and a mesh laid on it can carry the answer in its vertex colours. Both terms a surface sends back come out
// of one ray:
//
//     bounce   = normalise(point - eye) with z negated       (where the surface is looking)
//     cos i    = bounce.z                                    (and how far that is from straight up)
//     sky      = fresnel(cos i)                              (Schlick: nothing underfoot, a mirror at the horizon)
//     sun      = max(0, bounce . sun) ^ kShine               (and the sun itself where the bounce points at it)
//
// The water's quads cannot carry this: they are 2048 units across and the whole of the fresnel turn happens inside
// the first few hundred units of the eye. So it is a ring of its own laid round the eye, out to the fog, added over
// the surface - it can only brighten what it lies on, and land above the water hides it through the depth test.
//
// The sun term was faded by hand once instead - a ramp along a strip, a cosine across it - and it lit the water on
// the sun's bearing rather than where the sun's image is, which read as patches of pink laid on the sea (user,
// 2026-12-13). The fresnel term is what the colour constants could never do, however they were tuned
static const int kLightRings = 15, kLightCols = 25;   // out from the eye, and round it (the last column closes it)
// How polished the water is. The sun's reflection falls to a hundredth of its peak at acos(0.01 ^ (1 / kShine)) from
// the mirror direction, which at 64 is about 21 degrees
static const int kShine = 64;
// Schlick's approximation with water's own reflectance straight on (about 2 %, from its refractive index 1.33):
// fresnel = f0 + (1 - f0) (1 - cos i) ^ 5. Nothing at your feet, half of it by 75 degrees from straight up, all of
// it at the horizon, which is the whole shape of a sea seen from a beach
static const float kFresnel0 = 0.02f;
static const float kSheen = 1.00f;         // how much of the mirrored sky the water gives back at full fresnel
// The sun's glare is OpenMW's, which is slight for the first hours after sunrise; the road would not be seen at all
// at the times it is most worth seeing, so its colour is pushed past 1 and left to clamp. The core burns out under a
// noon sun, as a real glitter path does, and the shape around it is still the reflection's own
static const float kRoadBright = 2.4f;
// Where the crests this ring lights begin, above the pictures' own floor. It carries both terms, which want opposite
// things: the sun wants a high cut, so its reflection sparkles on crests instead of lying there as a smooth blob,
// and the sky wants a low one, so the sheen covers the sea rather than speckling it. The sun's term is raised to the
// 64th, so it wins wherever it lands whatever the cut; this is set low, for the sky
static const float kRoadCut = 0.03f;

void waterLightStages()
{
	// The ripple mask, so the ring's light rides the water's own shape and crawls as the frames change, rather than
	// lying on it as a sheet. x the vertex colour, which is where both terms were worked out
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	// (the cut goes with the gain: on already spread pictures it is four times as far up the range)
	float step = kRoadCut * fmaxf(1.0f, 4.0f / fmaxf(0.25f, g_gpu.waterGain));
	crestMaskStage(env, g_gpu.waterBlack[1] + step);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	env = C3D_GetTexEnv(kTevTorch);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvInit(C3D_GetTexEnv(kTevFog));
}

static float smoothTo(float x, float a, float b)
{
	if (b <= a)
		return x >= b ? 1.0f : 0.0f;
	float t = fmaxf(0.0f, fminf(1.0f, (x - a) / (b - a)));
	return t * t * (3.0f - 2.0f * t);
}

void drawSunRoad(float time, bool secondEye)
{
	if (!g_profile.waterLight || !g_gpu.waterPlane || !g_gpu.waterCount || g_gpu.underwaterOn || !g_gpu.daylight)
		return;
	float h = g_gpu.eye[2] - g_gpu.waterPlaneZ;
	if (h < 8.0f)
		return;                                   // at or under the surface: nothing to lie on
	bool sunUp = g_gpu.sunGlare > 0.01f && g_gpu.sunDir[2] > 0.05f;
	float fogEnd = g_gpu.lastFog[1] > 100.0f ? g_gpu.lastFog[1] : g_gpu.farPlane;
	float start = fmaxf(24.0f, h * 0.25f);
	if (fogEnd <= start * 1.5f)
		return;
	static float* verts = nullptr;
	static u16* indices = nullptr;
	if (!verts)
	{
		verts = (float*)lockedLinearAlloc(kLightRings * kLightCols * CELL_VERTEX_SIZE);
		indices = (u16*)lockedLinearAlloc((kLightRings - 1) * (kLightCols - 1) * 6 * 2);
		if (!verts || !indices)
			return;
		u16* ix = indices;
		for (int i = 0; i + 1 < kLightRings; i++)
			for (int j = 0; j + 1 < kLightCols; j++)
			{
				u16 a = (u16)(i * kLightCols + j);
				*ix++ = a; *ix++ = (u16)(a + 1); *ix++ = (u16)(a + kLightCols);
				*ix++ = (u16)(a + 1); *ix++ = (u16)(a + kLightCols + 1); *ix++ = (u16)(a + kLightCols);
			}
		GSPGPU_FlushDataCache(indices, (kLightRings - 1) * (kLightCols - 1) * 6 * 2);
	}
	// Rings spaced out geometrically: close together near the eye, where the fresnel turn happens inside a few
	// hundred units, far apart out at the fog where it has long since settled. Both eyes of a stereo frame get the
	// same ring (the camera position is one, the eyes part in the projection), and the GPU reads these vertices after
	// the frame is built, so the second eye leaves the first one's alone
	float grow = powf(fogEnd / start, 1.0f / (kLightRings - 1));
	u8* v = (u8*)verts;
	for (int i = 0; !secondEye && i < kLightRings; i++)
	{
		float d = start * powf(grow, (float)i);
		// Gone by the fog's end. The ring is added, so the fog stage cannot have it: fog blends towards its own
		// colour, which on an added mesh would brighten the horizon rather than bury it. This is that fade done by
		// hand instead, and it is held off until the last stretch - the sheen is strongest at the horizon, which is
		// the whole point of it, and an earlier fade from 0.3 of the way out was taking it away just as it arrived
		float reach = 1.0f - smoothTo(d / fogEnd, 0.75f, 1.0f);
		float inv = 1.0f / sqrtf(d * d + h * h);
		float cosI = h * inv;                              // straight up at the eye, nothing at the horizon
		float turn = 1.0f - cosI;
		float fresnel = kFresnel0 + (1.0f - kFresnel0) * turn * turn * turn * turn * turn;
		float sheen = fresnel * kSheen * reach;
		for (int j = 0; j < kLightCols; j++)
		{
			float a = (float)j / (kLightCols - 1) * 6.2831853f;
			float* p = (float*)(v + (i * kLightCols + j) * CELL_VERTEX_SIZE);
			p[0] = g_gpu.eye[0] + sinf(a) * d;
			p[1] = g_gpu.eye[1] + cosf(a) * d;
			p[2] = g_gpu.waterPlaneZ;
			p[3] = p[0] / 1024.0f;                                        // the water's own tiling (WATER_TILE)
			p[4] = p[1] / 1024.0f;
			float rgb[3];
			for (int c = 0; c < 3; c++)
				rgb[c] = g_gpu.waterMirror[c] * sheen;
			// The eye's ray to this point, bounced off the plane (its z negated), against the sun
			if (sunUp)
			{
				float ex = p[0] - g_gpu.eye[0], ey = p[1] - g_gpu.eye[1];
				float dot = (ex * g_gpu.sunDir[0] + ey * g_gpu.sunDir[1] + h * g_gpu.sunDir[2]) * inv;
				if (dot > 0.0f)
				{
					float shine = dot;
					for (int k = 1; k < kShine; k += k)   // dot ^ kShine by squaring: six multiplies at 64
						shine *= shine;
					shine *= g_gpu.sunGlare * kRoadBright * reach;
					for (int c = 0; c < 3; c++)
						rgb[c] += g_gpu.sunRgb[c] * shine;
				}
			}
			u32 c = packRgb(rgb, 1.0f, 255);
			memcpy(v + (i * kLightCols + j) * CELL_VERTEX_SIZE + 20, &c, 4);
		}
	}
	if (!secondEye)
		GSPGPU_FlushDataCache(verts, kLightRings * kLightCols * CELL_VERTEX_SIZE);
	ActorMesh m = {};
	m.flags = BATCH_BLEND | BATCH_ADDITIVE | BATCH_TWO_SIDED;
	m.numVerts = kLightRings * kLightCols;
	m.numIndices = (kLightRings - 1) * (kLightCols - 1) * 6;
	m.verts = (u8*)verts;
	m.indices = indices;
	g_gpu.waterLightDraw = true;
	invalidateState();
	rendererDrawMesh(m, nullptr, &g_gpu.water[(int)(fmaxf(0.0f, time) * g_gpu.waterFps) % g_gpu.waterCount]);
	g_gpu.waterLightDraw = false;
	invalidateState();
}

void rendererLoadWaterFrames(const char* dataDir, float fps)
{
	if (fps > 0.0f)
		g_gpu.waterFps = fps;
	if (g_gpu.waterCount)
		return;
	for (int i = 0; i < 64; i++)
	{
		char path[256];
		snprintf(path, sizeof(path), "%s/art/water/water%02d.t3x", dataDir, i);
		if (!texImportFile(&g_gpu.water[i], path))
			break;
		texToVramLater(&g_gpu.water[i]);
		C3D_TexSetFilter(&g_gpu.water[i], GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetWrap(&g_gpu.water[i], GPU_REPEAT, GPU_REPEAT);
		g_gpu.waterCount = i + 1;
	}
	logf("renderer: %d water frames at %.0f a second", g_gpu.waterCount, g_gpu.waterFps);
}
