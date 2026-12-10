// The HUD: the top screen's overlay (bars, crosshair, notices), the bottom screen's quick strip, hit indicators
#include <algorithm>
#include "mwmechanics/magiceffects.hpp"
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "mwbase/session.hpp"
#include <cstdio>
#include "mwgui/windowmanagerimp.hpp"
#include "mwinput/inputmanagerimp.hpp"
#include "components/debug/debuglog.hpp"
#include <array>
#include <functional>
#include <sys/stat.h>
#include <tex3ds.h>
#include <citro2d.h>
#include <malloc.h>

void Session::addIndicator(const std::string& text, u32 rgb)
{
	if (!hitIndicators)
		return;
	// a random spot within 10% x 5% of the screen around the middle (the mod's OFFSET_RANGE)
	float ox = ((rand() % 1000) / 1000.0f - 0.5f) * 0.1f * 400.0f;
	float oy = ((rand() % 1000) / 1000.0f - 0.5f) * 0.05f * 240.0f;
	indicators.push_back({ text, rgb, 200.0f + ox, 110.0f + oy, 1.0f });
}

// Drawn with the HUD (the crosshair's depth); 0.1 of the screen's height a second upward, fading out
void Session::drawIndicators(float dt)
{
	for (size_t i = 0; i < indicators.size();)
	{
		Indicator& d = indicators[i];
		float alpha = fmaxf(0.0f, fminf(1.0f, d.timer));
		u32 col = C2D_Color32((d.rgb >> 16) & 255, (d.rgb >> 8) & 255, d.rgb & 255, (u8)(alpha * 255.0f));
		uiTextCentered(d.x + aimShift, d.y, 0.55f, col, d.text);
		d.y -= 0.1f * 240.0f * dt;
		d.timer -= dt;
		if (d.timer <= 0.0f)
			indicators.erase(indicators.begin() + i);
		else
			i++;
	}
}

// ---- top screen overlay

// The red wash when the player is hurt: a screen effect, drawn with the HUD hidden too (a test's HUD:off, OpenMW's hidden HUD
// still shows its own)
void Session::drawHurtFlash()
{
	if (hurtFlash <= 0.0f)
		return;
	// Red at the edges of the screen, fading to nothing toward the middle (OpenMW's hit overlay is a vignette too), not a
	// wash over all of it: four bands, each a quad of two triangles with the colour at its outer side only
	extern int g_uiDraws;
	const u32 edge = C2D_Color32(200, 0, 0, (u8)(hurtFlash * 110)), none = C2D_Color32(200, 0, 0, 0);
	auto quad = [&](float x, float y, float w, float h, u32 tl, u32 tr, u32 bl, u32 br) {
		g_uiDraws++;
		C2D_DrawTriangle(x, y, tl, x + w, y, tr, x, y + h, bl, 0.5f);
		C2D_DrawTriangle(x, y + h, bl, x + w, y, tr, x + w, y + h, br, 0.5f);
	};
	quad(0, 0, 400, 50, edge, edge, none, none);          // top
	quad(0, 190, 400, 50, none, none, edge, edge);        // bottom
	quad(0, 0, 70, 240, edge, none, edge, none);          // left
	quad(330, 0, 70, 240, none, edge, none, edge);        // right
}

// The werewolf's view: the fur at the screen's edges over the whole top screen, in first person (OpenMW's
// setWerewolfOverlay, shown with the first-person view), under every other mark. Part of the view, not the HUD: drawn
// with the HUD hidden too
void Session::drawWerewolfView()
{
	if (!w.stats.werewolf || thirdPerson)
		return;
	auto fur = w.game.art.hud.find("werewolf_overlay");
	if (fur != w.game.art.hud.end())
		uiArt(fur->second.file, fur->second.w, fur->second.h, 0, 0, 400, 240);
}

// With no weapon, a werewolf's weapon box shows the claw (OpenMW's unsetSelectedWeapon: tx_werewolf_hand); in their
// own form the 3DS's "Fist" stays
const char* Session::hudHandArt()
{
	if (!w.stats.werewolf)
		return nullptr;
	for (auto& it : w.inventory)
		if (it.equipped)
			if (const Object* o = w.game.object(it))
				if (o->recType == REC_WEAP)
					return nullptr;
	return w.game.art.hud.count("werewolf_hand") ? "werewolf_hand" : nullptr;
}

// How much of the view Blind takes, 0 to 100 (god mode sees through it: OpenMW's Player::update)
int Session::blindView()
{
	return testGod ? 0 : std::max(0, std::min(100, (int)w.effectTotal(EFF_BLIND)));
}

