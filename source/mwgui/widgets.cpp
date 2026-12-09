#include "mwgui/widgets.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "platform/linear.hpp"
#include "components/debug/debuglog.hpp"

// 2D draws since the counter was last read (main.cpp compares the two eyes' HUD passes)
int g_uiDraws = 0;
// ... and the pieces the HUD drew on the bottom screen since the start (EXPECT:hudpieces: what its upkeep costs)
int g_hudPieces = 0;

// Plain palette until a theme brings Morrowind.ini's
namespace col
{
	u32 panel = C2D_Color32(0, 0, 0, 225);
	u32 panelLight = C2D_Color32(22, 17, 11, 235);
	u32 border = C2D_Color32(136, 110, 64, 255);
	u32 text = C2D_Color32(202, 165, 96, 255);
	u32 textOver = C2D_Color32(223, 201, 159, 255);
	u32 textPressed = C2D_Color32(243, 237, 221, 255);
	u32 textDim = C2D_Color32(140, 118, 76, 255);
	u32 header = C2D_Color32(223, 201, 159, 255);
	u32 link = C2D_Color32(112, 126, 207, 255);
	u32 select = C2D_Color32(58, 45, 26, 255);
	u32 health = C2D_Color32(200, 60, 30, 255);
	u32 magicka = C2D_Color32(53, 69, 159, 255);
	u32 fatigue = C2D_Color32(0, 150, 60, 255);
	u32 count = C2D_Color32(223, 201, 159, 255);
	u32 black = C2D_Color32(0, 0, 0, 255);
}

static std::string s_artDir;              // data folder of the pictures (uiArt)
static C2D_TextBuf s_buf;
static UiInput s_in;
static float s_lineFeed = 30.0f;
static u32 s_frame = 0;

// Theme textures: the font and frame atlas stay loaded, icon pages load on demand
static UiThemeDef s_def;
static bool s_fontOn = false, s_atlasOn = false;
static C3D_Tex s_fontTex, s_atlasTex;
static UiGlyph s_ascii[256];
static bool s_asciiHas[256];
struct IconPage { C3D_Tex tex; bool loaded = false; u32 failedAt = 0, used = 0; };
static std::vector<IconPage> s_iconPages;
static std::string s_dataDir;
int g_uiIconMisses = 0;                 // icons not drawn, their page not in memory (EXPECT:iconmisses)
static const int kMaxIconPages = 8;     // loaded at once (128 KB each); unused ones go first

static std::unordered_map<std::string, std::vector<std::string>> s_wrapCache;

// The HUD kept on the bottom screen (widgets.hpp): whether its picture is still there, the sum of what the widgets
// draw while it asks, and the pictures and icons that had no texture to draw from
static bool s_hudKept = false;
static bool s_sumOn = false;
static u32 s_sum = 0;
static int s_misses = 0;

void uiClearBottom(C3D_RenderTarget* bottom, u32 color)
{
	s_hudKept = false;
	C2D_TargetClear(bottom, color);
}

bool uiHudKept() { return s_hudKept; }
void uiHudKeep(bool kept) { s_hudKept = kept; }
int uiMisses() { return s_misses; }

void uiSumStart()
{
	s_sum = 2166136261u;
	s_sumOn = false;
}

void uiSum(bool on) { s_sumOn = on; }

u32 uiSumEnd()
{
	s_sumOn = false;
	return s_sum;
}

static void sumBytes(const void* p, size_t n)
{
	const u8* b = (const u8*)p;
	for (size_t i = 0; i < n; i++)
		s_sum = (s_sum ^ b[i]) * 16777619u;
}

// One draw: what it shows (a text, a picture's name, a piece's place in its sheet), where, how big, which colour
static void sumDraw(const void* what, size_t n, float a, float b, float c, float d, u32 e)
{
	if (!s_sumOn)
		return;
	float f[4] = { a, b, c, d };
	sumBytes(what, n);
	sumBytes(f, sizeof(f));
	sumBytes(&e, sizeof(e));
}

void uiInit()
{
	fontEnsureMapped();
	s_buf = C2D_TextBufNew(8192);
	s_lineFeed = fontGetInfo(nullptr)->lineFeed;
}

void uiExit()
{
	uiFreeTheme();
	C2D_TextBufDelete(s_buf);
}

// The buttons drawn this frame and the last (their labels: tests ask what a screen offers)
static std::vector<std::string> s_buttons, s_lastButtons;

const std::vector<std::string>& uiLastButtons()
{
	return s_lastButtons;
}

// A direction held in a menu presses again by itself (a console's key repeat): first after kRepeatDelay, then every
// kRepeatEvery, every kRepeatEveryFast once held kRepeatFastAfter (a hundred rows in about four and a half seconds).
// The Circle Pad's directions count as the D-pad's (KEY_UP is both). A new press starts the wait again
static const float kRepeatDelay = 0.35f, kRepeatEvery = 0.07f, kRepeatEveryFast = 0.035f, kRepeatFastAfter = 1.5f;
static const u32 kRepeatKeys[4] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT };
static float s_heldFor[4], s_repeatAt[4];
static u32 s_repeated = 0;

static void keyRepeat()
{
	s_repeated = 0;
	for (int k = 0; k < 4; k++)
	{
		u32 key = kRepeatKeys[k];
		if (!s_in.repeat || !(s_in.held & key) || (s_in.down & key))
		{
			s_heldFor[k] = 0.0f;
			s_repeatAt[k] = kRepeatDelay;
			continue;
		}
		s_heldFor[k] += s_in.dt;
		if (s_heldFor[k] < s_repeatAt[k])
			continue;
		s_repeated |= key;
		// (one press a frame at most: a slow frame doesn't save up presses to jump with)
		s_repeatAt[k] = fmaxf(s_repeatAt[k] + (s_heldFor[k] < kRepeatFastAfter ? kRepeatEvery : kRepeatEveryFast), s_heldFor[k]);
	}
	s_in.down |= s_repeated;
}

u32 uiRepeated()
{
	return s_repeated & s_in.down;
}

void uiBeginFrame(const UiInput& in)
{
	s_in = in;
	keyRepeat();
	s_frame++;
	C2D_TextBufClear(s_buf);
	s_lastButtons.swap(s_buttons);
	s_buttons.clear();
}

static bool loadTex(const std::string& path, C3D_Tex* tex, GPU_TEXTURE_FILTER_PARAM filter, bool vram = false)
{
	if (!texImportFile(tex, path.c_str()))
		return false;
	if (vram)
		texToVramLater(tex);
	C3D_TexSetFilter(tex, filter, filter);
	C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	return true;
}

static u32 s_fontSum = 0, s_atlasSum = 0;      // uiCheckTheme: the font's and frames' texels as loaded
struct ArtTex { C3D_Tex tex; bool ok; u64 lastUse; u32 triedAt; };
static std::unordered_map<std::string, ArtTex*> s_art;

