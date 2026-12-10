#pragma once

#include <3ds.h>
#include <algorithm>
#include <citro3d.h>
#include <string>
#include <vector>

#include "components/misc/atom.hpp"

// Animated NPCs from cells/<cell>.act (tools/convert/actors.py documents the layout).

// A rotation key's unit quaternion in 16 bits a part (x 32767; the files hold floats): 12 bytes a key, not 20. The
// keys are most of a skeleton's memory (a person's 1.5 MB, the beast races' 1.9), all of it the heap's
struct RotKey { float t; s16 w, x, y, z; };
struct VecKey { float t, x, y, z; };
struct ScaleKey { float t, s; };

struct Track
{
	int bone;
	std::vector<RotKey> rot;
	std::vector<VecKey> trans;
	std::vector<ScaleKey> scale;
};

struct AnimGroup { char name[16]; float start, loopStart, loopStop, stop; };
struct SkelBone { char name[32]; int parent; float rest[12]; };

struct Skeleton
{
	int numIdle = 0;                   // leading groups named Idle*
	std::vector<SkelBone> bones;
	std::vector<Track> tracks;
	std::vector<int> trackOfBone;      // -1 when the bone isn't animated
	std::vector<AnimGroup> groups;     // [0] = Idle, then Idle2 .. Idle9 when present
	// Its "Sound: <id>" text keys (actors.py sound_keys), by time: played as the animation passes them
	struct SoundKey { float time; char id[32]; };
	std::vector<SoundKey> sounds;      // ... and its "SoundGen: <kind>" keys, as "!<kind>" (a creature's noise of that kind)
	bool plainSounds = false;          // has a "Sound:" key, not only SoundGen ones
	// The movement root ("Bip01" / "Root Bone"): walk and run cycles carry the distance walked in its
	// horizontal translation; the game moves the actor itself, so that part is left out (else the body
	// ran ahead over each cycle and snapped back when it looped)
	int accumBone = -1;
	int headBone = -1;                 // "Bip01 Head": turned toward the player (Actor::headYaw)
	std::vector<float> groupSpeed;     // per group: how fast its root walks (skeleton units / s), 0 in place
	// The Torch group and the left arm's bones ("Bip01 L Clavicle" and under it), found on first use: a carried torch is
	// held out by the left arm alone (OpenMW's BlendMask_LeftArm), whatever the rest does
	mutable int torchGroup = -2;
	mutable std::vector<u8> leftArm;
	// The upper body ("Bip01 Spine1" and under it, the arms and head too): what a blow plays while the legs run (OpenMW's
	// BlendMask_UpperBody; everything else is the lower body)
	mutable std::vector<u8> upper;
};

struct MorphTrack
{
	std::vector<float> keys;           // time, weight pairs
	std::vector<float> delta;          // xyz per vertex
};

enum { ACTOR_RIGID = 0, ACTOR_SKINNED = 1 };
enum { ACTOR_MESH_WEAPON = 128 };      // mesh flag: the weapon, drawn only while fighting
// A library's even light against a third-person piece's (about 0.5 / 0.8): a piece among library meshes is dimmed by it
constexpr float kPieceLight = 0.63f;

// How the current animation group plays
enum AnimMode { ANIM_IDLE, ANIM_LOOP, ANIM_ONCE, ANIM_HOLD };   // random idles / repeat / then idle / freeze at end

constexpr float kVfxFps = 20.0f;             // track samples a second (firstperson.py VFX_FPS)

