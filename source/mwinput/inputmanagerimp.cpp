// The buttons, the pads and the gyroscope as the player's input (mwinput/inputmanagerimp.hpp)
#include <3ds.h>
#include <citro2d.h>
#include <citro3d.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "components/debug/debuglog.hpp"
#include "mwbase/session.hpp"
#include "mwinput/inputmanagerimp.hpp"

#ifdef __3DS__
// The Circle Pad Pro on an Old 3DS: its ZL / ZR reach the buttons only through the ir:rst service, which libctru folds
// into hidKeysHeld / Down / Up on a New 3DS alone (its weak hidShouldUseIrrst, replaced here). On both consoles now:
// every layout reads ZL / ZR, and the second stick (hidCstickRead), from the Circle Pad Pro as from a New 3DS
extern "C" bool hidShouldUseIrrst(void)
{
	return true;
}
#endif

// The C-stick up / down for the menus' text panes: -1 (up) to 1 (down), nothing inside the dead zone
float readStickScroll()
{
	circlePosition cs;
	hidCstickRead(&cs);
	float x, y;
	stickAxes(cs.dx, cs.dy, stickZone(), x, y);
	return -y;
}

// The C-stick left / right: -1 to 1, nothing inside the dead zone
float readStickTurn()
{
	circlePosition cs;
	hidCstickRead(&cs);
	float x, y;
	stickAxes(cs.dx, cs.dy, stickZone(), x, y);
	return x;
}

// A menu is up this frame (main sets it before the input is read): GoldenEye's B toggles sneaking only outside one. The
// B that closed a menu crouched the player as it went
bool g_menuForInput = false;
void goldenEyeInput(GoldenEyeState& ge, PlayerInput& in, float padX, float padY, u32 held, u32 down, u32 up, float dt)
{
	float& aHeld = ge.aHeld;
	bool& sneakOn = ge.sneakOn;
	const float kTap = 0.25f;           // A let go before this: activate; held longer: only aimed
	if (held & KEY_A)
		aHeld += dt;
	bool aiming = held & (KEY_A | KEY_ZL | KEY_ZR);   // (A from the press on: a quick let-go activates instead)
	// (a menu takes its A as it goes down: the same A let go must not activate what is in front, a shrine answered
	// opening its blessings again)
	if ((down & KEY_A) && g_menuForInput)
		ge.aInMenu = true;
	in.activate = (up & KEY_A) && aHeld < kTap && !ge.aInMenu;
	if (!(held & KEY_A))
		aHeld = 0.0f, ge.aInMenu = false;
	in.readyToggle = down & KEY_X;
	in.moveX = in.moveY = 0.0f;
	// (Controls > Look: the pad's turn while walking, its look while aiming and the D-pad's look up and down)
	float turn = g_geTurnSpeed / 100.0f, aim = g_lookSpeed / 100.0f;
	if (aiming)
	{
		in.lookX += padX * aim;
		in.lookY += padY * aim;
	}
	else
	{
		in.lookX += padX * turn;
		in.moveY = padY;
	}
	// D-pad: left / right strafe, up / down look up and down (the user's GoldenEye; the quick keys are the touch strip's)
	if (held & KEY_DLEFT) in.moveX -= 1.0f;
	if (held & KEY_DRIGHT) in.moveX += 1.0f;
	if (held & KEY_DUP) in.lookY += aim;
	if (held & KEY_DDOWN) in.lookY -= aim;
	if ((down & KEY_B) && !g_menuForInput)
		sneakOn = !sneakOn;
	in.attack = held & KEY_R;
	in.cast = down & KEY_L;
	in.jump = down & KEY_Y;
	in.sneak = sneakOn;
	in.togglePov = down & KEY_SELECT;
	in.povHeld = held & KEY_SELECT;
	// Look ahead (GoldenEye 64's option): walking forward levels the view, unless the D-pad is looking up or down
	in.lookAhead = g_geLookAhead && !aiming && in.moveY > 0.0f && !(held & (KEY_DUP | KEY_DDOWN));
}