// Pictures not drawn for a few seconds give their linear memory back (a picture is read again when next shown).
// Kept for ever they added up: every load screen shows a random splash, and a few rounds of travel had them all in
// memory, a megabyte or more the cells' textures then lacked (on an Old 3DS's 22 MB above all)
static void artEvict(u64 now)
{
	for (auto it = s_art.begin(); it != s_art.end();)
		if (now - it->second->lastUse > 3000)
		{
			if (it->second->ok)
				deferredTexDelete(&it->second->tex);
			delete it->second;
			it = s_art.erase(it);
		}
		else
			++it;
}

void uiArtDir(const char* dataDir)
{
	s_artDir = dataDir;
}

bool uiArt(const std::string& file, int w, int h, float x, float y, float dw, float dh)
{
	u64 now = osGetTime();
	auto it = s_art.find(file);
	ArtTex* a;
	if (it == s_art.end())
	{
		artEvict(now);
		a = new ArtTex();
		a->ok = loadTex(s_artDir + "/" + file, &a->tex, GPU_LINEAR);
		a->triedAt = s_frame;
		s_art[file] = a;
	}
	else
	{
		a = it->second;
		// (a picture that couldn't load, linear memory full, is tried again every 60 frames while it is shown: a book's
		// pages stayed bare as long as it was open)
		if (!a->ok && s_frame - a->triedAt >= 60)
		{
			a->ok = loadTex(s_artDir + "/" + file, &a->tex, GPU_LINEAR);
			a->triedAt = s_frame;
		}
	}
	a->lastUse = now;
	s_misses += !a->ok;
	sumDraw(file.data(), file.size(), x, y, dw, dh, a->ok);
	if (!a->ok || w <= 0 || h <= 0)
		return false;
	Tex3DS_SubTexture sub = { (u16)w, (u16)h, 0.0f, 1.0f, (float)w / a->tex.width, 1.0f - (float)h / a->tex.height };
	C2D_Image img = { &a->tex, &sub };
	g_uiDraws++;
	C2D_DrawImageAt(img, x, y, 0.5f, nullptr, dw > 0 ? dw / w : 1.0f, dh > 0 ? dh / h : 1.0f);
	return true;
}

// Once a second from main: pictures not shown for a few seconds go (they went only when another picture first loaded,
// so the last load screen's splash and the title picture sat in linear memory through play)
void uiArtIdle()
{
	artEvict(osGetTime());
}

// The item icon pages let go when the last menu closes (up to a megabyte of linear memory that only menus draw from;
// the next menu reads its pages again, as the first one did)
void uiIconsRelease()
{
	for (auto& p : s_iconPages)
		if (p.loaded)
		{
			deferredTexDelete(&p.tex);
			p.loaded = false;
		}
}

void uiArtFree()
{
	LinearGuard guard;
	for (auto& a : s_art)
	{
		if (a.second->ok)
			C3D_TexDelete(&a.second->tex);
		delete a.second;
	}
	s_art.clear();
}

static u32 themeColor(const char* key, u32 fallback)
{
	auto it = s_def.colors.find(key);
	return it != s_def.colors.end() ? it->second : fallback;
}

void uiFreeTheme()
{
	LinearGuard guard;
	if (s_fontOn)
		C3D_TexDelete(&s_fontTex);
	if (s_atlasOn)
		C3D_TexDelete(&s_atlasTex);
	for (auto& p : s_iconPages)
		if (p.loaded)
			C3D_TexDelete(&p.tex);
	s_iconPages.clear();
	s_fontOn = s_atlasOn = false;
	s_fontSum = s_atlasSum = 0;
	s_wrapCache.clear();
}

void uiLoadTheme(const char* dataDir, const UiThemeDef& def)
{
	uiFreeTheme();
	s_def = def;
	s_artDir = dataDir;
	s_dataDir = dataDir;
	std::string dir = std::string(dataDir) + "/";
	if (!def.fontFile.empty() && def.fontLine > 0.0f && loadTex(dir + def.fontFile, &s_fontTex, GPU_LINEAR, true))
	{
		s_fontOn = true;
		memset(s_asciiHas, 0, sizeof(s_asciiHas));
		for (auto& g : def.glyphs)
			if (g.first < 256)
			{
				s_ascii[g.first] = g.second;
				s_asciiHas[g.first] = true;
			}
	}
	if (!def.atlasFile.empty())
		s_atlasOn = loadTex(dir + def.atlasFile, &s_atlasTex, GPU_NEAREST, true);
	s_iconPages.resize(def.iconPages.size());
	// Morrowind.ini colours
	col::text = themeColor("normal", col::text);
	col::textOver = themeColor("normal_over", col::textOver);
	col::textPressed = themeColor("normal_pressed", col::textPressed);
	col::header = themeColor("header", col::header);
	col::link = themeColor("link", col::link);
	col::health = themeColor("health", col::health);
	col::magicka = themeColor("magic", col::magicka);
	col::fatigue = themeColor("fatigue", col::fatigue);
	col::count = themeColor("count", col::count);
	logf("ui: font %s, frames %s (%d pieces), %d icon pages", s_fontOn ? "Magic Cards" : "system",
		s_atlasOn ? "Morrowind" : "plain", (int)def.pieces.size(), (int)def.iconPages.size());
}