struct ActorMesh
{
	int tex;
	u8 flags, alphaRef, kind, hasMorph;
	bool zwrite = false;               // blended and still writing depth, as OpenMW leaves it (actors.py write_mesh's 64)
	int bone;                          // rigid: skeleton bone (-1 = actor root)
	u32 numVerts, numIndices;
	void* verts;                       // linear memory, 24-byte cell vertex layout
	u16* indices;                      // linear memory
	std::vector<float> src;            // source positions (skin space or bone space)
	std::vector<int> palBone;
	std::vector<float> palMat;         // 12 floats (3x4) per palette entry
	std::vector<u8> infIndex;          // per vertex: palette index[4]
	std::vector<u8> infWeight;         // per vertex: weight[4] x 255 (as the file has them)
	std::vector<u8> infCount;          // influences in use per vertex (sorted strongest first)
	float talk[2], blink[2];
	// Skinned on the GPU (shaders/skin.v.pica): verts are then 24-byte packed vertices (s16 position x posQ, s16 texture
	// coordinates x uvQ, colour, four palette entries, four weights) that are never rewritten; src and the
	// influences are dropped
	bool gpuSkin = false;
	float posQ = 1.0f, uvQ = 1.0f;
	float morphT = -1.0f;              // morph position the vertices hold (-1: none yet)
	u32 glow = 0;                      // enchanted: a pulsing glow in this colour (0xRRGGBB), 0 none
	std::vector<MorphTrack> morphs;
	// A spell visual's mesh that moves (tools/convert/firstperson.py vfx_tracks): 12 floats (3x4, its space to the
	// piece's root) kVfxFps times a second; billboard: it turns to face the eye
	std::vector<float> track;
	std::vector<float> vis;            // shown (1) or hidden (0) from each time on: pairs (time, shown), empty: always shown
	std::vector<float> fade;           // its material's alpha over time (NiAlphaController): pairs (time, alpha), linear
	                                   // between, empty: whole (Azura's ghost fading in, the Heart of Lorkhan's death flash)
	bool driven = false;               // the track runs on the actor's driveT (an arrow on its bow's ArrowBone) at its bone
	u8 hand = 0;                       // 1 a torch (shown while the actor holds it out), 2 a shield (put away then)
	bool rise = false;                 // the torch's fire or smoke quads: drawn with BATCH_RISE (flags' 128 is the weapon's)
	bool billboard = false;
	bool fx = false;                   // a spell visual's shape that takes its magic effect's particle texture (MGEF PTEX)
	// Particle sprays drawn as sprites without simulating them (tools/convert/particles.py): a flipbook steps
	// its UVs one cell of flipCols x flipRows a frame, flipFps a second; baked paths swap in a frame's vertices
	u16 flipFrames = 0, flipCols = 1, flipRows = 1;
	float flipFps = 20.0f, pathFps = 20.0f;
	std::vector<void*> pathFrames;     // linear memory, numVerts x 24 bytes each
	// Particle records (drawn as sprites): each born, pos[3], vel[3], life, size in piece space; their acceleration,
	// grow / fade times and colour keys (time of a life, 0xAABBGGRR)
	std::vector<float> sprites;
	float spriteAccel[3] = { 0, 0, 0 }, spriteGrow = 0.0f, spriteFade = 0.0f;
	std::vector<float> spriteKeyT;
	std::vector<u32> spriteKeyC;
	float spriteRepeat[3] = { 0, 0, 0 };     // shed again every [0] s from [1] until [2] (a creature's long fire); 0 once
	std::string boneName;                    // piece meshes: the bone the file names (creature particle pieces)
	// A spell visual's texture slide (u, v pairs) and fade (a share of its alpha), kVfxFps samples a second
	std::vector<float> uvTrack, alphaTrack;
	float radius = 0.0f;               // with a track: how far its vertices reach from its origin
};

struct Actor
{
	int ref, skeleton;
	float place[12];                   // actor space -> world (3x4, includes race scale)
	u8 idle[8];                        // Idle2..Idle9 chances
	std::vector<ActorMesh> meshes;