// The Classic layout: Morrowind's on the Xbox, on the 3DS's buttons. The same on every console but for what an Old 3DS
// lacks (the C-stick, ZL and ZR), which is told by the console itself: no setting.
//   Both: L jumps, R winds up and strikes (casts while magic is up), X readies or puts away the weapon, Y raises or
//     lowers magic, A activates, START the game menu. X held with L / R: the previous / next weapon; Y held with
//     L / R: the previous / next spell. Swimming and levitating go where the view points
//   With the C-stick, ZL and ZR (a New 3DS, or an Old one once its Circle Pad Pro is used): the Circle Pad moves, as
//     fast as it is pushed, the C-stick looks, the D-pad uses the quick keys, B opens the menus, ZL held sneaks, ZR
//     first / third person (held: the camera turns and zooms), SELECT the rest menu
//   Without them (an Old 3DS): GoldenEye's pad and D-pad (the pad walks and turns, A held aims with it and a tap of A
//     activates, the D-pad sidesteps and looks up and down), B sneaks on / off, SELECT first / third person; the menus,
//     the rest menu and the quick keys are the bottom screen's
// X and Y do two things each, so they act when let go: Ready Weapon or Ready Magic if no trigger was pressed meanwhile.
// A trigger pressed under X or Y does nothing else until it is let go (no jump, no blow)
int g_testClassicPad = 0;          // scripted runs: 1 the full pad, 2 an Old 3DS's (CONTROLS:classicpad / classicold)
bool g_testScripted = false;       // a scripted run: without CONTROLS:classicpad / classicold, the driver's own buttons
static bool s_proSeen = false;     // an Old 3DS's Circle Pad Pro was used: ZL, ZR or its stick (until the game is left)

bool classicOldPad()
{
	if (g_testClassicPad)
		return g_testClassicPad == 2;
	// (a scripted run's Classic is the driver's own buttons, A included, on either console)
	if (g_testScripted)
		return false;
	return g_profile.slowCpu && !s_proSeen;
}

void classicInput(ClassicState& st, PlayerInput& in, float padX, float padY, u32 held, u32 down, u32 up, float dt, bool oldPad)
{
	const bool x = held & KEY_X, y = held & KEY_Y;
	if (down & KEY_X) st.xChord = false;
	if (down & KEY_Y) st.yChord = false;
	int step = ((down & KEY_R) ? 1 : 0) - ((down & KEY_L) ? 1 : 0);
	if (step && x)
	{
		in.cycleWeapon = step;
		st.xChord = true;
	}
	else if (step && y)
	{
		in.cycleSpell = step;
		st.yChord = true;
	}
	in.readyToggle = (up & KEY_X) && !st.xChord;
	in.magicToggle = (up & KEY_Y) && !st.yChord;
	if ((x || y) && (down & KEY_R))
		st.rBlocked = true;
	if (!(held & KEY_R))
		st.rBlocked = false;
	in.attack = (held & KEY_R) && !st.rBlocked;
	in.jump = (down & KEY_L) && !x && !y;
	in.cast = in.sheathe = in.fast = in.up = in.down = false;
	if (!oldPad)
	{
		if (down & KEY_DUP) in.quick = 0;
		if (down & KEY_DRIGHT) in.quick = 1;
		if (down & KEY_DDOWN) in.quick = 2;
		if (down & KEY_DLEFT) in.quick = 3;
		in.openMenus = (down & KEY_B) && !g_menuForInput;     // (the B that closed a menu doesn't open one)
		in.sneak = held & KEY_ZL;
		in.togglePov = down & KEY_ZR;
		in.povHeld = held & KEY_ZR;
		in.rest = down & KEY_SELECT;
		return;
	}
	// GoldenEye's pad: it walks and turns; A held roots the player and the pad aims, up and down too; a tap of A activates
	const float kTap = 0.25f;
	if (held & KEY_A)
		st.aHeld += dt;
	if ((down & KEY_A) && g_menuForInput)
		st.aInMenu = true;              // (the A that answered a menu: as goldenEyeInput)
	in.activate = (up & KEY_A) && st.aHeld < kTap && !st.aInMenu;
	if (!(held & KEY_A))
		st.aHeld = 0.0f, st.aInMenu = false;
	float turn = g_geTurnSpeed / 100.0f, aim = g_lookSpeed / 100.0f;
	in.moveX = in.moveY = 0.0f;
	if (held & KEY_A)
	{
		in.lookX += padX * aim;
		in.lookY += padY * aim;
	}
	else
	{
		in.lookX += padX * turn;
		in.moveY = padY;
	}
	if (held & KEY_DLEFT) in.moveX -= 1.0f;
	if (held & KEY_DRIGHT) in.moveX += 1.0f;
	if (held & KEY_DUP) in.lookY += aim;
	if (held & KEY_DDOWN) in.lookY -= aim;
	if ((down & KEY_B) && !g_menuForInput)
		st.sneakOn = !st.sneakOn;
	in.sneak = st.sneakOn;
	in.togglePov = down & KEY_SELECT;
	in.povHeld = held & KEY_SELECT;
	// (GoldenEye's Look ahead too: the same pad)
	in.lookAhead = g_geLookAhead && !(held & KEY_A) && in.moveY > 0.0f && !(held & (KEY_DUP | KEY_DDOWN));
}

