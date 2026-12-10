#pragma once

// What Session and the states it derives from (session.hpp) share: the screens, message boxes, the dialogue's
// words, the settings the screens and the rules read

#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "mwdialogue/dialoguemanagerimp.hpp"
#include "mwworld/player.hpp"
#include "mwworld/projectilemanager.hpp"
#include "mwrender/viewmodel.hpp"
#include "mwrender/npcanimation.hpp"
#include "mwrender/renderingmanager.hpp"
#include "mwgui/savegamedialog.hpp"
#include "components/interpreter/interpreter.hpp"
#include "mwgui/widgets.hpp"
#include "mwworld/worldimp.hpp"

// Update profile parts (Session::update; logged by main once a second). PROF_AI is all of combatUpdate; the detection
// rays and the visual sweeps inside it (PROF_DETECT, PROF_FX) are counted again on their own, and main takes them off
// it when it logs. PROF_GREET, PROF_SOUND and PROF_TAIL are the update's end: monitors and greetings; the sounds; the
// sky, dress, lights and visuals. PROF_OTHER's own parts are counted again after it (the "profile other" line): the
// screens' upkeep, the controls and the point of view, the scene put together for the player's move, what is aimed
// at, the view model, gravity on people, the active effects, recharge and casts
enum { PROF_WORLD, PROF_PLAYER, PROF_STREAM, PROF_AI, PROF_SCRIPTS, PROF_OTHER, PROF_DETECT, PROF_FX, PROF_GREET, PROF_SOUND,
	PROF_TAIL, PROF_O_SCREENS, PROF_O_CONTROLS, PROF_O_SCENE, PROF_O_AIM, PROF_O_VIEWMODEL, PROF_O_GRAVITY, PROF_O_EFFECTS,
	PROF_COUNT };
extern float g_profParts[PROF_COUNT];

#include "platform/console.hpp"
#include "mwgui/console.hpp"

// (Skyrim was named Xbox: settings.txt still says controls=xbox for it, so a choice saved before the name changed holds)
enum { CONTROLS_SKYRIM = 0, CONTROLS_CLASSIC = 1, CONTROLS_GOLDENEYE = 2, CONTROLS_STYLUS = 3 };
extern int g_controlLayout;   // button layout (settings.txt controls=xbox|classic|goldeneye|stylus)
// The Classic layout on a console without the C-stick, ZL and ZR (an Old 3DS whose Circle Pad Pro, if any, is unused):
// GoldenEye's pad and D-pad under Classic's buttons (mwinput/inputmanagerimp.cpp)
bool classicOldPad();
inline bool classicOld() { return g_controlLayout == CONTROLS_CLASSIC && classicOldPad(); }
// The stylus layout: the stylus in the right hand slides on the bottom screen to look, the left hand moves and fights
// on the Circle Pad, the D-pad and L (the stick is on the left: a left-hand stylus would leave no stick to walk with)
inline bool stylusLayout() { return g_controlLayout == CONTROLS_STYLUS; }
// Stylus speed (Controls; settings.txt stylusspeed=): how far a slide turns the view, percent; at 100 a slide across the
// bottom screen's width turns a little over half way round (0.01 radians a pixel)
extern int g_stylusSpeed;
static const int kStylusMinPct = 50, kStylusMaxPct = 200;
// ... its glass buttons over the minimap shown (Controls; settings.txt stylusbuttons=on|off): off, the D-pad and L do it all
extern bool g_stylusButtons;
// ... and the bottom screen above this row (the HUD's buttons, quick slots and menu buttons below it) only looks: a touch
// there taps nothing (the minimap, the effect icons)
static const int kStylusTapTop = 178;
// Gyro aim (settings.txt gyroaim=on|off, gyrosens=50|100|200): turning the console turns the view, as far as it
// turned. The percent of that turn (100: one to one), 0 when off
extern int g_gyroAim;
// Look (Controls > Look; settings.txt lookspeed=, geturn=, inverty=on|off): how fast the C-stick, the D-pad and the
// GoldenEye pad while aiming look (one speed: they were two bars), how fast the GoldenEye pad turns while walking,
// percent (100: as before); look up and down the other way round. Gyro aim keeps its own speed and is never inverted
// (the console's own tilt)
extern int g_lookSpeed, g_geTurnSpeed;
extern bool g_invertY;
// GoldenEye's Look ahead (Controls > Layout, the GoldenEye list's X; settings.txt lookahead=on|off): walking forward on
// the Circle Pad eases the view back to level, as GoldenEye 64's own Look Ahead option
extern bool g_geLookAhead;
static const int kLookMinPct = 100, kLookMaxPct = 300, kLookStepPct = 10;      // (the bar's middle is 2.00x: 1.00x was too slow)
static const int kGeTurnMinPct = 50, kGeTurnMaxPct = 200;
// A new player's look speed, and Look's Default: quicker than 1.00x, which felt slow on the console (1.20x still did).
// Scripted runs start at 1.00x whatever this is (Session's settings load), so the cases keep their timing
static const int kLookDefaultPct = 200;
// Subtitles (Options > Display; settings.txt subtitles=on|off): spoken lines written on the top screen. Off, a line
// with a voice is only heard; one with no voice file is still written (it would be lost otherwise)
extern bool g_subtitles;
// Depth buffer (Options > Display; settings.txt depth=24|16in3d|16): the top screen's depth buffer, 24 bits, 16 bits
// while 3D is on (half the depth traffic for two eyes), or 16 always. 16 bits may show far surfaces fighting
// (Engine::useTopDepth)
enum { DEPTH_24 = 0, DEPTH_16_IN_3D = 1, DEPTH_16 = 2 };
extern int g_depthMode;

enum Screen
{
	SCR_NONE, SCR_DIALOGUE, SCR_BOOK, SCR_CONTAINER, SCR_INVENTORY, SCR_JOURNAL, SCR_STATS,
	SCR_RACE, SCR_CLASS_METHOD, SCR_CLASS_LIST, SCR_CLASS_QUIZ, SCR_CLASS_RESULT, SCR_BIRTH,
	SCR_REVIEW, SCR_REST, SCR_END, SCR_BARTER, SCR_DEATH, SCR_TRAVEL, SCR_MAP, SCR_MAGIC, SCR_SPELLS,
	SCR_ARREST, SCR_TRAINING, SCR_SAVES, SCR_REPAIR, SCR_GAMEMENU, SCR_LEVELUP, SCR_PERSUADE, SCR_ALCHEMY, SCR_SPELLMAKE, SCR_ENCHANT, SCR_RECHARGE,
	SCR_OPTIONS,
	SCR_CONTROLS,
	SCR_DISPLAY,
	SCR_LOOK,
	SCR_CONSOLE,
	SCR_CLASS_CREATE,
	SCR_AUDIO,
};

struct MessageState
{
	std::string text;
	std::vector<std::string> buttons;
	bool fromScript;        // GetButtonPressed reports the choice
};

struct Word
{
	std::string text;
	float x, y, w;
	u32 color;
	int action;             // -1 none, >= 0 topic index into Session::linkTopics, <= -2 choice (-2 - index)
	C2D_Text glyphs;        // parsed once per layout into the dialogue text buffer
};