// The font's and the frames' texels as loaded: the GPU only reads them, so a change means something else wrote into
// their linear memory (the reported static: every letter and frame noise, the 3D world fine, until a restart)
static u32 texelSum(const C3D_Tex& t)
{
	// (in VRAM no stray write of ours reaches it, and reading it back from there is slow)
	if (inVram(t.data))
		return 1;
	const u32* p = (const u32*)t.data;
	u32 n = C3D_TexCalcTotalSize(t.size, t.maxLevel) / 4, h = 2166136261u;
	for (u32 i = 0; i < n; i++)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

bool uiThemeIntact()
{
	return (!s_fontOn || !s_fontSum || texelSum(s_fontTex) == s_fontSum)
		&& (!s_atlasOn || !s_atlasSum || texelSum(s_atlasTex) == s_atlasSum);
}

void uiCheckTheme()
{
	if (s_fontOn)
	{
		u32 h = texelSum(s_fontTex);
		if (!s_fontSum)
			s_fontSum = h;
		else if (h != s_fontSum)
			monitorOnce("uifont", "the UI font's texture changed in memory (at %p, %lu KB free in linear memory)",
				s_fontTex.data, linearSpaceFree() / 1024);
	}
	if (s_atlasOn)
	{
		u32 h = texelSum(s_atlasTex);
		if (!s_atlasSum)
			s_atlasSum = h;
		else if (h != s_atlasSum)
			monitorOnce("uiatlas", "the UI frames' texture changed in memory (at %p, %lu KB free in linear memory)",
				s_atlasTex.data, linearSpaceFree() / 1024);
	}
}

const UiInput& uiIn()
{
	return s_in;
}

void uiConsume(u32 keys)
{
	s_in.down &= ~keys;
}

// The Morrowind font is drawn at its own pixel size when that is close to the size asked for
// (crisp), else scaled
static float fontScale(float scale)
{
	float k = scale * s_lineFeed / s_def.fontLine;
	return fabsf(k - 1.0f) < 0.2f ? 1.0f : k;
}

bool uiFontGlyph(unsigned cp, int& x, int& y, float& advance, int* w, int* h)
{
	const UiGlyph* g = nullptr;
	if (cp < 256)
		g = s_asciiHas[cp] ? &s_ascii[cp] : nullptr;
	else if (s_def.glyphs.count(cp))
		g = &s_def.glyphs.at(cp);
	if (!g)
		return false;
	x = g->x;
	y = g->y;
	advance = g->advance;
	if (w)
		*w = g->w;
	if (h)
		*h = g->h;
	return true;
}

static const UiGlyph* glyphOf(u32 cp)
{
	if (cp < 256)
		return s_asciiHas[cp] ? &s_ascii[cp] : (s_asciiHas['?'] ? &s_ascii['?'] : nullptr);
	auto it = s_def.glyphs.find(cp);
	if (it != s_def.glyphs.end())
		return &it->second;
	return s_asciiHas['?'] ? &s_ascii['?'] : nullptr;
}

float uiLineHeight(float scale)
{
	if (s_fontOn)
		return s_def.fontLine * fontScale(scale);
	return s_lineFeed * scale;
}

static float glyphWidth(u32 cp, float scale)
{
	int g = fontGlyphIndexFromCodePoint(nullptr, cp);
	return fontGetCharWidthInfo(nullptr, g)->charWidth * scale;
}

float uiTextWidth(const std::string& s, float scale)
{
	if (s_fontOn)
	{
		float k = fontScale(scale), w = 0.0f;
		const u8* p = (const u8*)s.c_str();
		while (*p)
		{
			u32 cp;
			ssize_t n = decode_utf8(&cp, p);
			if (n <= 0)
				break;
			p += n;
			if (const UiGlyph* g = glyphOf(cp))
				w += (g->advance + g->bearX) * k;
		}
		return w;
	}
	float w = 0.0f;
	const u8* p = (const u8*)s.c_str();
	while (*p)
	{
		u32 cp;
		ssize_t n = decode_utf8(&cp, p);
		if (n <= 0)
			break;
		p += n;
		w += glyphWidth(cp, scale);
	}
	return w;
}

static std::vector<std::string> wrapUncached(const std::string& text, float width, float scale);

// Wrapping measures every glyph, so results are cached (text boxes re-wrap the same text each frame)
std::vector<std::string> uiWrap(const std::string& text, float width, float scale)
{
	auto& cache = s_wrapCache;
	char key[32];
	snprintf(key, sizeof(key), "%.1f|%.3f|", width, scale);
	std::string k = key + text;
	auto it = cache.find(k);
	if (it != cache.end())
		return it->second;
	if (cache.size() > 64)
		cache.clear();
	return cache[k] = wrapUncached(text, width, scale);
}

static std::vector<std::string> wrapUncached(const std::string& text, float width, float scale)
{
	std::vector<std::string> lines;
	size_t start = 0;
	while (start <= text.size())
	{
		size_t nl = text.find('\n', start);
		std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
		std::string line;
		size_t i = 0;
		while (i < para.size())
		{
			size_t sp = para.find(' ', i);
			std::string word = para.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
			std::string cand = line.empty() ? word : line + " " + word;
			if (!line.empty() && uiTextWidth(cand, scale) > width)
			{
				lines.push_back(line);
				line = word;
			}
			else
				line = cand;
			if (sp == std::string::npos)
				break;
			i = sp + 1;
		}
		lines.push_back(line);
		if (nl == std::string::npos)
			break;
		start = nl + 1;
	}
	return lines;
}

void uiText(float x, float y, float scale, u32 color, const std::string& s)
{
	if (s.empty())
		return;
	sumDraw(s.data(), s.size(), x, y, scale, 0.0f, color);
	if (s_fontOn)
	{
		float k = fontScale(scale);
		bool crisp = k == 1.0f;
		C2D_ImageTint tint;
		C2D_PlainImageTint(&tint, color, 1.0f);
		float pen = crisp ? floorf(x + 0.5f) : x;
		y = crisp ? floorf(y + 0.5f) : y;
		const u8* p = (const u8*)s.c_str();
		while (*p)
		{
			u32 cp;
			ssize_t n = decode_utf8(&cp, p);
			if (n <= 0)
				break;
			p += n;
			const UiGlyph* g = glyphOf(cp);
			if (!g)
				continue;
			if (g->w > 0 && g->h > 0)
			{
				Tex3DS_SubTexture sub = { g->w, g->h, (float)g->x / s_def.fontW, 1.0f - (float)g->y / s_def.fontH,
					(float)(g->x + g->w) / s_def.fontW, 1.0f - (float)(g->y + g->h) / s_def.fontH };
				C2D_Image img = { &s_fontTex, &sub };
				g_uiDraws++;
				C2D_DrawImageAt(img, pen + g->bearX * k, y + g->bearY * k, 0.5f, &tint, k, k);
			}
			pen += (g->advance + g->bearX) * k;
		}
		return;
	}
	C2D_Text t;
	if (!C2D_TextParse(&t, s_buf, s.c_str()))
		return;
	C2D_TextOptimize(&t);
	g_uiDraws++;
	C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, scale, scale, color);
}

void uiTextCentered(float cx, float y, float scale, u32 color, const std::string& s)
{
	uiText(cx - uiTextWidth(s, scale) / 2.0f, y, scale, color, s);
}

void uiTextRight(float rx, float y, float scale, u32 color, const std::string& s)
{
	uiText(rx - uiTextWidth(s, scale), y, scale, color, s);
}

void uiRect(float x, float y, float w, float h, u32 color)
{
	sumDraw("r", 1, x, y, w, h, color);
	g_uiDraws++;
	C2D_DrawRectSolid(x, y, 0.5f, w, h, color);
}

// A filled circle, and a ring between two radii (the stylus layouts' round buttons): fans and strips of triangles,
// which see-through colours draw without overlapping themselves
static const int kRoundSides = 20;
void uiDisc(float cx, float cy, float r, u32 color)
{
	sumDraw("d", 1, cx, cy, r, 0.0f, color);
	g_uiDraws++;
	for (int i = 0; i < kRoundSides; i++)
	{
		float a0 = i * 6.2831853f / kRoundSides, a1 = (i + 1) * 6.2831853f / kRoundSides;
		C2D_DrawTriangle(cx, cy, color, cx + r * cosf(a0), cy + r * sinf(a0), color, cx + r * cosf(a1), cy + r * sinf(a1),
			color, 0.5f);
	}
}