// Gyro aim (g_gyroAim): the console's turn rates into the input, degrees a second, scaled by the sensitivity.
// The sensor runs only while it is on; the resting offset is taken off and turns under kSoft a second softened
static bool s_gyroOn = false;

bool g_gyroCalibrate = false;      // Gyro aim set to a speed (Options): measure the gyroscope's offsets (GyroRest::calibrate)
int g_gyroCalNotice = 0;           // how the last one asked for went (1 took, -1 the console moved): Session says so

// The sensors off again: the HID module keeps them running for the console after the game has gone otherwise
void gyroStop()
{
	if (!s_gyroOn)
		return;
	HIDUSER_DisableGyroscope();
	HIDUSER_DisableAccelerometer();
	s_gyroOn = false;
}

static void gyroInput(PlayerInput& in)
{
	static float toDps = 0.0f;
	if ((g_gyroAim > 0) != s_gyroOn)
	{
		if (g_gyroAim > 0)
		{
			s_gyroOn = true;
			HIDUSER_EnableGyroscope();
			HIDUSER_EnableAccelerometer();
			if (R_FAILED(HIDUSER_GetGyroscopeRawToDpsCoefficient(&toDps)))
				toDps = 0.0f;
		}
		else
			gyroStop();
	}
	if (!s_gyroOn)
		return;
	const float kSoft = 1.0f;
	angularRate r;
	hidGyroRead(&r);
	float ax = gyroRawToDps(r.x, toDps), ay = gyroRawToDps(r.y, toDps), az = gyroRawToDps(r.z, toDps);
	// The sensor's resting offset taken off (GyroRest)
	static GyroRest rest;
	static u64 last = 0, logged = 0;
	static bool firstCal = true, asked = false;  // (once as the sensor starts: kept only if the console lay still)
	u64 now = osGetTime();
	float rate[3] = { ax, ay, az };
	if (g_gyroCalibrate || firstCal)
	{
		asked = g_gyroCalibrate;
		g_gyroCalibrate = firstCal = false;
		rest.calibrate();
	}
	// Gravity from the accelerometer, steadied over a few frames (GyroRest learns the up / down offset by it)
	static float grav[3] = { 0.0f, -512.0f, 0.0f };
	accelVector acc;
	hidAccelRead(&acc);
	if (acc.x || acc.y || acc.z)
	{
		const float a[3] = { (float)acc.x, (float)acc.y, (float)acc.z };
		for (int k = 0; k < 3; k++)
			grav[k] += (a[k] - grav[k]) * 0.1f;
	}
	float step = last ? fminf(0.1f, (now - last) / 1000.0f) : 1.0f / 30.0f;
	rest.gravity(grav, step);
	int cal = rest.update(rate, step);
	if (cal)
	{
		logf("gyro: calibration %s, offsets %.2f %.2f %.2f dps", cal > 0 ? "took" : "refused (the console moved)",
			rest.rest[0], rest.rest[1], rest.rest[2]);
		if (asked)
			g_gyroCalNotice = cal;
		asked = false;
	}
	last = now;
	// (the offsets learned, every 10 s: a view that drifts on the console shows here)
	if (now - logged >= 10000)
	{
		logged = now;
		logf("gyro: offsets %.2f %.2f %.2f dps, held still %.1f s, gravity turning %.1f dps, x off level %.2f", rest.rest[0],
			rest.rest[1], rest.rest[2], rest.still, rest.gTurn, rest.gLevel);
	}
	// (while the console turns, its axes and gravity go to the log twice a second: the signs are still to be read on
	// the device)
	static int logFrames = 0;
	if (++logFrames >= 30 && (fabsf(rate[0]) > 10.0f || fabsf(rate[1]) > 10.0f || fabsf(rate[2]) > 10.0f))
	{
		logFrames = 0;
		logf("gyro: x %.0f y %.0f z %.0f dps (raw %d %d %d, coefficient %.3f), gravity %.0f %.0f %.0f", rate[0], rate[1],
			rate[2], r.x, r.y, r.z, toDps, grav[0], grav[1], grav[2]);
	}
	// Left / right about the world's up, up / down about the console's left-right axis: player space
	float yaw, pitch;
	gyroPlayerSpace(rate, grav, yaw, pitch);
	in.gyroYaw = gyroSoften(yaw, kSoft) * g_gyroAim / 100.0f;
	in.gyroPitch = gyroSoften(pitch, kSoft) * g_gyroAim / 100.0f;
}