// The top middle of what is aimed at, on the top screen (OpenMW's RenderingManager::getScreenCoords: the middle of its
// box's top, through the view; off the screen or behind the eye, 0). Its box is the one the crosshair picks; a thing
// without one, its position
float Session::targetTopOnScreen(int ref)
{
	extern float g_worldFovY;
	const Ref& t = w.refs[ref];
	float p[3] = { t.pos[0], t.pos[1], t.pos[2] };
	if (t.hasBox)
	{
		p[0] = (t.boxMin[0] + t.boxMax[0]) * 0.5f;
		p[1] = (t.boxMin[1] + t.boxMax[1]) * 0.5f;
		p[2] = t.boxMax[2];
	}
	const RenderCamera& c = hudCam;
	float cp = cosf(c.pitch), sp = sinf(c.pitch), cy = cosf(c.yaw), sy = sinf(c.yaw);
	float f[3] = { sy * cp, cy * cp, sp }, r[3] = { cy, -sy, 0.0f }, u[3] = { -sy * sp, -cy * sp, cp };
	float d[3] = { p[0] - c.pos[0], p[1] - c.pos[1], p[2] - c.pos[2] };
	float depth = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
	if (depth <= 1.0f)
		return 0.0f;
	float tanV = tanf(C3D_AngleFromDegrees(g_worldFovY) * 0.5f), tanH = tanV * C3D_AspectRatioTop;
	float x = 0.5f + 0.5f * (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / (depth * tanH);
	float y = 0.5f - 0.5f * (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / (depth * tanV);
	return x < 0.0f || x > 1.0f || y < 0.0f || y > 1.0f ? 0.0f : y * 240.0f;
}

// The name of what is aimed at floats over it: the box's bottom 20 pixels above its top middle, held inside the
// screen's top (OpenMW's ToolTips::onFrame for the focus object). Under the crosshair it sat on a foe's chest and arms
// in a fight (issue 143)
float Session::targetPopupTop(int ref)
{
	float h = targetPopupLines(ref).size() * uiLineHeight(0.55f) + 4;
	return fmaxf(0.0f, targetTopOnScreen(ref) - h - 20.0f);
}

void Session::drawTop()
{
	const UiInput& in = uiIn();
	(void)in;
	drawWerewolfView();
	// Blind: black over the view by its points, nothing seen at 100 (OpenMW's Player::update: setBlindness, a black fader on
	// its FadeToBlack layer, over the world and under the HUD: the crosshair, labels and notices stay on top)
	if (int blind = blindView())
		uiRect(0, 0, 400, 240, C2D_Color32(0, 0, 0, (u8)(blind * 255 / 100)));
	// (aimShift: in 3D, the crosshair and the label sit at the depth of what's aimed at)
	float ax = aimShift;
	if (!indicators.empty())
	{
		// both eyes draw them; the time moves on once a frame (the left eye's pass)
		static u64 last = 0;
		u64 now = osGetTime();
		float dt = last && hudEye == 0 ? fminf(0.1f, (now - last) / 1000.0f) : 0.0f;
		if (hudEye == 0)
			last = now;
		drawIndicators(dt);
	}
	// (not while SELECT held turns the camera round the player: the middle of the view isn't where they aim, OpenMW's
	// preview mode shows no crosshair)
	if (!menuOpen() && !orbiting)
	{
		uiRect(199 + ax, 117, 3, 7, C2D_Color32(255, 255, 255, 150));
		uiRect(197 + ax, 119, 7, 3, C2D_Color32(255, 255, 255, 150));
	}
	if (target >= 0 && !menuOpen() && !orbiting)
	{
		// (a long name, "Hut Door - Ald-ruhn, Tiras Sadus: General Merchandise", wraps over lines inside the screen)
		std::vector<std::string> lines = targetPopupLines(target);
		float lh = uiLineHeight(0.55f), tw = 0.0f;
		for (auto& l : lines)
			tw = fmaxf(tw, uiTextWidth(l, 0.55f));
		float h = lines.size() * lh + 2, top = targetPopupTop(target);
		uiRect(200 + ax - tw / 2 - 6, top, tw + 12, h + 2, col::border);
		uiRect(200 + ax - tw / 2 - 5, top + 1, tw + 10, h, col::panel);
		for (size_t i = 0; i < lines.size(); i++)
			uiTextCentered(200 + ax, top + 2 + i * lh, 0.55f, w.shownOwned(target) ? col::health : col::text, lines[i]);
	}
	// Notices, each wrapped to the screen's width ("Release Identification has been removed from your inventory."
	// ran off it)
	float y = 4;
	notesRight = 0.0f;
	// (while a menu pauses the world, short of the "Paused" label in the top right corner)
	float notesW = worldPaused() ? 384 - uiTextWidth("Paused", 0.5f) - 16 : 384;
	for (auto& n : notes)
		for (auto& line : uiWrap(n.text, notesW, 0.5f))
		{
			float tw = uiTextWidth(line, 0.5f);
			uiRect(4, y, tw + 8, 16, C2D_Color32(0, 0, 0, 150));
			uiText(8, y, 0.5f, col::header, line);
			notesRight = fmaxf(notesRight, 8 + tw);
			y += 18;
		}
	bool enemyBar = enemyRef >= 0 && w.time < enemyUntil && w.active(enemyRef);
	if (w.time < subtitleUntil && !subtitle.empty())
	{
		std::vector<std::string> lines = uiWrap(subtitle, 380, 0.5f);
		float lh = uiLineHeight(0.5f);
		// (above the health bar of whoever was hit last while it shows: Dagoth Ur's long greeting in Akulakhan's
		// Chamber had its last line under it)
		float top = (enemyBar ? 219 : 236) - lines.size() * lh;
		uiRect(4, top - 2, 392, lines.size() * lh + 4, C2D_Color32(0, 0, 0, 220));   // the world barely shows through
		subtitleBottom = top + lines.size() * lh + 2;
		for (size_t i = 0; i < lines.size(); i++)
			uiTextCentered(200, top + i * lh, 0.5f, col::header, lines[i]);
	}
	// Sneaking and nobody has noticed: Morrowind's sneak eye by the crosshair
	if (hidden && !menuOpen())
	{
		auto eye = w.game.art.hud.find("sneak");
		if (eye == w.game.art.hud.end() || !uiArt(eye->second.file, eye->second.w, eye->second.h, 170, 158, 20, 20))
			uiTextCentered(200, 158, 0.45f, col::header, "(hidden)");
	}
	// Wind-up of a blow under the crosshair
	if (attackCharge >= 0.0f && !menuOpen())
	{
		uiRect(170, 150, 60, 5, C2D_Color32(0, 0, 0, 160));
		uiRect(170, 150, 60 * attackCharge, 5, col::header);
	}
	// Health of whoever was hit last
	if (enemyBar)
	{
		const Ref& e = w.refs[enemyRef];
		uiRect(150, 222, 100, 10, C2D_Color32(0, 0, 0, 170));
		uiRect(151, 223, 98 * fmaxf(0.0f, e.health) / fmaxf(1.0f, e.healthMax), 8, col::health);
	}
	drawHurtFlash();
	// The HUD's tapped active-effect icon: its tooltip for a few seconds, the world going on (OpenMW's is a hover)
	if (!menuOpen() && w.time < effectTipUntil && !effectTip.empty())
		for (size_t i = 0; i < effectTip.size(); i++)
			tip.emplace_back(effectTip[i], i == 0 ? col::header : col::text);
	// The selected item's or spell's tooltip
	if ((menuOpen() || w.time < effectTipUntil) && !tip.empty())
	{
		const float scale = 0.45f, lh = uiLineHeight(scale);
		float tw = 0.0f;
		for (auto& l : tip)
			tw = fmaxf(tw, uiTextWidth(l.first, l.second == col::header ? 0.52f : scale));
		tw = fminf(tw, 380.0f);
		float th = tip.size() * lh + 8, x = 200 - tw / 2 - 8, y = 120 - th / 2;
		uiRect(x - 1, y - 1, tw + 18, th + 2, col::border);
		uiRect(x, y, tw + 16, th, C2D_Color32(0, 0, 0, 215));
		for (size_t i = 0; i < tip.size(); i++)
			uiTextCentered(200, y + 4 + i * lh, tip[i].second == col::header ? 0.52f : scale, tip[i].second, tip[i].first);
	}
	// Character creation's box: a picture, or the vitals, centred and framed
	if (menuOpen() && topModal.kind != TopModal::NONE)
	{
		const float lh = uiLineHeight(0.5f);
		float bw, bh, pw = 0, ph = 0;
		if (topModal.kind == TopModal::ART && topModal.art.w > 0 && topModal.art.h > 0)
		{
			// (up to 240 x 150, its own proportions; a small picture is not blown up past twice its size)
			float s = fminf(fminf(240.0f / topModal.art.w, 150.0f / topModal.art.h), 2.0f);
			pw = topModal.art.w * s;
			ph = topModal.art.h * s;
			// (the frame is thick: words get room inside it)
			bw = fmaxf(pw + 24, fmaxf(uiTextWidth(topModal.title, 0.5f), uiTextWidth(topModal.caption, 0.5f)) + 40);
			bh = ph + 24 + (topModal.title.empty() ? 0 : lh + 4) + (topModal.caption.empty() ? 0 : lh + 4);
		}
		else
		{
			bw = topModal.attributes ? 288 : 248;
			bh = 3 * 24 + 24 + (topModal.title.empty() ? 0 : lh + 4) + (topModal.attributes ? 4 * lh + 10 : 0);
		}
		float bx = roundf(200 - bw / 2), by = roundf(120 - bh / 2), y = by + 12;
		uiRect(bx, by, bw, bh, C2D_Color32(0, 0, 0, 235));
		uiFrame(bx, by, bw, bh, "menu_thin_border", col::border);
		if (!topModal.title.empty())
		{
			uiTextCentered(200, y, 0.5f, col::header, topModal.title);
			y += lh + 4;
		}
		if (topModal.kind == TopModal::ART)
		{
			float px = roundf(200 - pw / 2);
			uiArt(topModal.art.file, topModal.art.w, topModal.art.h, px, y, pw, ph);
			// a frame of its own round the picture, as OpenMW's class and birthsign pictures have
			uiFrame(px - 2, y - 2, pw + 4, ph + 4, "menu_thin_border", col::border);
			y += ph + 4;
			if (!topModal.caption.empty())
				uiTextCentered(200, y, 0.5f, col::text, topModal.caption);
		}
		else
		{
			static const char* kName[3] = { "shealth", "smagic", "sfatigue" };
			static const char* kText[3] = { "Health", "Magicka", "Fatigue" };
			static const u32 kColor[3] = { C2D_Color32(190, 40, 30, 255), C2D_Color32(40, 70, 200, 255), C2D_Color32(30, 150, 50, 255) };
			for (int k = 0; k < 3; k++)
			{
				float ry = y + k * 24;
				uiText(bx + 12, ry + 3, 0.5f, col::header, w.game.gmstLabel(kName[k], kText[k]));
				uiBar(bx + 84, ry + 2, bw - 84 - 12, 16, topModal.vitals[k][1] > 0 ? (float)topModal.vitals[k][0] / topModal.vitals[k][1] : 0.0f, kColor[k]);
				// (centred in the bar as the HUD's are: from its top they ran out of its bottom)
				uiTextCentered(bx + 84 + (bw - 96) / 2, ry + 2 + 8 - uiLineHeight(0.42f) / 2, 0.42f, col::text,
					std::to_string(topModal.vitals[k][0]) + "/" + std::to_string(topModal.vitals[k][1]));
			}
			// the attributes, two columns of four (strength .. luck down the first)
			if (topModal.attributes)
			{
				float ay = y + 3 * 24 + 6;
				uiRect(bx + 12, ay - 4, bw - 24, 1, col::border);
				for (int i = 0; i < 8; i++)
				{
					float x = bx + 12 + (i / 4) * (bw - 24) / 2, ry = ay + (i % 4) * lh;
					uiText(x, ry, 0.5f, col::text, attrName(w, i));
					uiTextRight(x + (bw - 24) / 2 - 10, ry, 0.5f, col::header, std::to_string(w.stats.attributes[i]));
				}
			}
		}
	}
	// set by the bottom screen each frame; kept until both eyes have drawn it (clearing it after the first
	// pass left the tooltip in one eye only)
	if (hudEye == hudEyes - 1)
	{
		tip.clear();
		topModal = TopModal();
	}
	// A menu has stopped the world (both eyes draw it: it comes from the screen, not from a timer)
	if (worldPaused())
	{
		float pw = uiTextWidth("Paused", 0.5f);
		uiRect(396 - pw - 12, 4, pw + 10, 16, C2D_Color32(0, 0, 0, 150));
		uiTextRight(392, 4, 0.5f, col::header, "Paused");
	}
	// Breath under water: a bar that empties, then drowning
	if (breath >= 0.0f)
	{
		float full = w.game.gmstf("fholdbreathtime", 20.0f);
		uiRect(150, 8, 100, 8, C2D_Color32(0, 0, 0, 150));
		uiRect(151, 9, 98 * fmaxf(0.0f, breath) / fmaxf(1.0f, full), 6, C2D_Color32(120, 170, 230, 220));
		uiTextCentered(200, 18, 0.4f, breath > 0.0f ? col::text : col::health, breath > 0.0f ? w.game.gmstLabel("sbreath", "Breath") : "Drowning!");
	}
	if (fade > 0.0f)
		uiRect(0, 0, 400, 240, C2D_Color32(0, 0, 0, (u8)(fminf(fade, 1.0f) * 255)));
	if (wantName)
		uiTextCentered(200, 110, 0.6f, col::header, "Enter your name");
}

// The four quick keys as slots under the minimap (Up, Right, Down, Left), big enough to tap: the item's icon or the
// spell's first letters; a tap uses the slot as its D-pad press does (GoldenEye's D-pad moves: the taps are its quick keys)
void Session::drawQuickStrip()
{
	static const char* dirs[4] = { "U", "R", "D", "L" };
	const float kSlot = 26.0f;
	for (int k = 0; k < 4; k++)
	{
		float x = 190 + k * 30, y = 179;
		const std::string& q = w.stats.quickKeys[k];
		bool isSpell = q.compare(0, 6, "magic:") == 0 && q.compare(0, 11, "magic:item:") != 0;
		std::string id = q.compare(0, 4, "inv:") == 0 ? q.substr(4) : q.compare(0, 11, "magic:item:") == 0 ? q.substr(11)
			: q.compare(0, 6, "magic:") == 0 ? q.substr(6) : q;
		const Object* o = q.empty() || isSpell ? nullptr : w.game.object(id);
		uiRect(x, y, kSlot, kSlot, col::panel);
		if (!q.empty() && !(o && uiIcon(o->iconIx, x + 1, y + 1, kSlot - 2.0f)))
		{
			std::string name = isSpell ? (w.game.spells.count(id) ? w.game.spells[id].name : id) : o ? o->name.str() : id;
			uiTextCentered(x + kSlot / 2, y + kSlot / 2 - uiLineHeight(0.38f) / 2, 0.38f, isSpell ? col::link : col::textDim, name.substr(0, 3));
		}
		uiFrame(x, y, kSlot, kSlot);
		uiText(x + 2, y, 0.3f, col::textOver, dirs[k]);
		if (uiHit(x, y, kSlot, kSlot) && w.controlsEnabled && !playerDead)
			useQuickKey(k);
	}
}

// The stylus layout: glass buttons over the minimap, as the console's lie, doing what its buttons do (GoldenEye's:
// stylusInput): round A activates, X readies the weapon, Y jumps (held: swims up), B sneaks on / off (lit while on: the
// console's B is held); the boxes L casts, R winds up while held and strikes when let go. A tap acts on the next frame (stylusButtons). Each
// fades while it can do nothing (no target, no spell, fighting or jumping turned off by a script); the rest of the
// screen above the button rows only looks (stylusLook)
void Session::drawStylusButtons()
{
	bool can = w.controlsEnabled && !playerDead, fight = can && w.fightingEnabled;
	static const char* kLabels[STYLUS_PAD_COUNT] = { "A", "B", "X", "Y", "L", "R" };
	bool enabled[STYLUS_PAD_COUNT] = { can && target >= 0, can, fight, can && w.jumpingEnabled,
		fight && !w.stats.selectedSpell.empty(), fight };
	static const int kBits[STYLUS_PAD_COUNT] = { STYLUS_USE, 0, STYLUS_READY, STYLUS_JUMP, STYLUS_CAST, 0 };
	const UiInput& in = uiIn();
	int pressed = in.touching ? stylusPadAt(in.touchX, in.touchY) : -1;
	for (int i = 0; i < STYLUS_PAD_COUNT; i++)
	{
		int look = !enabled[i] ? -1 : (i == pressed || (i == STYLUS_PAD_B && stylusSneakOn)) ? 1 : 0;
		float x, y;
		if (i < STYLUS_PAD_L)
		{
			x = kStylusPad[i][0];
			y = kStylusPad[i][1];
			uiGlassDisc(x, y, kStylusPadRadius, look);
		}
		else
		{
			const float* b = kStylusShoulder[i - STYLUS_PAD_L];
			uiGlassBox(b[0], b[1], b[2], b[3], look);
			x = b[0] + b[2] / 2;
			y = b[1] + b[3] / 2;
		}
		// (engraved: the letter a see-through shade cut into the glass, a faint light edge under it)
		// (centred on the capital itself: the line's height has room under it for descenders, a letter's width room after
		// it for the next)
		float s = i < STYLUS_PAD_L ? 0.5f : 0.45f, ty = y - uiLineHeight(s) / 2 - 1, tx = x - 0.5f;
		uiTextCentered(tx, ty + 1, s, C2D_Color32(255, 255, 255, look < 0 ? 40 : 110), kLabels[i]);
		uiTextCentered(tx, ty, s, C2D_Color32(16, 20, 28, look < 0 ? 80 : look > 0 ? 240 : 205), kLabels[i]);
		if (!enabled[i] || !in.tapped || stylusPadAt(in.tapX, in.tapY) != i)
			continue;
		if (i == STYLUS_PAD_B)
			stylusSneakOn = !stylusSneakOn;
		else
			stylusTaps |= kBits[i];
	}
	if (pressed == STYLUS_PAD_Y && enabled[STYLUS_PAD_Y])
		stylusJumpHeld = true;
	if (pressed == STYLUS_PAD_R && enabled[STYLUS_PAD_R])
		stylusAttackHeld = true;
}

// The active effects the HUD shows an icon for: spells, potions, blessings, and abilities and worn constant effects
// (the fortifies folded into the stats too: OpenMW lists every active effect), the same effect once
std::vector<ActiveEffect> Session::hudEffects()
{
	std::vector<ActiveEffect> shown;
	auto add = [&](const ActiveEffect& e, float remaining) {
		for (auto& sh : shown)
			if (sh.effect == e.effect && sh.attribute == e.attribute && sh.skill == e.skill)
			{
				sh.magnitude += e.magnitude;
				sh.remaining = fmaxf(sh.remaining, remaining);
				return;
			}
		ActiveEffect one;
		one.effect = e.effect;
		one.attribute = e.attribute;
		one.skill = e.skill;
		one.magnitude = e.magnitude;
		one.remaining = remaining;
		one.source = e.source;
		shown.push_back(one);
	};
	for (auto& e : w.effects)
		add(e, e.remaining);
	for (auto& e : w.abilitiesShown)
		add(e, 1e9f);
	return shown;
}

// The three bars as they are drawn: each one's two numbers and its fill in pixels (the bar is 172 wide inside its frame)
void Session::hudBars(int* out)
{
	const PlayerStats& s = w.stats;
	float cur[3] = { s.health, s.magicka, s.fatigue }, max[3] = { s.healthMax, s.magickaMax, s.fatigueMax };
	for (int i = 0; i < 3; i++)
	{
		out[i * 3] = (int)cur[i];
		out[i * 3 + 1] = (int)max[i];
		out[i * 3 + 2] = max[i] > 0 ? std::max(0, (int)floorf(172.0f * fminf(cur[i] / max[i], 1.0f) + 0.5f)) : 0;
	}
}

// What the HUD shows besides its bars and its minimap, as one number: its picture is kept on the bottom screen and
// drawn whole again only when this changes (drawHudKept). Everything drawHud's HUD_REST parts read belongs here; a
// whole draw now and then checks that nothing was left out. aim: the same for its HUD_AIM part, the line that says what
// A does to what is aimed at and the attack hint under it
u32 Session::hudKey(bool aim)
{
	u32 h = 2166136261u;
	auto bytes = [&](const void* p, size_t n) {
		const u8* b = (const u8*)p;
		for (size_t i = 0; i < n; i++)
			h = (h ^ b[i]) * 16777619u;
	};
	auto num = [&](int v) { bytes(&v, sizeof(v)); };
	auto text = [&](const char* t) {
		size_t n = strlen(t);
		bytes(t, n);
		num((int)n);
	};
	const PlayerStats& s = w.stats;
	if (aim)
	{
		num(target);
		if (target >= 0)
			text(targetPromptText(target).c_str());
		num(w.fightingEnabled);
		num(g_controlLayout);
		text(s.selectedSpell.c_str());
		// (the Classic layout's hint: R casts while magic is up; shorter beside an Old 3DS's Rest button)
		num(spellReadied);
		num(classicOld());
		return h;
	}
	// the header: the name, the race, the class
	text(s.name.c_str());
	text(s.race.c_str());
	text(s.cls.c_str());
	text(s.customClass.name.c_str());
	// the weapon box (what is worn: the weapon is one of them; a werewolf's claw) and the spell
	num(s.werewolf);
	for (auto& it : w.inventory)
		if (it.equipped)
			text(it.id.c_str());
	text(s.selectedSpell.c_str());
	// the active effects' icons
	for (auto& e : w.effects)
	{
		num(e.effect);
		num(e.attribute);
		num(e.skill);
	}
	num(-1);
	for (auto& e : w.abilitiesShown)
	{
		num(e.effect);
		num(e.attribute);
		num(e.skill);
	}
	// the notices, and in the stylus layout the lines the prompt took last (the notices end a line sooner above two)
	for (auto& n : notes)
		text(n.text.c_str());
	num(stylusLayout() ? promptRows : 0);
	// the layout: the stylus's rule and buttons
	num(g_controlLayout);
	num(g_stylusButtons);
	for (auto& q : s.quickKeys)
		text(q.c_str());
	// the place under the minimap, the date and the hour
	text(w.current >= 0 ? w.cells[w.current].name.c_str() : "");
	GameDate d = w.date();
	num(d.day);
	num(d.month);
	num((int)d.hour);
	// the menu buttons that can be used
	num((int)w.menusEnabled);
	num(w.journal.empty());
	num(w.game.chargen);
	num(w.game.map.file.empty());
	// (the Classic layout's Rest button on an Old 3DS, and whether it can be used)
	num(classicOld());
	num(classicOld() && restEnabled());
	return h;
}

// The HUD on the bottom screen, its picture kept between frames: the target is not cleared, so what was drawn stays,
// and a frame draws only what changed. The minimap's square every time (the player moves on it; a few pieces), the
// bars when a number or a fill moved, the whole HUD when the rest changed (hudKey), while a finger is on the screen
// (the buttons light under it and read the tap as they draw) and once after it lifts, when the picture is gone (a
// menu, a loading screen: uiClearBottom), when a picture or an icon had no texture yet, with the stylus layout's glass
// buttons (they lie over the minimap), and on a frame the PC build saves (it draws those alone). Drawn whole it was
// about 330 pieces, 5 ms of an Old 3DS's frame, every third frame.
// A whole draw with nothing changed checks the key (one is made every so often for that): the widgets' draws are
// summed (uiSum), and a sum unlike the last whole draw's means the HUD shows something hudKey doesn't watch. The picture
// is right again from that draw on, and the log says so
void Session::drawHudKept(C3D_RenderTarget* bottom, bool touched, bool saved)
{
	const u32 kBack = C2D_Color32(10, 8, 6, 255);
	const int kCheckEvery = autotest ? 8 : 64;     // HUD frames (a test run checks more often: it is what the checks are for)
	u32 key = hudKey(), aimKey = hudKey(true);
	int bars[9];
	hudBars(bars);
	bool glass = stylusLayout() && g_stylusButtons;
	// (the picture is there, drawn with no finger on it, and what it shows is the same: a whole draw now must match it)
	bool same = uiHudKept() && key == hudKeyDrawn && !touched && !hudTouchDrawn && !glass;
	// The aim line alone is drawn over its own place, but for the stylus layout (its rule crosses that place, and the
	// line's height moves the notices) and while a notice shows (its last line can reach into it): whole then
	bool aimAlone = !stylusLayout() && notes.empty();
	if (!same || saved || (aimKey != hudAimDrawn && !aimAlone) || ++hudSinceWhole >= kCheckEvery)
	{
		uiClearBottom(bottom, kBack);
		C2D_SceneBegin(bottom);
		int misses = uiMisses();
		uiSumStart();
		drawHud(HUD_ALL);
		u32 sum = uiSumEnd();
		bool missed = uiMisses() != misses;
		if (same && !missed && sum != hudSumDrawn)
			monitorOnce("hudkey", "the HUD drew something else with nothing it watches changed (Session::hudKey): %s",
				w.cellName().c_str());
		hudKeyDrawn = key;
		hudAimDrawn = aimKey;
		hudSumDrawn = sum;
		hudTouchDrawn = touched;
		hudSinceWhole = 0;
		memcpy(hudBarsDrawn, bars, sizeof(bars));
		// (a picture or an icon that had no texture is tried again on the next HUD frame, as it always was)
		uiHudKeep(!missed);
		hudWholeDraws++;
		return;
	}
	C2D_SceneBegin(bottom);
	int parts = HUD_MAP;
	if (memcmp(hudBarsDrawn, bars, sizeof(bars)) != 0)
	{
		// (the bars' place: the three of them and the gaps between)
		uiRect(6, 27, 174, 42, kBack);
		memcpy(hudBarsDrawn, bars, sizeof(bars));
		parts |= HUD_BARS;
	}
	if (aimKey != hudAimDrawn)
	{
		// (the aim line's place: from under the notices to the menu buttons, left of the quick keys)
		uiRect(0, 164, 188, 43, kBack);
		hudAimDrawn = aimKey;
		parts |= HUD_AIM;
	}
	drawHud(parts);
	hudPartDraws++;
}

// parts: HUD_ALL, or the parts drawn over the kept picture (drawHudKept). Each part paints all of its own place: the
// bars theirs, the minimap's square the map, then the bounty and the frame rate over it; nothing of the rest lies there
void Session::drawHud(int parts)
{
	// (only the rest is summed for drawHudKept's check: the bars and the map change by themselves)
	auto part = [&](int p) {
		uiSum(p == HUD_REST);
		return (parts & p) != 0;
	};
	const PlayerStats& s = w.stats;
	bool stylus = stylusLayout();
	if (part(HUD_REST))
	{
		std::string sub;
		for (auto& r : w.game.races)
			if (lower(r.id) == lower(s.race))
				sub = r.name;
		if (const ClassDef* c = w.playerClass())
			sub += " " + c->name;
		header(s.name, sub);
	}

	// Health, magicka, fatigue (Morrowind's colours), the numbers inside the bars
	if (part(HUD_BARS))
	{
		float cur[3] = { s.health, s.magicka, s.fatigue }, max[3] = { s.healthMax, s.magickaMax, s.fatigueMax };
		u32 colors[3] = { col::health, col::magicka, col::fatigue };
		for (int i = 0; i < 3; i++)
		{
			float y = 27 + i * 15;
			uiBar(6, y, 174, 12, max[i] > 0 ? cur[i] / max[i] : 0, colors[i]);
			char buf[32];
			snprintf(buf, sizeof(buf), "%d/%d", (int)cur[i], (int)max[i]);
			uiTextCentered(93, y + 6 - uiLineHeight(0.36f) / 2, 0.36f, col::textPressed, buf);
		}
	}

	if (part(HUD_REST))
	{
		// Weapon and spell, as the boxes by Morrowind's bars
		const InventoryItem* weapon = nullptr;
		for (auto& it : w.inventory)
			if (it.equipped)
				if (const Object* o = w.game.object(it))
					if (o->recType == REC_WEAP)
						weapon = &it;
		const Object* wo = weapon ? w.game.object(*weapon) : nullptr;
		float by = 75;
		uiRect(6, by, 36, 36, col::panel);
		if (const char* hand = wo ? nullptr : hudHandArt())
		{
			const auto& art = w.game.art.hud.find(hand)->second;
			uiArt(art.file, art.w, art.h, 8, by + 2, 32, 32);
		}
		else if (!(wo && uiIcon(wo->iconIx, 8, by + 2)))
			uiTextCentered(24, by + 18 - uiLineHeight(0.36f) / 2, 0.36f, col::textDim, wo ? wo->name.str().substr(0, 3) : "Fist");
		uiFrame(6, by, 36, 36);
		uiText(48, by + 1, 0.42f, col::text, wo ? wo->name.str() : w.game.gmstLabel("sskillhandtohand", "Hand-to-hand"));
		std::string spell = s.selectedSpell.empty() ? "" : w.game.spells[s.selectedSpell].name;
		uiText(48, by + 18, 0.42f, spell.empty() ? col::textDim : col::link, spell.empty() ? "No spell" : spell);

		// The active effects as Morrowind's HUD shows them (hudEffects); a tap shows what it is, how strong and for how
		// long (OpenMW's tooltip on hover)
		std::vector<ActiveEffect> shown = hudEffects();
		hudEffectIcons = 0;
		for (size_t k = 0; k < shown.size() && k < 10; k++)
		{
			auto me = w.game.magicEffects.find(shown[k].effect);
			float ix = 6 + k * 17;
			if (me == w.game.magicEffects.end() || me->second.iconIx < 0 || !uiIcon(me->second.iconIx, ix, 114, 15.0f))
				continue;
			hudEffectIcons++;
			if (uiHit(ix, 114, 16, 16))
			{
				const ActiveEffect& sh = shown[k];
				int flags = me->second.flags;
				std::string line = effectLabel(sh.effect, sh.skill, sh.attribute);
				if (!(flags & 0x8))
					line += " " + std::to_string((int)roundf(sh.magnitude)) + " pts";
				std::string left = sh.remaining > 1e8f ? "Constant" : sh.remaining >= 120.0f
					? std::to_string((int)(sh.remaining / 60.0f)) + " min left" : std::to_string((int)ceilf(sh.remaining)) + " s left";
				effectTip = { line, left + " (" + sh.source + ")" };
				effectTipUntil = w.time + 3.0f;
				playSound(-1, "Menu Click");
			}
		}

		// Messages (the stylus layout: a line fewer under a two-line prompt, which ends above its zone's rule)
		float y = 133, last = stylus && promptRows > 1 ? 152 : 164;
		for (auto& n : notes)
		{
			for (auto& line : uiWrap(n.text, 174, 0.42f))
			{
				if (y > last)
					break;
				uiText(6, y, 0.42f, col::text, line);
				y += uiLineHeight(0.42f);
			}
		}
	}

	// Minimap: tap it for the map (not in the stylus layout: the stylus looks there, and taps its round buttons)
	if (part(HUD_MAP))
	{
		bool mapOk = !w.game.map.file.empty() && ((w.menusEnabled & MENU_MAP) || !w.game.chargen);
		drawMapView(186, 26, 128, 128, 1.0f, false, w.current >= 0 && w.cells[w.current].interior);
		if (mapOk && !stylus && uiHit(186, 26, 128, 128))
			openScreen(SCR_MAP);
	}
	if (part(HUD_REST))
	{
		std::string here = w.game.cellLabel(w.cellName());
		hudCaption = here.size() > 26 ? here.substr(0, 25) + "..." : here;
		uiTextCentered(250, 155, 0.38f, col::textDim, hudCaption);
		if (stylus)
		{
			// The rule between the stylus's zone (above: it looks, but for the round buttons) and the buttons that tap
			uiRect(4, kStylusTapTop - 1, 312, 1, col::border);
			if (g_stylusButtons)
				drawStylusButtons();
		}
	}
	if (part(HUD_AIM))
	{
		if (target >= 0)
		{
			// two lines for a long name, a little smaller and higher, and the attack hint below them moves down
			float s = 0.45f;
			std::vector<std::string> use = targetPromptLines(target, &s);
			promptRows = (int)use.size();
			float lh = uiLineHeight(s);
			float top = stylus ? kStylusTapTop - 1 - use.size() * lh : use.size() > 1 ? 166 : 172;
			// (its name alone, dim, where A does nothing to it: a sign)
			u32 c = activationOffered(target) ? col::link : col::textDim;
			for (size_t i = 0; i < use.size(); i++)
				uiText(6, top + i * lh, s, c, use[i]);
		}
		else
			promptRows = 1;
		if (w.fightingEnabled)
		{
			// (GoldenEye and the stylus layout: the Skyrim layout's buttons. Classic: R strikes, or casts while magic is up)
			bool classic = g_controlLayout == CONTROLS_CLASSIC;
			const std::string spellName = w.stats.selectedSpell.empty() ? "" : w.game.spells[w.stats.selectedSpell].name;
			std::string hint = spellName.empty() ? "R: attack (hold to wind up)" : classic && spellReadied ? "R: cast " + spellName
				: classic ? "R: attack   Y: magic" : "R: attack   L: cast " + spellName;
			// Leave the quick key strip (from x 190) clear, and the Rest button of the Classic layout on an Old 3DS (from x 132)
			float room = g_controlLayout == CONTROLS_GOLDENEYE || classicOld() ? 122.0f : 180.0f;
			while (hint.size() > 3 && uiTextWidth(hint, 0.38f) > room)
				hint = hint.substr(0, hint.size() - 4) + "...";
			uiText(6, promptRows > 1 ? 192 : 190, 0.38f, col::textDim, hint);
		}
	}
	if (part(HUD_REST))
	{
		drawQuickStrip();
		uiTextCentered(250, 166, 0.36f, col::textDim, dateText());
		// The Classic layout on an Old 3DS: SELECT is the view's there, so the rest menu is a button here
		if (classicOld() && uiButton(132, 181, 52, 24, "Rest", false, restEnabled()))
			openRest(false);
	}
	// the bounty on the minimap's foot, the frame rate in its top corner (the strip took their place)
	if (part(HUD_MAP))
	{
		if (w.bounty > 0)
		{
			std::string b = w.game.gmstLabel("sbounty", "Bounty") + " " + std::to_string(w.bounty);
			uiRect(312 - uiTextWidth(b, 0.4f) - 4, 140, uiTextWidth(b, 0.4f) + 4, 13, C2D_Color32(0, 0, 0, 170));
			uiTextRight(311, 140, 0.4f, col::health, b);
		}
		char perf[64];
		snprintf(perf, sizeof(perf), "%.0f fps", fps);
		uiTextRight(stylus && g_stylusButtons ? 270 : 312, 27, 0.34f, col::textDim, perf);   // (beside the stylus's R)
	}
	if (part(HUD_REST))
	{
		bool inv = w.menusEnabled & MENU_INVENTORY, stats = w.menusEnabled & MENU_STATS;
		if (uiButton(2, 208, 51, 28, "Items", false, inv))
			openScreen(SCR_INVENTORY);
		if (uiButton(55, 208, 51, 28, w.game.gmstLabel("smagicmenu", "Magic"), false, (w.menusEnabled & MENU_MAGIC) || !w.game.chargen))
			openScreen(SCR_MAGIC);
		if (uiButton(108, 208, 51, 28, w.game.gmstLabel("sjournal", "Journal"), false, !w.journal.empty()))
			openScreen(SCR_JOURNAL);
		if (uiButton(161, 208, 51, 28, w.game.gmstLabel("smap", "Map"), false, !w.game.map.file.empty() && ((w.menusEnabled & MENU_MAP) || !w.game.chargen)))
			openScreen(SCR_MAP);
		if (uiButton(214, 208, 51, 28, w.game.gmstLabel("sstats", "Stats"), false, stats))
			openScreen(SCR_STATS);
		if (uiButton(267, 208, 51, 28, "Saves", false, !wantName))
		{
			saveList = savesList(dataDir);
			openScreen(SCR_SAVES);
		}
	}
	uiSum(false);
}

// fades back to clear after travel; scripts can hold it (FadeOut) or bring it back slowly (FadeIn)
void Session::updateFadeAndNotes(float dt)
{
	if (fade > fadeTarget)
		fade = fmaxf(fadeTarget, fade - dt * fadeRate);
	else if (fade < fadeTarget)
		fade = fminf(fadeTarget, fade + dt * fadeRate);
	if (fade == fadeTarget && fadeTarget == 0.0f)
		fadeRate = 2.5f;
	for (size_t i = 0; i < notes.size();)
		if (w.time > notes[i].until)
			notes.erase(notes.begin() + i);
		else
			i++;
}