// Glass: see-through pale fill with a brighter sheen over its top, no edge (the stylus layout's buttons over the
// minimap). look: 0 at rest, 1 pressed or on (the same glass, lit brighter), -1 can't be used (faint)
static u32 glass(int r, int g, int b, int a, int look)
{
	return C2D_Color32(r, g, b, look < 0 ? a / 2 : look > 0 ? a * 2 : a);
}

void uiGlassDisc(float cx, float cy, float r, int look)
{
	uiDisc(cx, cy, r, glass(215, 225, 240, 40, look));
	uiDisc(cx, cy - r * 0.35f, r * 0.55f, glass(255, 255, 255, 30, look));
}

void uiGlassBox(float x, float y, float w, float h, int look)
{
	uiRect(x, y, w, h, glass(215, 225, 240, 40, look));
	uiRect(x + 1, y + 1, w - 2, h * 0.45f, glass(255, 255, 255, 30, look));
}

void uiRing(float cx, float cy, float r0, float r1, u32 color)
{
	sumDraw("o", 1, cx, cy, r0, r1, color);
	g_uiDraws++;
	for (int i = 0; i < kRoundSides; i++)
	{
		float a0 = i * 6.2831853f / kRoundSides, a1 = (i + 1) * 6.2831853f / kRoundSides;
		float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
		C2D_DrawTriangle(cx + r0 * c0, cy + r0 * s0, color, cx + r1 * c0, cy + r1 * s0, color, cx + r1 * c1, cy + r1 * s1,
			color, 0.5f);
		C2D_DrawTriangle(cx + r0 * c0, cy + r0 * s0, color, cx + r1 * c1, cy + r1 * s1, color, cx + r0 * c1, cy + r0 * s1,
			color, 0.5f);
	}
}

static const UiPiece* findPiece(const std::string& name)
{
	if (!s_atlasOn)
		return nullptr;
	auto it = s_def.pieces.find(name);
	return it != s_def.pieces.end() ? &it->second : nullptr;
}

// part: the top left fraction of the piece that is drawn (1: all of it)
static void drawPiece(const UiPiece& p, float x, float y, float w, float h, float part = 1.0f)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	float pw = p.w * part, ph = p.h * part;
	Tex3DS_SubTexture sub = { (u16)pw, (u16)ph, (float)p.x / s_def.atlasW, 1.0f - (float)p.y / s_def.atlasH,
		(p.x + pw) / s_def.atlasW, 1.0f - (p.y + ph) / s_def.atlasH };
	C2D_Image img = { &s_atlasTex, &sub };
	int at[2] = { (int)p.x, (int)p.y };
	sumDraw(at, sizeof(at), x, y, w, h, (u32)(part * 1000.0f));
	g_uiDraws++;
	C2D_DrawImageAt(img, x, y, 0.5f, nullptr, w / pw, h / ph);
}

bool uiHasPiece(const char* name)
{
	return findPiece(name) != nullptr;
}

void uiPiece(const char* name, float x, float y, float w, float h)
{
	if (const UiPiece* p = findPiece(name))
		drawPiece(*p, x, y, w, h);
}

bool uiPieceRotated(const char* name, float cx, float cy, float w, float h, float angle)
{
	const UiPiece* p = findPiece(name);
	if (!p)
		return false;
	Tex3DS_SubTexture sub = { p->w, p->h, (float)p->x / s_def.atlasW, 1.0f - (float)p->y / s_def.atlasH,
		(float)(p->x + p->w) / s_def.atlasW, 1.0f - (float)(p->y + p->h) / s_def.atlasH };
	C2D_Image img = { &s_atlasTex, &sub };
	int at[2] = { (int)p->x, (int)p->y };
	sumDraw(at, sizeof(at), cx, cy, w, h, (u32)(angle * 1000.0f));
	g_uiDraws++;
	C2D_DrawImageAtRotated(img, cx, cy, 0.5f, angle, nullptr, w / p->w, h / p->h);
	return true;
}

void uiFrame(float x, float y, float w, float h, const char* style, u32 fallback)
{
	static const char* parts[8] = { "_top_left_corner", "_top", "_top_right_corner", "_left", "_right",
		"_bottom_left_corner", "_bottom", "_bottom_right_corner" };
	const UiPiece* p[8];
	bool all = s_atlasOn;
	for (int i = 0; i < 8 && all; i++)
		all = (p[i] = findPiece(std::string(style) + parts[i])) != nullptr;
	if (!all)
	{
		u32 c = fallback ? fallback : col::border;
		uiRect(x, y, w, 1, c);
		uiRect(x, y + h - 1, w, 1, c);
		uiRect(x, y + 1, 1, h - 2, c);
		uiRect(x + w - 1, y + 1, 1, h - 2, c);
		return;
	}
	float l = p[0]->w, t = p[0]->h, r = p[2]->w, b = p[5]->h;
	drawPiece(*p[0], x, y, l, t);
	drawPiece(*p[2], x + w - r, y, r, t);
	drawPiece(*p[5], x, y + h - b, l, b);
	drawPiece(*p[7], x + w - r, y + h - b, r, b);
	drawPiece(*p[1], x + l, y, w - l - r, p[1]->h);
	drawPiece(*p[6], x + l, y + h - p[6]->h, w - l - r, p[6]->h);
	drawPiece(*p[3], x, y + t, p[3]->w, h - t - b);
	drawPiece(*p[4], x + w - p[4]->w, y + t, p[4]->w, h - t - b);
}

void uiPanel(float x, float y, float w, float h)
{
	uiRect(x, y, w, h, col::panel);
	uiFrame(x, y, w, h);
}

// Morrowind's window caption: the title between two ornamental bars
void uiCaption(const std::string& title, const std::string& note)
{
	uiRect(0, 0, 320, 21, col::panelLight);
	// A note (gold, magicka, ...) takes the right end; the title centres in what is left
	float right = 314.0f;
	float tw = uiTextWidth(title, 0.55f);
	if (!note.empty())
	{
		// a note too long to sit beside the title ("Seyda Neen, Arrille's Tradehouse") is cut short with ".."
		std::string text = note;
		float room = 314.0f - 6.0f - tw - 12.0f;
		if (uiTextWidth(text, 0.45f) > room)
		{
			while (!text.empty() && uiTextWidth(text + "..", 0.45f) > room)
			{
				while (!text.empty() && ((u8)text.back() & 0xC0) == 0x80)
					text.pop_back();
				if (!text.empty())
					text.pop_back();
			}
			text += "..";
		}
		float nw = uiTextWidth(text, 0.45f);
		uiTextRight(314, (21.0f - uiLineHeight(0.45f)) / 2.0f, 0.45f, col::textDim, text);
		right = 314.0f - nw - 8.0f;
	}
	float lh = uiLineHeight(0.55f);
	float tx = fmaxf(6.0f, (6.0f + right) / 2.0f - tw / 2.0f);
	uiText(tx, (21.0f - lh) / 2.0f, 0.55f, col::header, title);
	float barH = 8.0f, by = 7.0f;
	float spans[2][2] = { { 6.0f, tx - 8.0f }, { tx + tw + 8.0f, right } };
	for (auto& sp : spans)
	{
		float bw = sp[1] - sp[0];
		if (bw < 8.0f)
			continue;
		if (uiHasPiece("menu_head_block_middle") && uiHasPiece("menu_head_block_top_left_corner"))
		{
			uiPiece("menu_head_block_middle", sp[0], by, bw, barH);
			uiFrame(sp[0], by, bw, barH, "menu_head_block");
		}
		else
		{
			uiRect(sp[0], by + 2, bw, 1, col::border);
			uiRect(sp[0], by + 5, bw, 1, col::border);
		}
	}
	uiRect(0, 21, 320, 1, col::border);
}