	int group = 0;
	float time = 0.0f;
	std::vector<float> pose;           // 12 floats per bone, skeleton space
	std::vector<float> skinPose;       // the pose the skins were last built from (rigid parts follow it, so hands and arms stay joined); empty without skins
	float talkLevel = 0.0f;            // 0..1 voice loudness
	bool swimming = false;             // in deep water: actorPlay picks the swimming groups
	float blinkTimer = 2.0f, blinkTime = -1.0f;
	bool deformed = false;             // vertex buffers hold a posed mesh
	u32 poseSerial = 0, skinSerial = ~0u;   // bumped by each posing / the pose the skins hold
	bool skinned = false;              // has a skinned mesh: only the renderer's re-skins show its poses
	AnimMode mode = ANIM_IDLE;
	s8 loopsLeft = -1;                 // looping group: more times round (LoopGroup's count), -1 for ever
	float pendingDt = 0.0f;            // animation time owed while it was skipped (far away)
	float poseDue = -1.0f;             // ConsoleProfile::poseHz: time toward the next pose (-1: not started); its rate now
	float poseHz = 0.0f;
	u32 poses = 0;                     // poses made (tests)
	float fallFor = 0.0f;              // dead, world time its death has stood short of its end (World::update's check)
	u32 groupStarts = 0;               // groups started (tests: a fighter flipping between running and standing)
	int legGroup = -1;                 // a blow going while the actor walks on: the legs play this movement group on their own
	float legTime = 0.0f;              // ... at this time (actorPlay clears it; aicombat sets it each frame it walks and swings)
	u32 legFrames = 0;                 // frames its legs ran under a blow (tests: EXPECT:reflegframes)
	float moveSpeed = 0.0f;            // how fast it moved over the ground last frame (units a second)
	int lastMove = -1;                 // the movement cycle last left off, and where (actorPlay takes it up there again)
	float lastMoveTime = 0.0f;
	float headYaw = 0.0f;             // head turned this far (radians, around the actor's up axis)
	float headPitch = 0.0f;           // and tilted (radians, up positive), after the turn
	float rate = 1.0f;                 // animation speed: walk / run cycles follow how fast the actor moves
	float lastXY[2] = { 1e9f, 1e9f };  // where it stood last frame
	bool showWeapon = false;
	bool torchOut = false;             // holds its torch out (night, out of a fight: World::actorTorchOut)
	bool bothHands = false;            // its group uses both hands (fists, a spell, two-handed weapons): no shield shown
	float alpha = 1.0f;                // drawn see-through below 1: Invisibility, Chameleon (actorSeeThrough)
	u8 tint[3] = { 64, 64, 64 };       // the light where it was placed (x 64), its library meshes lit by it
	u8 lamp[3] = { 0, 0, 0 };          // ... the lamps' share of it (x 64): night outdoors darkens the rest only
	float heldLight[3] = { 0, 0, 0 };  // the light of the torch it holds out, on itself (0..1; none: 0)
	bool lampSplit = false;            // its placement carries the lamps' share apart (.act 4): lampNow replaces it
	float lampNow[3] = { 0, 0, 0 };    // the lamps' and other people's torches' light where it stands now (x 64, Session)
	float torchTime = -1.0f;           // the left arm's own time in the Torch group while the torch is out
	bool driveMorph = false;           // the morphing meshes follow driveT (a bow's string) instead of talking and blinking
	float driveT = 0.0f;               // the morph's time on the held weapon's own timeline
	bool frozen = false;               // held where it is in its group (the test driver's POSE): no time passes, no other group starts
	bool scripted = false;             // a script's PlayGroup / LoopGroup playing: no other group starts over it until the
	                                   // next one, PlayGroup Idle or its loops run out (OpenMW's isScriptedAnimPlaying)
	int queued = -1;                   // a script's group waiting for that one to end (mode 0: OpenMW's animation queue);
	AnimMode queuedMode = ANIM_IDLE;   // the one playing goes round no more meanwhile. How it plays (ANIM_IDLE: PlayGroup
	s8 queuedLoops = -1;               // Idle) and LoopGroup's count (-1: PlayGroup's)
	// An NPC: which of the items its library has on are still in its pack (bit k: ActorDef::worn[k]; ~0 as placed), and
	// whether it has been dressed again from the third-person pieces for what is left (npcDress), lit brighter than a
	// library is (mwrender/renderingmanager.cpp actorTint scales it back)
	u32 wornMask = ~0u;
	const char* wornGivenSeen = nullptr;      // the Ref::wornGiven it was last dressed for
	bool dressed = false;
	// What its weapon and shield meshes are of (npcGear): its library's (a level 1 player's pick) until they are swapped
	// for what it fights with (Ref::weapon, shield); gearKnown: looked at once
	Atom weaponShown, shieldShown;
	bool gearKnown = false;
	float scaleFactor = 1.0f;          // SetScale's factor its place already holds (World::syncActor brings it to the Ref's)
};

// How solid an actor is drawn under Invisibility and Chameleon (OpenMW's CharacterController::setVisibility): invisible,
// the player 0.25 and anyone else 0.05; Chameleon then x (1 - magnitude / 100) held to 0.25 .. 0.75
inline float actorSeeThrough(bool player, float invisibility, float chameleon)
{
	float a = invisibility > 0.0f ? (player ? 0.25f : 0.05f) : 1.0f;
	if (chameleon > 0.0f)
		a *= std::min(0.75f, std::max(0.25f, 1.0f - chameleon / 100.0f));
	return a;
}

struct ActorSet
{
	std::vector<Skeleton> skeletons;
	std::vector<Actor> actors;
	u32 bytes = 0;
	u32 skinnedGpu = 0, skinnedCpu = 0;   // skinned meshes read: drawn by shaders/skin.v.pica / re-skinned on the CPU
	u8 cellLight[3] = { 0, 0, 0 };        // the cell's light without lamps (x 64, .act 5), for those placed while playing
};

