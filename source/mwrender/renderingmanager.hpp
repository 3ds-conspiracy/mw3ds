#pragma once

#include <3ds.h>
#include <vector>

#include "mwworld/worldimp.hpp"

// The frame's drawing time by pass, summed until main logs it once a second ("profile draw"): the wait for the GPU
// to finish the last frame, rendererDrawWorld's passes (the actors' is g_profActorsMs), then main's extras, top HUD,
// bottom screen and local map
enum { DRAWP_WAIT, DRAWP_SKY, DRAWP_CULL, DRAWP_OPAQUE, DRAWP_DISTANT, DRAWP_LAYERS, DRAWP_BLEND, DRAWP_EXTRAS, DRAWP_HUD,
	DRAWP_BOTTOM, DRAWP_MAP, DRAWP_COUNT };
extern float g_profDraw[DRAWP_COUNT];
static inline void drawProfAdd(int pass, u64& since)
{
	u64 now = svcGetSystemTick();
	g_profDraw[pass] += (now - since) * 1000.0f / SYSCLOCK_ARM11;
	since = now;
}

// Camera in Morrowind coordinates (Z up). Yaw 0 looks north (+Y), positive turns toward +X.
struct RenderCamera
{
	float pos[3];
	float yaw, pitch;
};

enum
{
	RENDER_SKY = 1, RENDER_OPAQUE = 2, RENDER_LAYERS = 4, RENDER_DOORS = 8, RENDER_ACTORS = 16, RENDER_BLENDED = 32,
	RENDER_EXTRAS = 64,          // projectiles and the first-person arms (Session::drawExtras)
};
extern u32 g_renderParts;
// Scripted trials of shorter detail (DETAILSCALE:, ACTORDETAIL:): a scale on the clutter's own cutoff (CellBatch::maxDist,
// without the fog moving) and on the distance past which people's small pieces aren't drawn. 1: as the console draws
extern float g_detailScale, g_actorDetailScale;

void rendererInit();
void rendererExit();
// Draws the cell (static batches, swinging doors, then transparent batches). Returns draw calls.
// eyeShift: stereo 3D eye offset (world units; 0 = mono). secondEye: the right eye of a stereo frame,
// reusing the left eye's visibility, sorting and animation. fogScale: shorter view distance (3D).
float rendererStereoPixels(float depth, float eyeShift);   // a stereo eye's offset of a point at that depth
// Stereo 3D's far depth: the share of an eye's offset at infinity each doubling of the distance past ~8 m adds
// (0: none, the plain stereo view). Set before the frame's eyes are drawn
void rendererSetStereoCurve(float share);
int rendererDrawWorld(World& w, const RenderCamera& cam, float eyeShift = 0.0f, bool secondEye = false,
	float fogScale = 1.0f);
// After rendererDrawWorld and the opaque extras (Session::drawOpaqueExtras): the world's blended surfaces, back to
// front. Its draws, also counted in g_worldDraws
int rendererDrawWorldBlended(bool secondEye = false);
// Between rendererDrawWorld and rendererDrawWorldBlended: something its owner draws itself (draw(ctx, arg)), in its place
// among the world's blended surfaces by its distance squared from the eye, as OpenMW sorts its transparent bin. Spell
// visuals and creatures' sprays: drawn after the whole queue, a blended surface that writes depth in front of their far
// side cut it away (the dwarven ghost's sparkles behind its body). Drawn as the extras are, without fog
void rendererQueueBlendCall(float d2, void (*draw)(void* ctx, int arg), void* ctx, int arg);
// Stereo: after the left eye's world and extras are drawn, the record ends (the GPU words from the start of
// rendererDrawWorld to here); the right eye is then drawn from the record with its own projection, in no CPU time.
// rendererReplayWorld returns the left eye's draw count, or -1 when there is no record or no room for it (draw
// the eye the usual way then)
void rendererReplayEnd(int draws);
int rendererReplayWorld(float eyeShift);
extern int g_replayCount, g_replayMissed;      // right eyes drawn from the record / drawn again (no room), per second
// After rendererDrawWorld, in the same frame: one mesh with a model matrix (nullptr = world space)
void rendererDrawMesh(const ActorMesh& m, const C3D_Mtx* model, C3D_Tex* tex);
// Whether a batch with these flags (BATCH_*) writes depth: all but a blended one that isn't alpha tested too
bool batchWritesDepth(u8 flags);
// Sky bodies for the next frames' sky pass: a textured square in direction dir (unit, world axes), size its half
// width at the sky's radius, facing the eye (turned by roll) or laid along its own two axes (fixed: the moons, as
// OpenMW turns their quads); additive for a moon's picture; afterClouds: drawn over the clouds (the sun's glare, a
// later bin in OpenMW)
struct SkyBillboard { float dir[3]; float size; C3D_Tex* tex; u32 rgba; bool additive; float roll; bool afterClouds;
	bool fixed; float axisU[3], axisV[3]; };