void uiBar(float x, float y, float w, float h, float frac, u32 color)
{
	uiRect(x, y, w, h, col::black);
	if (frac > 0.0f)
		uiRect(x + 1, y + 1, (w - 2) * fminf(frac, 1.0f), h - 2, color);
	uiFrame(x, y, w, h);
}

bool uiIcon(int icon, float x, float y, float size)
{
	int perRow = s_def.iconPage / s_def.iconSize;
	int perPage = perRow * perRow;
	if (icon < 0 || perPage <= 0)
		return false;
	int page = icon / perPage;
	if (page >= (int)s_iconPages.size())
		return false;
	sumDraw("i", 1, x, y, size, 0.0f, (u32)icon);
	IconPage& pg = s_iconPages[page];
	if (!pg.loaded)
	{
		// (one that couldn't load, linear memory full, is tried again every 60 frames, 2 or 3 s: it stayed an icon-less box
		// all session)
		if (pg.failedAt && s_frame - pg.failedAt < 60)
		{
			g_uiIconMisses++;
			s_misses++;
			return false;
		}
		// Too many pages in memory: drop ones this frame hasn't drawn from (the GPU is done with
		// earlier frames by now)
		int loaded = 0;
		for (auto& p : s_iconPages)
			loaded += p.loaded;
		for (size_t i = 0; i < s_iconPages.size() && loaded >= kMaxIconPages; i++)
			if (s_iconPages[i].loaded && s_iconPages[i].used != s_frame)
			{
				LinearGuard guard;
				C3D_TexDelete(&s_iconPages[i].tex);
				s_iconPages[i].loaded = false;
				loaded--;
			}
		pg.loaded = loadTex(s_dataDir + "/" + s_def.iconPages[page].first, &pg.tex, GPU_LINEAR);
		if (!pg.loaded)
		{
			if (!pg.failedAt)
				logf("ui: cannot load %s", s_def.iconPages[page].first.c_str());
			pg.failedAt = s_frame ? s_frame : 1;
			g_uiIconMisses++;
			s_misses++;
			return false;
		}
	}
	pg.used = s_frame;
	int k = icon % perPage;
	float px = (k % perRow) * s_def.iconSize, py = (k / perRow) * s_def.iconSize;
	float tw = pg.tex.width, th = pg.tex.height;
	Tex3DS_SubTexture sub = { (u16)s_def.iconSize, (u16)s_def.iconSize, px / tw, 1.0f - py / th,
		(px + s_def.iconSize) / tw, 1.0f - (py + s_def.iconSize) / th };
	C2D_Image img = { &pg.tex, &sub };
	float k2 = size / s_def.iconSize;
	g_uiDraws++;
	C2D_DrawImageAt(img, x, y, 0.5f, nullptr, k2, k2);
	return true;
}

bool uiHit(float x, float y, float w, float h)
{
	return s_in.tapped && s_in.tapX >= x && s_in.tapX < x + w && s_in.tapY >= y && s_in.tapY < y + h;
}

bool uiButton(float x, float y, float w, float h, const std::string& label, bool focused, bool enabled)
{
	if (s_buttons.size() < 32)
		s_buttons.push_back(label);
	bool pressed = enabled && s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h;
	// Morrowind's buttons: framed text that brightens under the pointer and when pressed
	uiRect(x, y, w, h, pressed || focused ? col::select : col::panelLight);
	uiFrame(x, y, w, h, "menu_button_frame", enabled ? col::border : col::textDim);
	// A disabled button greys out: the frame is a picture that ignores the fallback colour, so it is darkened
	if (!enabled)
		uiRect(x, y, w, h, C2D_Color32(0, 0, 0, 150));
	u32 c = !enabled ? col::textDim : pressed ? col::textPressed : focused ? col::textOver : col::text;
	// The label shrinks to fit the button (its width and its height: the spell effect rows are 12 high), down to
	// a size still readable; past that it is cut short with ".."
	float scale = uiTextWidth(label, 0.5f) > w - 6 ? 0.42f : 0.5f;
	while (scale > 0.33f && (uiTextWidth(label, scale) > w - 6 || uiLineHeight(scale) > h + 2))
		scale -= 0.02f;
	std::string text = label;
	if (uiTextWidth(text, scale) > w - 6)
	{
		while (!text.empty() && uiTextWidth(text + "..", scale) > w - 6)
		{
			while (!text.empty() && ((u8)text.back() & 0xC0) == 0x80)   // (a whole UTF-8 character at a time)
				text.pop_back();
			if (!text.empty())
				text.pop_back();
		}
		text += "..";
	}
	uiTextCentered(x + w / 2, y + (h - uiLineHeight(scale)) / 2, scale, c, text);
	if (!enabled)
		return false;
	return uiHit(x, y, w, h) || (focused && (s_in.down & KEY_A));
}

// Up / down move a list's selection: a press past either end goes round to the other, a held key's repeat stops there
static void listKeys(UiList& list, int n)
{
	u32 rep = uiRepeated();
	if (s_in.down & KEY_DOWN)
		list.selected = (rep & KEY_DOWN) && list.selected + 1 >= n ? n - 1 : (list.selected + 1) % n;
	if (s_in.down & KEY_UP)
		list.selected = (rep & KEY_UP) && list.selected <= 0 ? 0 : (list.selected + n - 1) % n;
	if (list.selected >= n) list.selected = n - 1;
}