// Controls > Look: the C-stick's and the D-pad's look speed (the GoldenEye pad's are goldenEyeInput's), and up / down
// the other way round when Invert is on (gyro aim keeps its own: the console's own tilt)
float lookScale()
{
	return g_lookSpeed / 100.0f;
}

PlayerInput invertLook(PlayerInput in)
{
	if (g_invertY)
		in.lookY = -in.lookY;
	return in;
}

// The stylus layout's buttons: GoldenEye's (no ZL / ZR, which an Old 3DS lacks), with the stylus to look. The Circle
// Pad moves as the Skyrim layout's stick does (walks and sidesteps, pushed far runs: the stylus turns), A activates, R
// winds up and strikes, L casts, X readies or puts away the weapon, Y jumps (held: swims up, rises), B held sneaks,
// SELECT first / third person, the D-pad sidesteps (left / right) and looks up / down. A New 3DS's or a Circle Pad
// Pro's extras, never needed: the C-stick looks too, ZL held sneaks, ZR held rises (as the Skyrim layout's). The HUD's
// glass buttons are the same buttons under the stylus (Session::stylusButtons), but for B: on / off there
void stylusInput(PlayerInput& in, u32 held, u32 down)
{
	in.lookY += ((held & KEY_DUP) ? lookScale() : 0.0f) - ((held & KEY_DDOWN) ? lookScale() : 0.0f);
	in.moveX = fmaxf(-1.0f, fminf(1.0f, in.moveX + ((held & KEY_DRIGHT) ? 1.0f : 0.0f) - ((held & KEY_DLEFT) ? 1.0f : 0.0f)));
	in.activate = down & KEY_A;
	in.attack = held & KEY_R;
	in.cast = down & KEY_L;
	in.readyToggle = down & KEY_X;
	in.jump = down & KEY_Y;
	in.up = held & (KEY_Y | KEY_ZR);
	in.sneak = in.down = held & (KEY_B | KEY_ZL);
	in.togglePov = down & KEY_SELECT;
	in.povHeld = held & KEY_SELECT;
}

int stylusPadAt(int x, int y)
{
	if (!g_stylusButtons)
		return -1;
	// (2 pixels more round each: a stylus lands a little off)
	for (int i = 0; i < 4; i++)
	{
		float dx = x - kStylusPad[i][0], dy = y - kStylusPad[i][1];
		if (dx * dx + dy * dy <= (kStylusPadRadius + 2) * (kStylusPadRadius + 2))
			return i;
	}
	for (int i = 0; i < 2; i++)
	{
		const float* b = kStylusShoulder[i];
		if (x >= b[0] - 2 && x < b[0] + b[2] + 2 && y >= b[1] - 2 && y < b[1] + b[3] + 2)
			return STYLUS_PAD_L + i;
	}
	return -1;
}

