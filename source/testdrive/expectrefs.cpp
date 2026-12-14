// EXPECT values: references (lights, locks, traps, scripts, sounds), the view model
#include "mwrender/npcanimation.hpp"
#include <optional>
#include <3ds.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <queue>
#include <tuple>
#include "testdrive/testdrive.hpp"
#include "mwbase/session.hpp"
#include "components/debug/debuglog.hpp"
#include "mwsound/soundmanagerimp.hpp"
#include "platform/console.hpp"

extern const char* g_playerBlock;
#include <malloc.h>
#include "testdrive/testhelpers.hpp"

std::optional<bool> numberOfRefs(Session& s, const std::string& what, const std::string& arg, float& v)
{
	World& w = s.w;
	if (what == "lighttime")           // lighttime:<light>: the seconds the carried one has left to burn
	{
		int i = carried(w, arg);
		const Object* o = i >= 0 ? w.game.object(w.inventory[i].id) : nullptr;
		if (!o || o->recType != REC_LIGH)
			return false;
		v = w.inventory[i].charge < 0.0f ? o->lightTime : w.inventory[i].charge;
		return true;
	}
	if (what == "charge")
	{
		const InventoryItem* it = arg == "made" ? lastMade(w) : nullptr;
		int i = it ? -1 : carried(w, arg);
		if (!it && i >= 0)
			it = &w.inventory[i];
		if (!it)
			return false;
		v = w.chargeOf(*it);
		return true;
	}
	if (what == "reftrap")        // reftrap:<door or container id>: 1 while its trap is armed
	{
		int ri = findRef(s, arg);
		if (ri < 0)
			return false;
		v = !w.refs[ri].trap.empty() && !w.refs[ri].disarmed ? 1.0f : 0.0f;
		return true;
	}
	if (what == "reflock" || what == "locklevel")
	{
		// reflock:<door or container id>: its lock level (negative: unlocked, the level kept for Lock)
		// reflock:<cell>: the door leading to that cell (door ids repeat: ex_nord_door_01)
		int ri = -1;
		std::string dest = lower(spaced(arg));
		w.forLoadedRefs([&](int i) {
			if (ri < 0 && w.refs[i].recType == REC_DOOR && w.refs[i].hasDest && lower(w.refs[i].destCell) == dest)
				ri = i;
		});
		const bool byDest = ri >= 0;
		if (ri < 0)
			ri = findRef(s, arg);
		if (ri < 0)
			ri = w.findRefAnywhere(spaced(arg));
		if (ri < 0)
			return false;
		// (several share the id: the most locked one, so a case names the door it means whichever the player stands nearer)
		int most = ri;
		w.forLoadedRefs([&](int i) {
			if (!byDest && w.refs[i].idLower == w.refs[ri].idLower && abs(w.refs[i].lockLevel) > abs(w.refs[most].lockLevel))
				most = i;
		});
		v = (float)w.refs[most].lockLevel;
		return true;
	}
	if (what == "refowned")
	{
		// refowned:<cell or id>: 2 if its name shows red under the crosshair, 1 if owned by someone else but not shown so
		// (an unlocked door), 0 if not owned; a cell names the door leading there
		int ri = -1;
		std::string dest = lower(spaced(arg));
		w.forLoadedRefs([&](int i) {
			if (ri < 0 && w.refs[i].recType == REC_DOOR && w.refs[i].hasDest && lower(w.refs[i].destCell) == dest)
				ri = i;
		});
		if (ri < 0)
			ri = findRef(s, arg);
		if (ri < 0)
			return false;
		v = w.shownOwned(ri) ? 2.0f : w.ownedByOther(ri) ? 1.0f : 0.0f;
		return true;
	}
	if (what == "scripttarget")
	{
		// scripttarget:<global script>,<reference id>: 1 when that script is running on that reference (StartScript from it)
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		std::string name = lower(arg.substr(0, comma)), id = lower(arg.substr(comma + 1));
		v = 0;
		for (auto& sc : w.scripts)
			if (sc.ref < 0 && sc.item.empty() && lower(sc.script->name) == name && sc.target >= 0
				&& w.refs[sc.target].idLower == id)
				v = 1;
		return true;
	}
	if (what == "itemscriptrunning")      // itemscriptrunning:<item>: 1 while a carried item's own script runs
	{
		v = 0;
		for (auto& sc : w.scripts)
			if ((sc.item == lower(arg) || sc.item == lower(spaced(arg))) && sc.running)
				v = 1;
		return true;
	}
	if (what == "reflocal" || what == "reflocalfrac" || what == "scriptlocal")
	{
		// reflocal:<reference id>,<variable>: a local of that object's script (of the first with the id that isn't 0:
		// several share one id); reflocalfrac: what follows its decimal point (0 for a whole number); scriptlocal:<global
		// script>,<variable>
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		std::string id = lower(arg.substr(0, comma)), var = lower(arg.substr(comma + 1));
		bool found = false;
		v = 0;
		if (what == "scriptlocal")
		{
			for (auto& sc : w.scripts)
				if (!found && sc.ref < 0 && sc.item.empty() && lower(sc.script->name) == id)
					if (float* p = sc.local(var))
						v = *p, found = true;
			return found;
		}
		for (auto& r : w.refs)
			if ((r.idLower == id || r.idLower == lower(spaced(id))) && r.script >= 0)
				if (float* p = w.scripts[r.script].local(var))
				{
					found = true;
					v = *p;
					if (v != 0.0f)
						break;
				}
		if (what == "reflocalfrac")
			v -= truncf(v);
		return found;
	}
	if (what == "soundstarted")
	{
		// soundstarted:<sound id>: how many times that sound has been started (a count even with no audio device)
		auto rec = w.game.sounds.find(lower(spaced(arg)));
		// (an id with an underscore of its own, the silt strider's silt_1: as written)
		if (rec == w.game.sounds.end())
			rec = w.game.sounds.find(lower(arg));
		// (or a voice line's file name, as a script says it: vo\w\m\hit_wm006.mp3)
		std::string voice;
		v = rec != w.game.sounds.end() ? audioStartedCount(rec->second.file)
			: w.game.voiceFile(lower(arg), &voice) ? audioStartedCount(voice) : -1;
		return true;
	}
	if (what == "closestpair")
	{
		// closestpair:<id>: the least distance across the ground between two living actors of that id that are loaded (-1:
		// fewer than two): a pack kept apart by each other's bodies, not stood in one spot
		std::string id = lower(spaced(arg)), id2 = lower(arg);
		std::vector<int> pack;
		for (int i : w.loadedActors)
			if (!w.refs[i].dead && (w.refs[i].idLower == id || w.refs[i].idLower == id2))
				pack.push_back(i);
		v = -1.0f;
		for (size_t a = 0; a < pack.size(); a++)
			for (size_t b = a + 1; b < pack.size(); b++)
			{
				float dx = w.refs[pack[a]].pos[0] - w.refs[pack[b]].pos[0], dy = w.refs[pack[a]].pos[1] - w.refs[pack[b]].pos[1];
				float d = sqrtf(dx * dx + dy * dy);
				if (v < 0.0f || d < v)
					v = d;
			}
		return true;
	}
	if (what == "cellreads")
	{
		// cellreads:<cell>: times its objects were read into memory (-1: no such cell): one a script asks after, not read
		// back over and over
		int ci = w.cellIndex(arg);
		if (ci < 0)
			ci = w.cellIndex(spaced(arg));
		v = ci < 0 ? -1.0f : (float)w.cells[ci].reads;
		return true;
	}
	if (what == "cellinmemory")
	{
		// cellinmemory:<cell>: 1 when its objects are in memory (read, not let go), 0 when not, -1: no such cell
		int ci = w.cellIndex(arg);
		if (ci < 0)
			ci = w.cellIndex(spaced(arg));
		v = ci < 0 ? -1.0f : w.cells[ci].refsLoaded ? 1.0f : 0.0f;
		return true;
	}
	if (what == "soundvolume")
	{
		// soundvolume:<sound id>: the volume that sound last started at (its record's, the caller's and the 3D mix's)
		auto rec = w.game.sounds.find(lower(spaced(arg)));
		v = rec != w.game.sounds.end() ? audioStartVolume(rec->second.file) : -1.0f;
		return true;
	}
	if (what == "musicmix")
	{
		// musicmix: the music channel's volume as sent to the DSP (the track's, the slider's and the output gain)
		v = audioMusicMix();
		return true;
	}
	if (what == "movieplaying")
	{
		v = s.moviePlaying() ? 1.0f : 0.0f;
		return true;
	}
	if (what == "dropmodel")          // the item dropped last has a model to be drawn with where it lies (1), or none (0)
	{
		v = 0.0f;
		for (int i : w.spawned)
			if (w.refs[i].dropped)
				v = w.game.firstPerson.items.count(w.game.modelId(w.refs[i].idLower)) ? 1.0f : 0.0f;
		return true;
	}
	if (what == "dropz")              // the height the item dropped last lies at
	{
		v = -1e9f;
		for (int i : w.spawned)
			if (w.refs[i].dropped)
				v = w.refs[i].pos[2];
		return true;
	}
	if (what == "dropseen")           // from the player's eye, nothing solid hides the item dropped last (1), or something does (0)
	{
		v = 0.0f;
		for (int i : w.spawned)
			if (w.refs[i].dropped)
			{
				float eye[3] = { w.player.feet[0], w.player.feet[1], playerEyeZ(w.player) };
				float at[3] = { w.refs[i].pos[0], w.refs[i].pos[1], w.refs[i].pos[2] + 6.0f };
				v = w.lineOfSight(eye, at, false) ? 1.0f : 0.0f;
			}
		return true;
	}
	if (what == "dropbottom")         // how far the lowest part of the item dropped last is drawn above where it lies (0: stands on it)
	{
		v = -1e9f;
		for (int i : w.spawned)
			if (w.refs[i].dropped)
			{
				auto it = w.game.firstPerson.items.find(w.game.modelId(w.refs[i].idLower));
				if (FpPiece* piece = it != w.game.firstPerson.items.end() ? s.vm.piece(w, it->second.model) : nullptr)
				{
					float off[3];
					dropDrawOffset(*piece, off);
					v = piece->lo[2] + off[2];
				}
			}
		return true;
	}
	if (what == "vmtorch")            // the first-person view draws a torch in the left hand now (1), or not (0)
	{
		v = 0.0f;
		if (s.vm.ready && s.vm.visible && s.vm.torch && !s.vm.set.actors.empty())
		{
			for (const ActorMesh& m : s.vm.set.actors[0].meshes)
				if (lower(m.boneName) == "shield bone")
					v = 1.0f;
		}
		return true;
	}
	if (what == "vmmeshes")           // meshes the first-person view model draws now (arms, then what they hold)
	{
		v = s.vm.ready && !s.vm.set.actors.empty() ? (float)s.vm.set.actors[0].meshes.size() : 0.0f;
		return true;
	}
	if (what == "piecereads")         // first-person and body pieces read from the card so far (fpLoadPiece)
	{
		v = (float)g_fpPieceReads;
		return true;
	}
	if (what == "vmpiece")            // vmpiece:<text>: 1 if a first-person piece's name has that text (robe_extrav)
	{
		v = s.vm.ready && lower(s.vm.builtFor).find(lower(arg)) != std::string::npos ? 1.0f : 0.0f;
		return true;
	}
	if (what == "vmhands")            // the first-person hands (their wrists) in view on the top screen: 0, 1 or 2
	{
		// the renderer's view: 60 degrees high, 400 x 240, near plane 5
		const float tanY = tanf(30.0f / 57.29578f), tanX = tanY * 400.0f / 240.0f;
		v = 0.0f;
		for (const char* hand : { "bip01 l hand", "bip01 r hand" })
		{
			float p[3];
			if (s.vm.boneFromEye(hand, p) && p[1] > 5.0f && fabsf(p[0]) < p[1] * tanX && fabsf(p[2]) < p[1] * tanY)
				v += 1.0f;
		}
		return true;
	}
	if (what == "vmbone")             // vmbone:<bone>: how far a first-person bone is from the eye as drawn (camera: 0)
	{
		float p[3];
		v = s.vm.boneFromEye(lower(arg).c_str(), p) ? sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) : -1.0f;
		return true;
	}
	if (what == "bowstring")          // how far back the held bow's string is drawn (0 at rest, 1 fully back)
	{
		v = s.vm.ready && !s.vm.set.actors.empty() ? actorMorphWeight(s.vm.set.actors[0]) : 0.0f;
		return true;
	}
	if (what == "swimming")
	{
		v = s.w.player.swimming ? 1.0f : 0.0f;
		return true;
	}
	if (what == "attackkind")        // the player's swing: 0 chop, 1 slash, 2 thrust
	{
		v = (float)s.attackKind;
		return true;
	}
	if (what == "spellreadied")       // the player's magic is raised (Ready Magic): 1, else 0
	{
		v = s.spellReadied ? 1.0f : 0.0f;
		return true;
	}
	if (what == "weapondrawn")
	{
		v = s.weaponDrawn ? 1.0f : 0.0f;
		return true;
	}
	// voicesecs:<voice path>: a voice line's length as its sound file's header has it (-1: no such line); soundcachekb:
	// what the sound cache holds
	if (what == "voicesecs")
	{
		std::string file;
		v = w.game.voiceFile(lower(arg), &file) ? audioDuration(file) : -1.0f;
		return true;
	}
	// posefull: people posed at the near rate now (an Old 3DS's, by time: the few most in view)
	if (what == "posefull")
	{
		v = 0;
		for (LoadedCell* l : w.loaded)
			for (const Actor& a : l->actors.actors)
				v += g_profile.poseHz[0] > 0.0f && a.poseHz == g_profile.poseHz[0] ? 1 : 0;
		return true;
	}
	if (what == "soundcachekb")
	{
		v = audioCacheBytes() / 1024.0f;
		return true;
	}
	// sounddenied: sounds that found every channel busy; loopsounds / loopheld: loops going / holding a channel
	if (what == "sounddenied")
	{
		v = audioDeniedCount();
		return true;
	}
	if (what == "loopsounds" || what == "loopheld")
	{
		v = 0;
		for (auto& l : s.loopSounds)
			if (what == "loopsounds" || l.channel >= 0)
				v++;
		return true;
	}
	if (what == "refloopvol")
	{
		// refloopvol:<reference id>,<sound id>: the volume (x100, before distance) of the sound it loops (PlayLoopSound3D[VP]); -1 none
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		std::string id = lower(arg.substr(0, comma)), snd = lower(spaced(arg.substr(comma + 1)));
		auto rec = w.game.sounds.find(snd);
		v = -1;
		for (auto& l : s.loopSounds)
			if (l.id == snd && w.refs[l.ref].idLower == id)
				v = l.volume * (rec != w.game.sounds.end() ? rec->second.volume : 1.0f) * 100.0f;
		return true;
	}
	if (what == "loopsheard")
	{
		// loopsheard:<sound id>[,<units>]: how many loops of that sound (PlayLoopSound3D[VP]) are heard now (the mixer gives
		// them a channel), counting only those at least <units> from the player
		// (the id as written, or with _ as spaces: Cave_Waterfall has a real underscore, Water_Layer a space)
		size_t comma = arg.find(',');
		std::string raw = lower(arg.substr(0, comma)), snd = lower(spaced(raw));
		float far = comma == std::string::npos ? 0.0f : (float)atof(arg.c_str() + comma + 1);
		int n = 0;
		for (auto& l : s.loopSounds)
		{
			if ((l.id != snd && l.id != raw) || !l.heard)
				continue;
			float dx = w.refs[l.ref].pos[0] - w.player.feet[0], dy = w.refs[l.ref].pos[1] - w.player.feet[1],
				dz = w.refs[l.ref].pos[2] - w.player.feet[2];
			if (sqrtf(dx * dx + dy * dy + dz * dz) >= far)
				n++;
		}
		v = (float)n;
		return true;
	}
	if (what == "refgap")
	{
		// refgap:<a>,<b>: how far apart two actors stand, middle to middle, across
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		int ra = findRef(s, arg.substr(0, comma)), rb = findRef(s, arg.substr(comma + 1));
		if (ra < 0 || rb < 0)
			return false;
		float dx = w.refs[ra].pos[0] - w.refs[rb].pos[0], dy = w.refs[ra].pos[1] - w.refs[rb].pos[1];
		v = sqrtf(dx * dx + dy * dy);
		return true;
	}
	if (what == "refitem")
	{
		// refitem:<container or actor>,<item>: how many of the item it holds (AddItem / RemoveItem on it)
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		std::string id = arg.substr(0, comma);
		int ri = s.testFindRef(id);
		if (ri < 0)
			ri = w.findRefAnywhere(spaced(id));
		if (ri < 0)
			return false;
		std::string item = lower(arg.substr(comma + 1)), item2 = spaced(item);
		v = 0;
		for (auto& it : w.refs[ri].contents)
			if (lower(it.second) == item || lower(it.second) == item2)
				v += stockCount(it.first);
		return true;
	}
	if (what == "refweaponkinds" || what == "refshieldkinds")
	{
		// refweaponkinds:<id> / refshieldkinds:<id>: how many different weapons (shields) the living ones of that id in the
		// loaded cells fight with (summons and placed actors roll their leveled gear each: OpenMW's getLevelledItem)
		std::string want = lower(spaced(arg));
		std::unordered_set<std::string> kinds;
		bool any = false;
		// (every active one: those placed while playing aren't among the cells' own)
		for (int i = 0; i < (int)w.refs.size(); i++)
		{
			const Ref& r = w.refs[i];
			if (r.cell < 0 || r.actor < 0 || r.dead || !w.active(i) || lower(spaced(r.idLower)) != want)
				continue;
			any = true;
			kinds.insert(what == "refweaponkinds" ? actorWeaponId(w, i) : actorShieldId(w, i));
		}
		if (!any)
			return false;
		v = (float)kinds.size();
		return true;
	}
	if (what == "refstacks")
	{
		// refstacks:<container or actor>: how many stacks it holds
		int ri = s.testFindRef(arg);
		if (ri < 0)
			ri = w.findRefAnywhere(spaced(arg));
		if (ri < 0)
			return false;
		v = (float)w.refs[ri].contents.size();
		return true;
	}
	if (what == "refcell")
	{
		// refcell:<actor>,<cell>: 1 when that reference stands in a cell whose name begins with that (PositionCell)
		size_t comma = arg.find(',');
		if (comma == std::string::npos)
			return false;
		std::string id = arg.substr(0, comma);
		int ri = s.testFindRef(id);
		if (ri < 0)
			ri = w.findRefAnywhere(spaced(id));
		if (ri < 0)
			return false;
		std::string here = lower(w.cells[w.placeOf(ri)].name), want = lower(spaced(arg.substr(comma + 1)));
		v = here.compare(0, want.size(), want) == 0 ? 1.0f : 0.0f;
		return true;
	}
	if (what == "refwears")
	{
		// refwears:<npc>,<item>: 1 when the NPC has that on as updateDress works it out (a script gave it clothes)
		size_t comma = arg.find(',');
		int ri = comma == std::string::npos ? -1 : findRef(s, arg.substr(0, comma));
		if (ri < 0 || w.refs[ri].actor < 0)
			return false;
		v = 0.0f;
		for (auto& id : npcWornItems(w, w.refs[ri], w.game.actors[w.refs[ri].actor]))
			v += lower(id) == lower(arg.substr(comma + 1)) ? 1.0f : 0.0f;
		return true;
	}
	if (what == "refspell")
	{
		// refspell:<actor>,<spell>: 1 when that NPC or creature has the spell (AddSpell / RemoveSpell on it)
		size_t comma = arg.find(',');
		int ri = comma == std::string::npos ? -1 : findRef(s, arg.substr(0, comma));
		if (ri < 0)
			return false;
		v = w.actorHasSpell(w.refs[ri], lower(arg.substr(comma + 1))) ? 1.0f : 0.0f;
		return true;
	}
	if (what.compare(0, 3, "ref") == 0)
	{
		int ri = findRef(s, arg);
		// (not in combat: someone in a cell that is not loaded is not simulated, as OpenMW's; an Old 3DS lets the
		// last interior go once the player is in the next, the New 3DS keeps it)
		if (ri < 0 && what == "refcombat" && std::any_of(w.game.actors.begin(), w.game.actors.end(), [&](const ActorDef& d) { return lower(d.id) == lower(spaced(arg)); }))
		{
			v = 0.0f;
			return true;
		}
		if (ri < 0)
			return false;
		const Ref& r = w.refs[ri];
		if (what == "refhealth") v = r.health;
		else if (what == "refscale") v = r.scale;                          // GetScale's
		else if (what == "refdrawscale")     // the size its drawing has (its place's scale over the level's: SetScale)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? a->scaleFactor : -1.0f;
		}
		else if (what == "refradius")        // its collision cylinder's radius (0: a corpse, -1: none)
		{
			const Cell* c = r.cellActor >= 0 ? w.cellOf(ri) : nullptr;
			v = c ? c->actors[r.cellActor].radius : -1.0f;
		}
		else if (what == "refrank") v = r.actor >= 0 ? (float)w.game.actors[r.actor].rank : -1.0f;   // RaiseRank / LowerRank
		else if (what == "reflevel") v = r.actor >= 0 ? (float)w.game.actors[r.actor].level : -1.0f;
		else if (what == "refrep") v = r.actor >= 0 ? (float)w.game.actors[r.actor].reputation : -1.0f;   // its own reputation
		else if (what == "reffatigue") v = r.fatigue;
		else if (what == "reffatiguemax") v = r.fatigueMax;
		else if (what == "refevasion") v = s.npcDefense(ri, false);   // what it takes off the player's hit chance, aware
		else if (what == "refmagicka") v = r.magicka;
		else if (what == "refhealthmax") v = r.healthMax;
		else if (what == "refmagickamax") v = r.magickaMax;
		else if (what == "refcommanded") v = r.aiPackage == AIPKG_FOLLOW && r.aiTarget == "player" && !r.aiDone ? 1.0f : 0.0f;
		else if (what == "refdisp") v = (float)w.disposition(ri);
		else if (what == "refpackage") v = (float)r.aiPackage;       // its AI package (AIPKG_*: 1 travel, 5 none left)
		else if (what == "refhello") v = (float)(r.hello >= 0 ? r.hello : r.actor >= 0 ? w.game.actors[r.actor].hello : 0);
		else if (what == "refflee") v = r.fleeing ? 1.0f : 0.0f;
		else if (what == "refcombat") v = r.ai == AI_COMBAT ? 1.0f : 0.0f;
		else if (what == "refduel") v = r.duelFoe >= 0 ? 1.0f : 0.0f;      // fighting another actor (StartCombat on it)
		else if (what == "refengaged") v = r.ai == AI_COMBAT || r.duelFoe >= 0 ? 1.0f : 0.0f;   // fighting anyone: no crime's victim
		else if (what == "refvfx")       // spell visuals kept to it (a cast's while it casts, a hit's)
		{
			v = 0.0f;
			for (auto& x : s.vfx)
				v += x.follow == ri && x.bone.empty();
		}
		else if (what == "refvfxhands")  // glows on its hands while it casts (VFX_Hands, one per hand)
		{
			v = 0.0f;
			for (auto& x : s.vfx)
				v += x.follow == ri && !x.bone.empty();
		}
		else if (what == "reflhandz")    // its left hand's height above its feet (the torch held out raises it)
		{
			float p[3];
			v = s.vfxBonePos(ri, "Bip01 L Hand", p) ? p[2] - r.pos[2] : -1.0f;
		}
		else if (what == "refvfxhandz")  // the highest hand glow above its feet (0 none)
		{
			v = 0.0f;
			for (auto& x : s.vfx)
				if (x.follow == ri && !x.bone.empty())
					v = fmaxf(v, x.pos[2] - r.pos[2]);
		}
		else if (what == "refdying")     // dead, and its fall to the ground still playing
		{
			Actor* ra = w.actorOf(ri);
			v = r.dead && ra && ra->time < actorSkeleton(*w.actorsOf(ri), ra->skeleton).groups[ra->group].stop - 0.05f ? 1.0f : 0.0f;
		}
		else if (what == "reflying")     // dead and lying: its death group held at its end (not stood up again by another group)
		{
			Actor* ra = w.actorOf(ri);
			const Skeleton* rs = ra ? &actorSkeleton(*w.actorsOf(ri), ra->skeleton) : nullptr;
			v = r.dead && rs && ra->group >= 0 && ra->group < (int)rs->groups.size()
				&& strcasecmp(rs->groups[ra->group].name, r.deathGroup) == 0 && ra->time >= rs->groups[ra->group].stop - 0.05f ? 1.0f : 0.0f;
		}
		else if (what == "refrun")       // running (its run animation plays), not walking
		{
			Actor* ra = w.actorOf(ri);
			// (RunForward, or its weapon stance's RunForward1h ...)
			const Skeleton* rs = ra ? &actorSkeleton(*w.actorsOf(ri), ra->skeleton) : nullptr;
			v = rs && ra->group >= 0 && ra->group < (int)rs->groups.size() && strncmp(rs->groups[ra->group].name, "RunForward", 10) == 0
				? 1.0f : 0.0f;
		}
		else if (what == "refpkg") v = r.aiPackage == AIPKG_IDLE ? -1.0f : (float)r.aiPackage;   // GetCurrentAIPackage
		else if (what == "refpkgdone") v = r.aiDone ? 1.0f : 0.0f;                              // GetAIPackageDone
		else if (what == "refknock") v = r.knockTimer;
		else if (what == "refsidemax") v = r.sideMax;               // the longest side step it has made, units
		else if (what == "refsidesteps") v = (float)r.sideSteps;     // side steps begun in a fight (OpenMW's combat moves)
		else if (what == "refyaw") v = r.rot[2] * 57.29578f;          // which way it faces, degrees
		else if (what == "refskate") v = s.skates.count(ri) ? s.skates[ri].secs : 0.0f;   // seconds moving while playing an idle
		else if (what == "refidlevoice") v = s.idleVoiceOk(ri) ? 1.0f : 0.0f;   // may say an idle line now
		else if (what == "refheadyaw" || what == "refheadpitch")      // the head turned / tilted, degrees
		{
			const Actor* ha = w.actorOf(ri);
			v = ha ? (what == "refheadyaw" ? ha->headYaw : ha->headPitch) * 57.29578f : 0.0f;
		}
		else if (what == "refsoultrap") v = r.soulTrapUntil > w.time ? 1.0f : 0.0f;
		else if (what == "refally") v = r.ally ? 1.0f : 0.0f;
		else if (what == "refdist") v = w.distanceToPlayer(ri);      // 100000: in another interior
		else if (what == "refaimed") v = s.target == ri ? 1.0f : 0.0f;   // the crosshair is on it
		else if (what == "refsight")        // 1: nothing solid (the world, a shut door) between the player's waist and its
		{
			float a[3] = { w.player.feet[0], w.player.feet[1], w.player.feet[2] + 60.0f };
			float b[3] = { r.pos[0], r.pos[1], r.pos[2] + 60.0f };
			v = w.lineOfSight(a, b, true) ? 1.0f : 0.0f;
		}
		else if (what == "refabove")        // units over the floor under it, as it is drawn (99999: no floor)
		{
			float floorZ = -1e9f;
			for (LoadedCell* l : w.loaded)
			{
				float z;
				if (collisionFloor(l->cell.collision, r.pos[0], r.pos[1], r.pos[2] + 40.0f, r.pos[2] - 6000.0f, &z) && z > floorZ)
					floorZ = z;
			}
			v = floorZ > -1e8f ? r.pos[2] + r.boxLift - floorZ : 99999.0f;
		}
		else if (what == "refabovefeet")    // units over the highest floor within a foot of it (collisionFootFloor: where it
		{                                   // stands), as it is drawn (a creature's box lift on top, World::actorBoxLift)
			float floorZ = -1e9f;
			for (LoadedCell* l : w.loaded)
			{
				float z;
				if (collisionFootFloor(l->cell.collision, r.pos[0], r.pos[1], kActorFootReach, r.pos[2] + 40.0f, r.pos[2] - 6000.0f, &z)
					&& z > floorZ)
					floorZ = z;
			}
			v = floorZ > -1e8f ? r.pos[2] + r.boxLift - floorZ : 99999.0f;
		}
		else if (what == "refanimtime")     // where its animation is (seconds on its skeleton's timeline): frozen while paralyzed
		{
			const Actor* a = w.actorOf(ri);
			v = a ? a->time : -1.0f;
		}
		else if (what == "reftint")         // the light it was placed in, as its meshes are lit (1: the library's own)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? (a->tint[0] + a->tint[1] + a->tint[2]) / (3.0f * 64.0f) : -1.0f;
		}
		else if (what == "refsize")         // the size it is drawn at (its draw matrix's scale: record x reference x SetScale)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? sqrtf(a->place[0] * a->place[0] + a->place[4] * a->place[4] + a->place[8] * a->place[8]) : -1.0f;
		}
		else if (what == "reflampnow")      // the lamps' and others' torches' light where it stands now (Actor::lampNow, 1: 0.5)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? (a->lampNow[0] + a->lampNow[1] + a->lampNow[2]) / (3.0f * 64.0f) : -1.0f;
		}
		else if (what == "refposes" || what == "refposehz")    // poses made so far; its pose rate now (an Old 3DS's, by time)
		{
			const Actor* a = w.actorOf(ri);
			v = !a ? -1.0f : what == "refposes" ? (float)a->poses : a->poseHz;
		}
		else if (what == "reflegframes")    // frames its legs ran under a blow (Actor::legFrames)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? (float)a->legFrames : -1.0f;
		}
		else if (what == "refgroupstarts")  // animation groups it has started so far (Actor::groupStarts)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? (float)a->groupStarts : -1.0f;
		}
		else if (what == "refmorpht")       // the morph time its first morphing mesh holds (-1: none): a body's wriggle moves on
		{
			const Actor* a = w.actorOf(ri);
			v = -1.0f;
			if (a)
				for (const auto& m : a->meshes)
					if (m.hasMorph)
					{
						v = m.morphT;
						break;
					}
		}
		else if (what == "reftalk")         // how far its mouth is open (Actor::talkLevel: the voice's loudness, 0..1)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? a->talkLevel : -1.0f;
		}
		else if (what == "refheldlight")    // the light of the torch it holds out, on itself (Actor::heldLight, 0..1)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? (a->heldLight[0] + a->heldLight[1] + a->heldLight[2]) / 3.0f : -1.0f;
		}
		else if (what == "refalpha")        // how solid it is drawn (1; less under Invisibility, Chameleon)
		{
			const Actor* a = w.actorOf(ri);
			v = a ? a->alpha : -1.0f;
		}
		else if (what == "refglow")         // its meshes that shimmer (enchanted armour and clothing)
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					v += m.glow ? 1.0f : 0.0f;
		}
		else if (what == "refshield")       // something on its Shield Bone shows now (its shield), 1; else 0
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
			{
				const Skeleton& sk = actorSkeleton(*w.actorsOf(ri), a->skeleton);
				for (const ActorMesh& m : a->meshes)
					if (m.bone >= 0 && m.bone < (int)sk.bones.size() && strcasecmp(sk.bones[m.bone].name, "shield bone") == 0
						&& m.hand != 1 && actorMeshShown(*a, m))
						v = 1.0f;
			}
		}
		else if (what == "reftorcharm")     // its left arm holds the torch out (the Torch group, OpenMW's torch pose), 1
		{
			const Actor* a = w.actorOf(ri);
			v = a && a->torchTime >= 0.0f ? 1.0f : 0.0f;
		}
		else if (what == "reftorch")        // its torch shows now (held out at night), 1; else 0
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					if (m.hand == 1 && actorMeshShown(*a, m))
						v = 1.0f;
		}
		else if (what == "refcpuskin" || what == "refblendskin" || what == "refmeshes")
		{                                   // its skinned vertices the CPU rewrites each pose (no GPU skin), its blended meshes
			v = 0.0f;                        // skinned on the GPU (each a shader switch), all its meshes
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					v += what == "refmeshes" ? 1.0f : what == "refcpuskin" ? (m.kind == ACTOR_SKINNED && !m.gpuSkin ? (float)m.numVerts : 0.0f)
						: (m.gpuSkin && (m.flags & BATCH_BLEND) ? 1.0f : 0.0f);
		}
		else if (what == "refzwrite")       // its blended meshes that still write depth (ActorMesh::zwrite: Dagoth Ur's mask)
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					v += (m.flags & BATCH_BLEND) && m.zwrite ? 1.0f : 0.0f;
		}
		else if (what == "refwerewolf")     // in wolf form (BecomeWerewolf), and drawn as the werewolf body (2) or not (1)
			v = !w.isWerewolf(ri) ? 0.0f : w.refs[ri].humanAnim >= 0 ? 2.0f : 1.0f;
		else if (what == "refclimb")        // the steepest land it walks up now, degrees (npcClimbSlope)
			v = npcClimbSlope(w, w.refs[ri]);
		else if (what == "refz")            // the height of its feet
			v = w.refs[ri].pos[2];
		else if (what == "refgearshown")    // 1 when the weapon and shield it is drawn with are what it fights with (npcGear)
		{
			const Actor* a = w.actorOf(ri);
			v = a && a->gearKnown && a->weaponShown == w.refs[ri].weapon && a->shieldShown == w.refs[ri].shield ? 1.0f : 0.0f;
		}
		else if (what == "refdressed")      // 1 once it has been dressed again from the third-person pieces (npcDress)
		{
			const Actor* a = w.actorOf(ri);
			v = a && a->dressed ? 1.0f : 0.0f;
		}
		else if (what == "reftorchfire")    // its torch's fire and smoke quads that flicker and climb as drawn (ActorMesh::rise)
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					if (m.hand == 1 && m.rise)
						v += 1.0f;
		}
		else if (what == "refhiddenparts")  // solid meshes of its model its visibility keys hide now (a dead Bonelord's robe;
		{                                   // not its glowing particle sprays, which show only while they burst)
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					if (!(m.flags & BATCH_ADDITIVE) && !actorMeshShown(*a, m))
						v += 1.0f;
		}
		else if (what == "refweaponrating") // its weapon's worth in a fight with the player (OpenMW's rateWeapon: a bow with its arrows)
			v = s.npcWeaponRating(ri, w.distanceToPlayer(ri));
		else if (what == "refadditive")     // glowing (additive) parts of its model showing now: flames, sparks
		{
			v = 0.0f;
			if (const Actor* a = w.actorOf(ri))
				for (const ActorMesh& m : a->meshes)
					if ((m.flags & BATCH_ADDITIVE) && actorMeshShown(*a, m))
						v += 1.0f;
		}
		else if (what == "refwater") v = w.here().hasWater() ? r.pos[2] - w.here().waterZ : 99999.0f;   // units over the water here
		else if (what == "refbox") v = r.hasBox ? 1.0f : 0.0f;       // it has a mesh to aim at (a banner's cloth)
		else if (what == "refaimable") v = actorAimable(w, ri) ? 1.0f : 0.0f;   // the crosshair finds them where they stand
		else if (what == "refforcesneak")                                          // ForceSneak on that actor
		{
			auto f = w.moveFlags.find(ri);
			v = f != w.moveFlags.end() && (f->second & 8u) ? 1.0f : 0.0f;
		}
		else return false;
		return true;
	}
	return std::nullopt;
}