int uiList(UiList& list, float x, float y, float w, float h, const std::vector<std::string>& rows, float scale, bool keys,
	const std::vector<std::string>* right, const std::vector<int>* icons)
{
	float rowH = uiLineHeight(scale) + 4.0f;
	float content = rows.size() * rowH;
	int result = -1;
	if (keys && !rows.empty())
	{
		listKeys(list, rows.size());
		// a new selection comes into view (every frame, it pulled a drag back: the list couldn't be scrolled by hand
		// further than kept the selected row showing)
		if (list.selected != list.shownSel)
		{
			float sy = list.selected * rowH;
			if (sy < list.scroll) list.scroll = sy;
			if (sy + rowH > list.scroll + h) list.scroll = sy + rowH - h;
			list.shownSel = list.selected;
		}
		if (s_in.down & KEY_A) result = list.selected;
	}
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		list.scroll -= s_in.dragDY;
	list.scroll = fmaxf(0.0f, fminf(list.scroll, fmaxf(0.0f, content - h)));

	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	for (size_t i = 0; i < rows.size(); i++)
	{
		float ry = y + i * rowH - list.scroll;
		if (ry + rowH < y || ry > y + h)
			continue;
		bool sel = (int)i == list.selected && keys;
		u32 colour = sel ? col::textOver : col::text;
		if (sel)
			uiRect(x, ry, w, rowH, col::select);
		const std::string* side = right && i < right->size() && !(*right)[i].empty() ? &(*right)[i] : nullptr;
		// (a row's icon, the row's height less its padding, then the text)
		float lead = 0.0f;
		if (icons && i < icons->size() && (*icons)[i] >= 0 && uiIcon((*icons)[i], x + 3, ry + 1, rowH - 2.0f))
			lead = rowH + 1.0f;
		if (!side)
			uiText(x + 4 + lead, ry + 2, scale, colour, rows[i]);
		else
		{
			float sideW = uiTextWidth(*side, scale), room = w - sideW - 16.0f - lead, textW = uiTextWidth(rows[i], scale);
			uiText(x + w - 4 - sideW, ry + 2, scale, colour, *side);
			// the row's text in the room left of it: cut there, or (selected) sliding left at 30 a second after a
			// second's rest, a gap, then round again
			float shift = 0.0f;
			if (sel && textW > room)
			{
				if (list.marqueeRow != (int)i)
				{
					list.marqueeRow = i;
					list.marqueeTime = 0.0f;
				}
				list.marqueeTime += s_in.dt;
				float t = list.marqueeTime - 1.0f, loop = textW + 40.0f;
				shift = t > 0.0f ? fmodf(t * 30.0f, loop) : 0.0f;
			}
			else if (sel)
				list.marqueeRow = -1;
			C2D_Flush();
			float cy0 = fmaxf(ry, y), cy1 = fminf(ry + rowH, y + h);
			if (cy1 > cy0)
			{
				C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - cy1), (u32)(320 - (x + 4 + lead + room)), (u32)(240 - cy0),
					(u32)(320 - (x + lead)));
				uiText(x + 4 + lead - shift, ry + 2, scale, colour, rows[i]);
				if (shift > 0.0f)
					uiText(x + 4 + lead - shift + textW + 40.0f, ry + 2, scale, colour, rows[i]);
				C2D_Flush();
			}
			C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
		}
		if (uiHit(x, fmaxf(ry, y), w, fminf(rowH, y + h - ry)))
		{
			list.selected = i;
			result = i;
		}
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	return result;
}