// Stylus layouts: a slide on the bottom screen during play turns the view, as far as the stylus moves (Controls'
// stylus speed). A touch becomes a slide once it has gone farther than a tap may (kTapSlop) from where it came down,
// and turns from there by the whole way it came, so none of the start is lost; from then on until the stylus lifts
// it is the view's alone: no button under it lights or acts, wherever it goes. Above the HUD's button rows
// (kStylusTapTop) the screen only looks, but for the round buttons over the minimap (stylusPadAt): a touch there taps
// nothing even when it never moves, so setting the stylus down to aim can't open the map or show an effect. A touch that comes down while a menu is open stays the menu's (a slide in
// the inventory never turns the view when it closes). The stylus's way across is a turn about the world's up, up the
// screen a look up (Invert look turns that round)
void stylusLook(UiInput& ui, PlayerInput& in, bool inPlay)
{
	static bool down = false, looking = false, menuTouch = false, lookOnly = false;
	static int startX = 0, startY = 0, lastX = 0, lastY = 0;
	if (!stylusLayout())                 // (the other layouts: the touch screen is the HUD's and the menus' alone)
	{
		down = looking = menuTouch = lookOnly = false;
		return;
	}
	if (!ui.touching)
	{
		if (looking || lookOnly || (ui.tapped && inPlay && ui.tapY < kStylusTapTop
			&& stylusPadAt(ui.tapX, ui.tapY) < 0))
			ui.tapped = false;           // (a scripted run's TAP comes without a touch)
		down = looking = menuTouch = lookOnly = false;
		return;
	}
	if (!down)
	{
		down = true;
		menuTouch = !inPlay;
		lookOnly = !menuTouch && ui.touchY < kStylusTapTop && stylusPadAt(ui.touchX, ui.touchY) < 0;
		startX = lastX = ui.touchX;
		startY = lastY = ui.touchY;
	}
	if (menuTouch)
		return;
	if (lookOnly)
	{
		ui.touching = false;
		ui.dragDX = ui.dragDY = 0;
	}
	if (!inPlay)
	{
		if (looking)                     // (a menu opened under the slide: it stays the view's till the stylus lifts)
		{
			ui.touching = false;
			ui.dragDX = ui.dragDY = 0;
		}
		return;
	}
	int dx = ui.touchX - lastX, dy = ui.touchY - lastY;
	if (!looking && abs(ui.touchX - startX) + abs(ui.touchY - startY) > kTapSlop)
	{
		looking = true;
		dx = ui.touchX - startX;
		dy = ui.touchY - startY;
	}
	lastX = ui.touchX;
	lastY = ui.touchY;
	if (!looking)
		return;
	// (1.00x: 0.01 radians a pixel, the bottom screen's 320 pixels across a little over half way round; slower felt
	// sluggish on the console)
	const float perPixel = 0.01f * g_stylusSpeed / 100.0f;
	in.stylusYaw += dx * perPixel;
	in.stylusPitch += (g_invertY ? dy : -dy) * perPixel;
	ui.touching = false;
	ui.dragDX = ui.dragDY = 0;
}

// Four button layouts (Options > Controls; START the same in all), the stylus layout's in stylusInput:
//   Skyrim: R attack, L cast, X ready / put away the weapon, Y jump, B free (walk or run by the pad),
//     ZL sneak (down when levitating), ZR up when levitating, D-pad quick keys, SELECT first / third person
//   Classic (Morrowind on the Xbox): see classicInput
//   GoldenEye: see goldenEyeInput
PlayerInput readInput(u32 held, u32 down, u32 up, float dt)
{
	circlePosition cp, cs;
	hidCircleRead(&cp);
	hidCstickRead(&cs);
	PlayerInput in = {};
	// (both sticks past a round dead zone, rescaled from its edge: stickAxes)
	stickAxes(cp.dx, cp.dy, stickZone(), in.moveX, in.moveY);
	float cx, cy;
	stickAxes(cs.dx, cs.dy, stickZone(), cx, cy);
	in.lookX = cx * lookScale();
	in.lookY = cy * lookScale();
	in.quick = -1;
	gyroInput(in);
	// (an Old 3DS's Circle Pad Pro shows itself by being used: from then on the Classic layout is the full pad's)
	if (g_profile.slowCpu && !s_proSeen && ((held & (KEY_ZL | KEY_ZR)) || cx != 0.0f || cy != 0.0f))
	{
		s_proSeen = true;
		logf("input: Circle Pad Pro in use: the Classic layout reads its stick, ZL and ZR");
	}
	if (g_controlLayout == CONTROLS_GOLDENEYE)
	{
		static GoldenEyeState state;
		goldenEyeInput(state, in, in.moveX, in.moveY, held, down, up, dt);
		return invertLook(in);
	}
	if (stylusLayout())
	{
		stylusInput(in, held, down);
		return invertLook(in);
	}
	if (g_controlLayout == CONTROLS_SKYRIM)
	{
		if (down & KEY_DUP) in.quick = 0;
		if (down & KEY_DRIGHT) in.quick = 1;
		if (down & KEY_DDOWN) in.quick = 2;
		if (down & KEY_DLEFT) in.quick = 3;
		in.attack = held & KEY_R;
		in.cast = down & KEY_L;
		in.readyToggle = down & KEY_X;
		in.jump = down & KEY_Y;
		in.fast = held & KEY_B;
		in.togglePov = down & KEY_SELECT;
		in.povHeld = held & KEY_SELECT;
		in.up = held & KEY_ZR;
		in.down = held & KEY_ZL;
		in.sneak = held & KEY_ZL;
		return invertLook(in);
	}
	static ClassicState classic;
	bool oldPad = classicOldPad();
	if (oldPad)
		in.lookX = in.lookY = 0.0f;      // (no second stick: the pad turns, in classicInput)
	classicInput(classic, in, in.moveX, in.moveY, held, down, up, dt, oldPad);
	return invertLook(in);
}