// A cell's .act: version 3 lists placements whose meshes are in library files (under dataDir), their
// textures by name in the cell's list (texNames)
bool actorsLoad(ActorSet& set, const char* path, const char* dataDir, const std::vector<std::string>& texNames);
struct Cell;
struct TextureCache;
// A creature / NPC placed while playing: its meshes from a library file (dataDir/lib); textures the cell
// doesn't list yet are added to it, lit by tint (x 64; none: the library's even light). Returns its index in
// set.actors, -1 when it couldn't be read.
int actorsAddFromLibrary(ActorSet& set, Cell& cell, TextureCache& cache, const char* dataDir, const std::string& lib,
	int ref, int skeleton, const float place[12], const u8* tint = nullptr);
// cells/skeletons.skl: skeletons shared by every cell's actors (.act version 2 carries none). With
// cells/skel_<k>.skl present each is read when an actor first needs it (skeletonEnsure)
extern std::vector<Skeleton> g_sharedSkeletons;
void skeletonsFree();                          // a session ending: the shared skeletons freed
bool skeletonsLoad(const char* path);
void skeletonEnsure(int i);          // any thread (the streaming one reads cells' actors)
// Frees the shared skeletons not in `keep` (indices): each is read the first time an actor of its kind is met and, kept for
// ever, the ones a long walk meets added up to 14 MB, a third of an Old 3DS's heap. Main thread, no cell being streamed
// (its actors would be reading one), nothing holding a reference into one. Returns the KB freed.
int skeletonsTrim(const std::vector<int>& keep);
bool skeletonsLoadInto(const char* path, std::vector<Skeleton>& out);    // any 'MWS1' file
inline const Skeleton& actorSkeleton(const ActorSet& set, int i)
{
	return set.skeletons.empty() ? g_sharedSkeletons[i] : set.skeletons[i];
}
void actorsFree(ActorSet& set);
// Advances the idle animation and blinking, and poses the skeleton.
bool sprayRises(const std::string& texName);   // a torch's fire or smoke quad, by its picture
void actorAnimate(ActorSet& set, Actor& a, float dt);
// Rewrites animated vertex positions (skinned meshes, morphing heads). Call after C3D_FrameBegin.
void actorDeform(ActorSet& set, Actor& a);
// How rarely (in frames) an actor squared-distance-from-the-camera away is posed and re-skinned: the far ones less
// often, but never so rarely that an animal across a field moves in jerks
u32 actorPoseEvery(float dist2);
// The largest weight any of an actor's driven morphs (a bow's string) holds at its drive time: 0 at rest, 1 drawn
float actorMorphWeight(const Actor& a);
u32 actorSkinEvery(float dist2);
// GPU skinning (on unless a test turns it off): skinned meshes with at most kSkinBones palette entries are drawn by
// shaders/skin.v.pica from bone matrices, the rest still re-skinned on the CPU
extern bool g_gpuSkinning;
static const int kSkinBones = 25;
// A GPU-skinned mesh's palette: 12 floats (3x4, actor space) per entry, from the pose its rigid neighbours use
void actorSkinPalette(const Actor& a, const ActorMesh& m, float* out);
// Group index by name, or -1
int actorFindGroup(const Skeleton& sk, const char* name);
// Starts a group; false when the skeleton doesn't have it
bool actorPlay(ActorSet& set, Actor& a, const char* group, AnimMode mode);
bool actorGroupPlaying(const Skeleton& sk, const Actor& a);
// Moves / turns the actor (keeps its race scale); yaw 0 faces +Y
void actorSetPlacement(Actor& a, float x, float y, float z, float yaw);
// place x bone pose for a rigid mesh
void actorMeshMatrix(const Actor& a, const ActorMesh& m, C3D_Mtx* out);
bool actorMeshShown(const Actor& a, const ActorMesh& m);   // its visibility keys allow it now
float actorMeshFade(const Actor& a, const ActorMesh& m);   // how much of it shows now (its alpha keys), 1 without them
// One of the groups prefix1, prefix2, ... the skeleton has, at random (OpenMW's chooseRandomGroup: Hit1..Hit5,
// Death1..Death5, a creature's Attack1..3); "" when it has none
std::string actorRandomGroup(const ActorSet& set, const Actor& a, const char* prefix);