int uiWrapList(UiList& list, float x, float y, float w, float h, const std::vector<std::string>& rows,
	float scale, bool keys, int lead)
{
	float lh = uiLineHeight(scale);
	std::vector<std::vector<std::string>> lines(rows.size());
	std::vector<float> top(rows.size() + 1, 0.0f);
	for (size_t i = 0; i < rows.size(); i++)
	{
		lines[i] = uiWrap(rows[i], w - 8, scale);
		if (lines[i].empty())
			lines[i].push_back("");
		// (the last lead row a little taller: room above the line under it)
		top[i + 1] = top[i] + lines[i].size() * lh + 4.0f + ((int)i == lead - 1 && (int)rows.size() > lead ? 6.0f : 0.0f);
	}
	float content = top[rows.size()];
	int result = -1;
	if (keys && !rows.empty())
	{
		listKeys(list, rows.size());
		if (list.selected >= 0 && list.selected != list.shownSel)      // (a new one only: see uiList)
		{
			float sy = top[list.selected], sh = top[list.selected + 1] - sy;
			if (sy < list.scroll) list.scroll = sy;
			if (sy + sh > list.scroll + h) list.scroll = sy + sh - h;
			list.shownSel = list.selected;
		}
		if (s_in.down & KEY_A) result = list.selected;
	}
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		list.scroll -= s_in.dragDY;
	list.scroll = fmaxf(0.0f, fminf(list.scroll, fmaxf(0.0f, content - h)));

	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	for (size_t i = 0; i < rows.size(); i++)
	{
		float ry = y + top[i] - list.scroll, rh = top[i + 1] - top[i];
		if (ry + rh < y || ry > y + h)
			continue;
		bool sel = (int)i == list.selected && keys;
		if (sel)
			uiRect(x, ry, w, rh, col::select);
		u32 c = sel ? col::textOver : (int)i < lead ? col::link : col::text;
		for (size_t k = 0; k < lines[i].size(); k++)
			uiText(x + 4, ry + 2 + k * lh, scale, c, lines[i][k]);
		// (the line between the lead rows and the rest, as OpenMW's topic list has under the services)
		if ((int)i == lead - 1 && (int)rows.size() > lead)
			uiRect(x + 4, ry + rh - 3, w - 8, 1, col::textDim);
		if (uiHit(x, fmaxf(ry, y), w, fminf(rh, y + h - ry)))
		{
			list.selected = i;
			result = i;
		}
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	return result;
}

// The C-stick scrolls a text pane smoothly: up to 6 pixels a frame
float uiStickScroll()
{
	return s_in.stickY * 6.0f;
}

void uiTextBox(UiScroll& s, float x, float y, float w, float h, const std::string& text, float scale, bool keys)
{
	std::vector<std::string> lines = uiWrap(text, w - 8, scale);
	float lh = uiLineHeight(scale);
	float content = lines.size() * lh;
	if (keys)
	{
		if (s_in.held & KEY_DOWN) s.scroll += 4.0f;
		if (s_in.held & KEY_UP) s.scroll -= 4.0f;
	}
	s.scroll += uiStickScroll();
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		s.scroll -= s_in.dragDY;
	s.scroll = fmaxf(0.0f, fminf(s.scroll, fmaxf(0.0f, content - h)));
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	for (size_t i = 0; i < lines.size(); i++)
	{
		float ly = y + i * lh - s.scroll;
		if (ly + lh < y || ly > y + h)
			continue;
		uiText(x + 4, ly, scale, col::text, lines[i]);
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}

int uiLinkTextBox(UiLinkText& t, long revision, float x, float y, float w, float h, const std::string& text,
	const std::vector<UiLink>& links, float scale, bool keys)
{
	float lh = uiLineHeight(scale);
	if (t.revision != revision)
	{
		// word by word, as uiWrap: a word that would pass the right edge starts the next line
		t.revision = revision;
		t.words.clear();
		t.scroll = UiScroll();
		t.sel = -1;
		std::vector<int> linkAt(text.size(), -1);
		for (auto& l : links)
			for (size_t k = l.begin; k < l.end && k < text.size(); k++)
				linkAt[k] = l.id;
		float space = uiTextWidth(" ", scale), cx = 0.0f, cy = 0.0f;
		size_t i = 0;
		while (i < text.size())
		{
			if (text[i] == '\n')
			{
				cx = 0.0f;
				cy += lh;
				i++;
				continue;
			}
			if (text[i] == ' ')
			{
				i++;
				continue;
			}
			// a word ends at a space, a line break, or where a link starts or ends ("Balmora," links "Balmora")
			size_t e = i + 1;
			while (e < text.size() && text[e] != ' ' && text[e] != '\n' && linkAt[e] == linkAt[i])
				e++;
			std::string word = text.substr(i, e - i);
			float ww = uiTextWidth(word, scale);
			bool joined = i > 0 && text[i - 1] != ' ' && text[i - 1] != '\n';    // the rest of a word a link split
			if (!joined && cx > 0.0f && cx + ww > w - 8)
			{
				cx = 0.0f;
				cy += lh;
			}
			if (joined && !t.words.empty())
				cx = t.words.back().x + t.words.back().w;
			t.words.push_back({ word, cx, cy, ww, linkAt[i] });
			cx += ww + space;
			i = e;
		}
		t.height = cy + lh;
	}
	UiScroll& s = t.scroll;
	if (keys)
	{
		if (s_in.held & KEY_DOWN) s.scroll += 4.0f;
		if (s_in.held & KEY_UP) s.scroll -= 4.0f;
	}
	s.scroll += uiStickScroll();
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		s.scroll -= s_in.dragDY;
	s.scroll = fmaxf(0.0f, fminf(s.scroll, fmaxf(0.0f, t.height - h)));
	// The buttons choose a link: it starts on the first one in view, LEFT / RIGHT step through them (the page
	// scrolls to the one chosen) and A opens it
	if (keys)
	{
		std::vector<int> starts;                       // the first word of each link
		for (size_t i = 0; i < t.words.size(); i++)
			if (t.words[i].link >= 0 && !(i > 0 && t.words[i - 1].link == t.words[i].link))
				starts.push_back((int)i);
		auto inView = [&](int i) { float wy = t.words[i].y - s.scroll; return wy >= 0.0f && wy + lh <= h; };
		int cur = -1;
		for (size_t k = 0; k < starts.size(); k++)
			if (starts[k] == t.sel)
				cur = (int)k;
		if (cur < 0 || !inView(t.sel))
		{
			cur = -1;
			for (size_t k = 0; k < starts.size() && cur < 0; k++)
				if (inView(starts[k]))
					cur = (int)k;
		}
		int step = ((s_in.down & KEY_RIGHT) ? 1 : 0) - ((s_in.down & KEY_LEFT) ? 1 : 0);
		if (step != 0 && !starts.empty())
		{
			int n = (int)starts.size();
			cur = cur < 0 ? (step > 0 ? 0 : n - 1) : (cur + step + n) % n;
			float wy = t.words[starts[cur]].y;
			if (wy < s.scroll)
				s.scroll = wy;
			else if (wy + lh > s.scroll + h)
				s.scroll = wy + lh - h;
			s.scroll = fmaxf(0.0f, fminf(s.scroll, fmaxf(0.0f, t.height - h)));
		}
		t.sel = cur >= 0 ? starts[cur] : -1;
	}
	int hit = -1;
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	bool inChosen = false;                             // within the words of the link chosen with the keys
	for (size_t i = 0; i < t.words.size(); i++)
	{
		const UiLinkWord& wd = t.words[i];
		inChosen = keys && t.sel >= 0 && wd.link >= 0 && ((int)i == t.sel || (inChosen && t.words[i - 1].link == wd.link));
		float wy = y + wd.y - s.scroll;
		if (wy + lh < y || wy > y + h)
			continue;
		if (inChosen)
			uiRect(x + 3 + wd.x, wy, wd.w + 2, lh, col::select);
		uiText(x + 4 + wd.x, wy, scale, inChosen ? col::textOver : wd.link >= 0 ? col::link : col::text, wd.text);
		if (wd.link >= 0 && wy >= y && uiHit(x + 4 + wd.x, wy, wd.w, lh))
			hit = wd.link;
	}
	if (keys && hit < 0 && (s_in.down & KEY_A) && t.sel >= 0 && t.sel < (int)t.words.size())
		hit = t.words[t.sel].link;
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	return hit;
}

// Text with pictures as blocks one under the other: wrapped lines (a paragraph starting with \x01 centred, books'
// <DIV ALIGN="CENTER">) and the pictures of "[[img:<key>]]", scaled down to the width (pw: the width drawn)
static std::vector<UiPageBlock> pictureBlocks(const std::string& text, float w, float scale,
	UiPicture (*look)(const std::string& key, void* ctx), void* ctx)
{
	std::vector<UiPageBlock> blocks;
	float lh = uiLineHeight(scale);
	size_t pos = 0;
	while (pos <= text.size())
	{
		size_t at = text.find("[[img:", pos);
		std::string part = text.substr(pos, at == std::string::npos ? std::string::npos : at - pos);
		for (size_t ps = 0; ps <= part.size();)
		{
			size_t nl = part.find('\n', ps);
			std::string para = part.substr(ps, nl == std::string::npos ? std::string::npos : nl - ps);
			bool center = !para.empty() && para[0] == '\x01';
			if (center)
				para.erase(0, 1);
			for (auto& l : uiWrap(para, w - 8, scale))
			{
				UiPageBlock b;
				b.text = l;
				b.h = lh;
				b.center = center;
				blocks.push_back(b);
			}
			if (nl == std::string::npos)
				break;
			ps = nl + 1;
		}
		if (at == std::string::npos)
			break;
		size_t end = text.find("]]", at);
		if (end == std::string::npos)
			break;
		UiPicture p = look(text.substr(at + 6, end - at - 6), ctx);
		if (!p.file.empty() && p.w > 0 && p.h > 0)
		{
			UiPageBlock b;
			b.pic = p;
			b.pw = fminf((float)p.w, w - 8);
			b.h = p.h * b.pw / p.w + 4.0f;
			blocks.push_back(b);
		}
		pos = end + 2;
	}
	return blocks;
}

static void drawPageBlock(const UiPageBlock& b, float x, float by, float w, float scale, u32 color)
{
	if (!b.pic.file.empty())
		uiArt(b.pic.file, b.pic.w, b.pic.h, x + (w - b.pw) / 2, by + 2, b.pw, b.h - 4.0f);
	else if (b.center)
		uiText(x + (w - uiTextWidth(b.text, scale)) / 2, by, scale, color, b.text);
	else
		uiText(x + 4, by, scale, color, b.text);
}

void uiTextBoxPictures(UiScroll& s, float x, float y, float w, float h, const std::string& text,
	UiPicture (*look)(const std::string& key, void* ctx), void* ctx, float scale, u32 color)
{
	std::vector<UiPageBlock> blocks = pictureBlocks(text, w, scale, look, ctx);
	float content = 0.0f;
	for (auto& b : blocks)
		content += b.h;
	if (s_in.held & KEY_DOWN) s.scroll += 4.0f;
	if (s_in.held & KEY_UP) s.scroll -= 4.0f;
	s.scroll += uiStickScroll();
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		s.scroll -= s_in.dragDY;
	s.scroll = fmaxf(0.0f, fminf(s.scroll, fmaxf(0.0f, content - h)));
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	float by = y - s.scroll;
	for (auto& b : blocks)
	{
		if (by + b.h >= y && by <= y + h)
			drawPageBlock(b, x, by, w, scale, color ? color : col::text);
		by += b.h;
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}

// (OpenMW's BookFormatter fills a page and starts the next where a line no longer fits, in the same way)
std::vector<UiPage> uiPaginate(const std::string& text, float w, float h, float scale,
	UiPicture (*look)(const std::string& key, void* ctx), void* ctx)
{
	std::vector<UiPage> pages(1);
	float y = 0.0f;
	for (UiPageBlock b : pictureBlocks(text, w, scale, look, ctx))
	{
		bool blank = b.pic.file.empty() && b.text.find_first_not_of(' ') == std::string::npos;
		if (blank && pages.back().empty())
			continue;
		if (!b.pic.file.empty() && b.h > h)
		{
			b.pw *= (h - 4.0f) / (b.h - 4.0f);
			b.h = h;
		}
		if (y + b.h > h && !pages.back().empty())
		{
			pages.emplace_back();
			y = 0.0f;
			if (blank)
				continue;
		}
		b.y = y;
		y += b.h;
		pages.back().push_back(b);
	}
	// (trailing blank lines make no page of their own)
	while (pages.size() > 1 && pages.back().empty())
		pages.pop_back();
	return pages;
}

void uiDrawPage(const UiPage& page, float x, float y, float w, float scale, u32 color)
{
	for (auto& b : page)
		drawPageBlock(b, x, y + b.y, w, scale, color);
}

int uiItemGrid(UiGrid& grid, float x, float y, float w, float h, const std::vector<UiGridItem>& items, bool keys)
{
	const float cell = 36.0f;
	int cols = w / cell > 1 ? (int)(w / cell) : 1;
	int n = items.size();
	int rows = (n + cols - 1) / cols;
	float content = rows * cell;
	float left = x + (w - cols * cell) / 2.0f;
	int result = -1;
	if (grid.selected >= n)
		grid.selected = n - 1;
	if (grid.selected < 0)
		grid.selected = 0;
	if (keys && n > 0)
	{
		int sel = grid.selected;
		if (s_in.down & KEY_RIGHT) sel = sel + 1 < n ? sel + 1 : sel;
		if (s_in.down & KEY_LEFT) sel = sel > 0 ? sel - 1 : sel;
		if (s_in.down & KEY_DOWN) sel = sel + cols < n ? sel + cols : sel;
		if (s_in.down & KEY_UP) sel = sel - cols >= 0 ? sel - cols : sel;
		if (sel != grid.selected)
		{
			grid.selected = sel;
			float sy = (sel / cols) * cell;
			if (sy < grid.scroll) grid.scroll = sy;
			if (sy + cell > grid.scroll + h) grid.scroll = sy + cell - h;
		}
		if (s_in.down & KEY_A) result = grid.selected;
	}
	if (s_in.touching && s_in.touchX >= x && s_in.touchX < x + w && s_in.touchY >= y && s_in.touchY < y + h)
		grid.scroll -= s_in.dragDY;
	grid.scroll = fmaxf(0.0f, fminf(grid.scroll, fmaxf(0.0f, content - h)));

	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - (y + h)), (u32)(320 - (x + w)), (u32)(240 - y), (u32)(320 - x));
	for (int i = 0; i < n; i++)
	{
		float cx = left + (i % cols) * cell, cy = y + (i / cols) * cell - grid.scroll;
		if (cy + cell < y || cy > y + h)
			continue;
		const UiGridItem& it = items[i];
		// Equipped and enchanted items sit on Morrowind's backgrounds
		bool eq = it.flags & UIGRID_EQUIPPED, magic = it.flags & UIGRID_MAGIC;
		const char* bg = magic && eq ? "menu_icon_magic_equip" : magic ? "menu_icon_magic" : eq ? "menu_icon_equip" : nullptr;
		// (Morrowind draws only the top left 44 x 44 of their 64 x 64 pictures, OpenMW's ItemWidget::setItem: the
		// whole picture put the swirl and the square small, up and to the left of the icon)
		if (bg && uiHasPiece(bg))
			drawPiece(*findPiece(bg), cx + 1, cy + 1, cell - 2, cell - 2, 44.0f / 64.0f);
		else if (eq)
			uiRect(cx + 1, cy + 1, cell - 2, cell - 2, C2D_Color32(70, 52, 30, 255));
		// Icons sit inside the inner square (28 px) the selection outlines, so nothing is clipped
		if (!uiIcon(it.icon, cx + 4, cy + 4, 28.0f))
		{
			// No icon: the name's first letters on a plain tile
			uiRect(cx + 4, cy + 4, cell - 8, cell - 8, col::panelLight);
			std::string shortName = it.label.substr(0, 3);
			uiTextCentered(cx + cell / 2, cy + cell / 2 - uiLineHeight(0.42f) / 2, 0.42f, col::textDim, shortName);
		}
		if (it.flags & UIGRID_DIM)
			uiRect(cx + 1, cy + 1, cell - 2, cell - 2, C2D_Color32(0, 0, 0, 150));
		if (it.count > 1)
		{
			std::string c = it.count > 9999 ? std::to_string(it.count / 1000) + "k" : std::to_string(it.count);
			float lh = uiLineHeight(0.38f);
			uiTextRight(cx + cell - 2, cy + cell - lh - 1, 0.38f, col::count, c);
		}
		if (i == grid.selected && keys)
		{
			// A 2 px outline round the inner square, inset from the cell edge
			uiRect(cx + 2, cy + 2, cell - 4, 2, col::textOver);
			uiRect(cx + 2, cy + cell - 4, cell - 4, 2, col::textOver);
			uiRect(cx + 2, cy + 4, 2, cell - 8, col::textOver);
			uiRect(cx + cell - 4, cy + 4, 2, cell - 8, col::textOver);
		}
		if (uiHit(cx, fmaxf(cy, y), cell, fminf(cell, y + h - cy)))
		{
			grid.selected = i;
			result = i;
		}
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	return result;
}