extern std::vector<SkyBillboard> g_skyBillboards;
extern float g_starAlpha;                         // the star dome: 0 by day
// The light the player carries (a torch): world position, radius (0: none), colour 0..1. Lit per pixel while it is at
// the eye (first person), per vertex otherwise
void rendererSetCarriedLight(const float pos[3], float radius, const float rgb[3]);
// Night Eye: light added to everything the world draws, people too (OpenMW: 0.7 x min(1, magnitude / 100) on the ambient)
void rendererSetNightEye(float add);
// Under water (OpenMW's FogManager): the fog starts (1 - fogDepth) of the view from the eye, behind it, to the view's end
void rendererSetUnderwater(bool on, float fogDepth);
void rendererFogRange(float& start, float& end);   // the outdoor / indoor fog the last frame was drawn with
void rendererHorizonFog(float& start, float& end); // the distant land's past the detailed view, the last frame (0 0: none)
// Gamma (platform/gamma.hpp): the light the world is drawn with, light ^ (1 / gamma), in the vertex shaders; 1: as Morrowind
void rendererSetGamma(float gamma);
void rendererSetSunGain(float gain);  // the whole 3D picture x this (1: none), up to 2
float rendererCurve(float v);      // one 0..1 channel through it (the clear colour)
extern C3D_Tex* g_starTexture;
// The weathers' cloud pictures: now's, and the next one's while the weather changes (g_cloudBlend its share,
// OpenMW's cloud blend factor); none: the cell's own sky picture
extern C3D_Tex* g_cloudTex[2];
extern float g_cloudBlend;
// Enchanted items' shimmer: dataDir/art/magicitem/caust00..31.t3x, read once (without them a plain tint)
void rendererLoadCaustics(const char* dataDir);
void rendererLoadWaterFrames(const char* dataDir, float fps);   // Morrowind's water surface frames, played at fps
int rendererWaterFrameCount();                                  // how many were loaded (0: the one scrolled picture)
int rendererCausticFrames();                    // how many of them were read
float rendererWaterScroll();                    // how fast water slides: texture repeats a second
// The water the player is standing over (the cell's surface, seen from above): the sun road is laid on it
void rendererSetWaterPlane(bool on, float z);
// rendererDrawMesh, with the shimmer of an enchantment in that colour (0xRRGGBB) over it; 0: none
void rendererDrawMeshGlow(const ActorMesh& m, const C3D_Mtx* model, C3D_Tex* tex, u32 glow);
// A posed actor whose mesh textures are `textures`; viewModel draws it in front of the world
void rendererDrawActor(Actor& a, const std::vector<C3D_Tex*>& textures, bool viewModel);
// How far distant land reaches outdoors, as a scale of the cells' fog distance (the weather's; 0: as far as the
// detailed view, whatever shortened it)
void rendererSetHorizon(float scale);
// Additive camera-facing quad (spell bolts); rgba as 0xAABBGGRR
void rendererDrawGlow(const float pos[3], float size, u32 rgba);
// Sprites turned to the eye, all in one draw: centres (n x 3), half sizes, one picture and colour (or one each),
// added or blended (particle sprays: tools/convert/particles.py)
void rendererDrawSprites(const float* pos, const float* half, int n, C3D_Tex* tex, u32 rgba, const u32* colors = nullptr, bool additive = true);
// Particle sprite counts: a new frame's start (drawExtras, first eye), and the last whole frame's wanted and drawn
// (at most g_profile.spriteBudget an eye; natively only frames a SHOT saves are drawn)
void rendererSpriteFrame();
// Every visual's live particles counted (first eye), and the share of them each draws so all fit the budget evenly
void rendererSpritesWanted(float n);       // n particles, times the visual's nearness weight
float rendererSpriteShare();
void rendererSpriteCounts(int& asked, int& drawn);
float rendererSpritesWantedLast();         // the last frame's live particles, nearness-weighted, before any share
// What's drawn from now on has its alpha scaled by this (a spell visual's fade); 1: as it is
void rendererAlphaScale(float a);
// The next rendererDrawMesh draws with this texture offset (a flipbook's cell, a texture slide)
void rendererUvOverride(bool on, float u = 0.0f, float v = 0.0f);
// The eye's right, up and back directions in the world (of the last rendererDrawWorld): what a billboard turns to
void rendererViewAxes(float right[3], float up[3], float back[3]);
// Local map: renders the loaded cells seen from above (x/y square from minX, minY, size units wide;
// looking down from topZ through depth units) into a 256 x 256 texture. Inside a frame, before the
// screens are drawn. The texture: rendererLocalMap() (nullptr until the first render). It starts a picture and draws
// a share of the frame's GPU commands of it; rendererLocalMapMore goes on with it on the next frames (true once it is
// whole). whole: all of it in this frame (MAPCELL's file). mapLight: lit from above as OpenMW's map camera lights it (an
// interior's; the outdoor ones keep the day's light). False: no texture for it
bool rendererDrawLocalMap(World& w, float minX, float minY, float size, float topZ, float depth, bool opaqueWater = false,
	bool whole = false, bool mapLight = false);
bool rendererLocalMapMore(World& w);
C3D_Tex* rendererLocalMap();

// Day and night outdoors: tint on the baked light, the sky's tint and the fog / clear colour (0..1)
void rendererSetDaylight(const float land[3], const float sky[3], const float fog[3], bool outdoors);
// The low sun's (and the night light's) side light outdoors: rgb its colour on a wall facing it, w +1 from the east, -1
// from the west, 0 none (World::sunSide; shaders/cell.v.pica sideLight)
void rendererSetSunSide(const float side[4]);
// Where the sun stands, its colour and its glare (World::sunLook): the water's crests take its colour, and a sun road
// runs out towards it over the surface (mwrender/water.cpp)
void rendererSetSunLook(const float dir[3], const float rgb[3], float glare);
// The light on the water's own body now and the sky it mirrors (World::waterLook); before rendererSetSunLook
void rendererSetWaterLook(const float body[3], const float sky[3]);
// How the water pictures are spread before the surface is shaded (GameData::waterBlack, waterGain)
void rendererSetWaterBlack(const float black[3], float gain);
