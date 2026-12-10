// Actors as a group: hostility, death, followers, allies and duels, guards, greetings, soul trap
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "components/debug/debuglog.hpp"
#include "components/debug/profile.hpp"
#include "mwbase/session.hpp"
#include "mwmechanics/combathelpers.hpp"
#include <3ds.h>
#include <cstdio>
#include <malloc.h>
#include <array>
#include <functional>
#include <sys/stat.h>
#include <tex3ds.h>
#include <citro2d.h>

void Session::makeHostile(int ri)
{
	Ref& r = w.refs[ri];
	if (r.dead || r.ai == AI_COMBAT)
		return;
	r.ai = AI_COMBAT;
	r.attackTimer = 0.3f + frand() * 0.5f;
	r.castTimer = 1.0f + frand() * 2.0f;
	r.hitAt = -1.0f;
	r.lastSeen = w.time;
	if (dlg.open && dlg.ref == ri)
		closeScreen();
	if (Actor* a = w.actorOf(ri))
		a->showWeapon = r.actor >= 0 && !r.weapon.empty();
	// A guard who starts a fight with the player brings every guard on his way to arrest them into it, however far (OpenMW's
	// startCombat: the guards whose AiPursue runs fight instead): Resist Arrest, a guard struck while not after the player
	if (r.actor >= 0 && strcasecmp(w.game.actors[r.actor].cls.c_str(), "guard") == 0)
	{
		std::vector<int> pursuing;
		for (int a : w.loadedActors)
			if (a != ri && guardPursues(a))
				pursuing.push_back(a);
		for (int a : pursuing)
			if (guardPursues(a))     // (one the guard before him already brought in: his call took him)
			{
				logf("combat: %s joins %s's fight with the player, on his way to arrest them", w.refs[a].id.c_str(), r.id.c_str());
				makeHostile(a);
			}
	}
}

// StopCombat: the fight is over for them (OpenMW drops their combat packages; the only one fought here is the player's)
void Session::stopCombat(int ri)
{
	Ref& r = w.refs[ri];
	if (r.actor < 0 || r.ai != AI_COMBAT)
		return;
	r.ai = AI_IDLE;
	r.fleeing = false;
	r.aggressor = false;
}

void Session::killNpc(int ri, bool byPlayer)
{
	Ref& r = w.refs[ri];
	r.diedAt = w.gameHour;
	// A person the werewolf player kills counts toward GetWerewolfKills (the hunger ends on one; OpenMW's Npc::onHit
	// counts people, not creatures)
	if (byPlayer && w.stats.werewolf && !r.dead && r.actor >= 0 && !w.game.actors[r.actor].creature)
		w.stats.werewolfKills++;
	// An essential person: the prophecy can't be fulfilled now (Morrowind says so, and plays on)
	if (r.actor >= 0 && w.game.actors[r.actor].essential && !r.dead)
		messageBox(w.game.gmst("skilledessential", "With this character's death, the thread of prophecy is severed. "
			"Restore a saved game to restore the weave of fate, or persist in the doomed world you have created."), {});
	// Soultrap on them: a creature's soul fills a gem
	if (r.soulTrapUntil > w.time && r.actor >= 0 && w.game.actors[r.actor].creature)
	{
		const ActorDef& def = w.game.actors[r.actor];
		if (def.soul > 0 && w.trapSoul(def.id, def.soul))
		{
			notify(w.game.gmst("ssoultrapsuccess", "You have trapped a soul."));
			playSound(-1, "conjuration hit");
			logf("soultrap: %s (soul %d)", def.id.c_str(), def.soul);
		}
	}
	// (one fighting another actor is no victim: OpenMW's canCommitCrimeAgainst, as for a blow on them in playerHitsNpc)
	if (byPlayer && r.actor >= 0 && !w.game.actors[r.actor].creature && !r.aggressor && !r.werewolf && r.duelFoe < 0)
	{
		// Murder is a crime when anyone else could report it: OpenMW counts any living NPC within the alarm radius
		// (hearing is enough, not just sight); a kill with nobody about, a writ carried out alone, isn't one
		int witness = -1;
		float alarmRadius = w.game.gmstf("falarmradius", 2000.0f);
		for (int i : w.loadedActors)
		{
			const Ref& o = w.refs[i];
			if (i != ri && o.recType == REC_NPC_ && !o.dead && !o.ally && o.knockTimer <= 0.0f && w.active(i)
				&& w.distanceToPlayer(i) < alarmRadius)
			{
				witness = i;
				break;
			}
		}
		if (witness >= 0)
			reportCrime(ri, kBountyMurder);
		if (witness >= 0)
			crimeSeen(CRIME_MURDER, 0, ri);
		logf("crime: %s murdered, %s", r.id.c_str(), witness >= 0 ? ("seen by " + w.refs[witness].id).c_str() : "unseen");
		r.murdered = true;
	}
	r.dead = r.died = true;
	w.deadCounts[r.idLower]++;
	r.health = 0.0f;
	r.ai = AI_IDLE;
	r.hitAt = -1.0f;
	r.fleeing = false;
	bool down = r.knockTimer > 0.0f, out = down && r.outCold;
	r.knockTimer = 0.0f;
	if (r.gold > 0)
		r.contents.emplace_back(r.gold, "gold_001");
	r.gold = 0;
	if (Actor* a = w.actorOf(ri))
	{
		// One of its deaths at random, or the one from lying down or out (OpenMW's playRandomDeath)
		ActorSet& set = *w.actorsOf(ri);
		const char* fromDown = out ? "DeathKnockOut" : down ? "DeathKnockDown" : "";
		std::string g = fromDown[0] && actorFindGroup(actorSkeleton(set, a->skeleton), fromDown) >= 0 ? fromDown
			: actorRandomGroup(set, *a, "Death");
		snprintf(r.deathGroup, sizeof(r.deathGroup), "%s", g.empty() ? "Death1" : g.c_str());
		a->showWeapon = false;
		if (!actorPlay(set, *a, r.deathGroup, ANIM_HOLD))
			logf("combat: %s has no death animation", r.id.c_str());
	}
	w.syncActor(ri);
	// (a creature lands with its death group's SoundGen Land key: updateAnimationSounds)
	if (!creatureSoundGens(ri))
		playSound(ri, "Body Fall Medium");
	logf("combat: %s died (%s)", r.id.c_str(), r.deathGroup);
}

// Health gone, whatever took it (blows, spells, traps, falls, scripts)
void Session::playerDies()
{
	PlayerStats& s = w.stats;
	if (testGod)
	{
		s.health = s.healthMax;
		logf("test: god mode kept the player alive");
		return;
	}
	s.health = 0.0f;
	playerDead = true;
	for (auto& r : w.refs)
		r.ai = AI_IDLE;
	logf("combat: player died");
	// (the saves are listed here once: reading them every frame of the screen cost 70 ms a frame)
	deathSave.clear();
	u64 newest = 0;
	std::vector<SaveInfo> saves = savesList(dataDir);
	for (const SaveInfo& sv : saves)
		if (!sv.bundled && (deathSave.empty() || sv.time > newest))
		{
			deathSave = sv.path;
			newest = sv.time;
		}
	deathAnySave = !saves.empty();
	openScreen(SCR_DEATH);
}

// Its collision box's half length (OpenMW's getHalfExtents().y(), what getDistanceToBounds takes off): a creature's
// "Bounding Box" node, people's base_anim.nif box (28.5), x its scale
float Session::actorHalfLength(int ri)
{
	const Ref& r = w.refs[ri];
	if (r.actor < 0)
		return 0.0f;
	const ActorDef& def = w.game.actors[r.actor];
	float s = r.scale > 0.0f ? r.scale : 1.0f;
	if (const Actor* a = w.actorOf(ri))
		s = sqrtf(a->place[0] * a->place[0] + a->place[4] * a->place[4] + a->place[8] * a->place[8]);
	return (def.hasBox ? def.box[3] : kPlayerHalfLength) * s;
}

// Someone siding with one who fights the player takes up the fight (OpenMW's Actors::engageCombat). Siding is
// following or escorting someone, being followed or escorted, and so on round (getActorsSidingWith through its
// SidingCache: allies of allies): a leader and all who follow them are one side. Gothren's two dremora follow him about
// his tower: the player strikes one, and Gothren and the other dremora join it. At once when the player struck one of
// the side (their hit attempt actor; OpenMW's actorAttacked sets the victim's side on the attacker the same way), else
// once they notice the player (the awareness check, with line of sight). Not the player's own followers: they side with
// the player
static int sideLeader(const World& w, int i)
{
	int at = i;
	for (int link = 0; link < 4; link++)
	{
		const Ref& r = w.refs[at];
		if ((r.aiPackage != AIPKG_FOLLOW && r.aiPackage != AIPKG_ESCORT) || r.aiTarget.empty() || r.aiTarget == "player")
			break;
		int next = w.findRef(r.aiTarget);
		if (next < 0 || next == i || w.refs[next].dead || w.refs[next].actor < 0)
			break;
		at = next;
	}
	return at;
}

bool Session::sidesInPlayersFight(int i)
{
	const Ref& r = w.refs[i];
	if (r.dead || r.ally || w.followsPlayer(i))
		return false;
	int leader = sideLeader(w, i), side = -1;
	bool alone = leader == i;
	for (int a : w.loadedActors)
	{
		const Ref& o = w.refs[a];
		if (a == i || o.dead || o.ai != AI_COMBAT || o.duelFoe >= 0 || !w.active(a))
			continue;
		// (one with no leader is a side only with those who follow it)
		int theirs = sideLeader(w, a);
		if (theirs == leader && !(alone && theirs == a))
		{
			side = a;
			if (o.attacked)
				return true;
		}
	}
	if (side < 0)
		return false;
	float head[3] = { r.pos[0], r.pos[1], r.pos[2] + 110.0f }, eye[3] = { w.player.feet[0], w.player.feet[1], playerEyeZ(w.player) };
	return npcAware(i) && w.lineOfSight(head, eye);
}

// ... and one siding with someone who fights another actor (StartCombat on it) takes up that fight too: OpenMW's
// engageCombat runs for every pair of actors in range, not only against the player. One whose side has someone in
// combat with actor 2 becomes aggressive to it, and starts combat once aware of it (line of sight; its awareness
// check always passes on an actor that isn't sneaking or hidden by magic). Bamz-Amschend's Hearthfire Hall: the
// hulking fabricant and the steam centurion leaders StartCombat on each other, and those following each join in.
// The foe it takes up, or -1
int Session::sidesInActorsFight(int i)
{
	const Ref& r = w.refs[i];
	if (r.dead || r.ally)
		return -1;
	// Those in such a fight, listed once a frame: every idle actor asks, and the scan of every loaded actor for each of
	// them cost the New 3DS (no cadence there) a few ms a frame in a town for nothing; most of the time nobody is
	if (actorDuelsFrame != w.frame)
	{
		actorDuelsFrame = w.frame;
		actorDuels.clear();
		for (int a : w.loadedActors)
		{
			const Ref& o = w.refs[a];
			if (!o.dead && o.duelFoe >= 0 && w.active(a))
				actorDuels.push_back(a);
		}
	}
	// (its side worked out only once someone is in such a fight)
	int leader = -2;
	for (int a : actorDuels)
	{
		// (the list is a frame's: a load in between may have left numbers past the references, or a fight ended since)
		if (a == i || a >= (int)w.refs.size())
			continue;
		const Ref& o = w.refs[a];
		if (o.dead || o.duelFoe < 0 || o.actor < 0)
			continue;
		if (leader == -2)
		{
			if (w.followsPlayer(i))
				return -1;
			leader = sideLeader(w, i);
		}
		if (sideLeader(w, a) != leader)
			continue;
		int foe = o.duelFoe;
		const Ref& f = w.refs[foe];
		if (foe == i || f.dead || f.actor < 0 || !f.visible() || sideLeader(w, foe) == leader || !w.sameSpace(i, foe))
			continue;
		// (OpenMW: within the actors' processing range, 7168 units, then line of sight; Invisibility or Chameleon
		// hides the foe as from the player)
		float dx = f.pos[0] - r.pos[0], dy = f.pos[1] - r.pos[1], dz = f.pos[2] - r.pos[2];
		if (dx * dx + dy * dy + dz * dz > 7168.0f * 7168.0f || w.actorEffect(foe, 39) > 0.0f || w.actorEffect(foe, 40) >= 75.0f)
			continue;
		float head[3] = { r.pos[0], r.pos[1], r.pos[2] + 110.0f }, at[3] = { f.pos[0], f.pos[1], f.pos[2] + 110.0f };
		if (w.lineOfSight(head, at))
			return foe;
	}
	return -1;
}

// ---- Summoned allies

// The nearest actor fighting the player within 1500: fought as any fight between two actors is (npcDuel: its reach
// from the edges, the wind-up, the blow at the attack's hit with a hit roll and armour), as OpenMW gives the player's
// followers and summons a combat package against whoever fights the player. It struck at once every 1.2 s from 120
// away, never missing. With nobody to fight it follows the player
void Session::allyFight(int ri, float dt)
{
	Ref& r = w.refs[ri];
	int foe = -1;
	float best = 1500.0f;
	w.forLoadedActors([&](int i) {
		const Ref& o = w.refs[i];
		if (i == ri || o.dead || o.ally || o.ai != AI_COMBAT)
			return;
		float dx = o.pos[0] - r.pos[0], dy = o.pos[1] - r.pos[1], d = sqrtf(dx * dx + dy * dy);
		if (d < best)
		{
			best = d;
			foe = i;
		}
	});
	if (foe < 0)
	{
		npcPackage(ri, dt);
		return;
	}
	r.duelFoe = foe;
	npcDuel(ri, dt);
}

// OpenMW's InventoryStore: clothing or armour added to an NPC is weighed for wearing at once (Falura Llervu's bride
// clothes, B3_ZainabBride, by AddItem). The looks are baked, so only what a script gives is kept to weigh: updateDress
void World::scriptGaveWear(Ref& r, const std::string& id)
{
	const Object* o = game.object(id);
	if (r.actor < 0 || game.actors[r.actor].creature || !o || (o->recType != REC_CLOT && o->recType != REC_ARMO))
		return;
	std::string all = r.wornGiven.str(), low = lower(id);
	if (("|" + all + "|").find("|" + low + "|") == std::string::npos)
		r.wornGiven = all.empty() ? low : all + "|" + low;
}

// One more to fight, kept by id so it lasts through a save and the cell leaving memory (OpenMW's AiCombat packages)
void World::duelAdd(Ref& r, const std::string& id)
{
	std::string all = r.duelWith.str();
	if (("|" + all + "|").find("|" + id + "|") == std::string::npos)
		r.duelWith = all.empty() ? id : all + "|" + id;
}

// The nearest of those it was set on who is here to fight (OpenMW's AiSequence goes for the nearest target); the dead
// and the disabled come off the list (AiCombat ends on them), those elsewhere stay. -1: none now
int Session::duelNext(int ri)
{
	Ref& r = w.refs[ri];
	std::string left, all = r.duelWith.str();
	int best = -1;
	float bestD = 1e30f;
	for (size_t at = 0; at <= all.size();)
	{
		size_t end = std::min(all.find('|', at), all.size());
		std::string id = all.substr(at, end - at);
		at = end + 1;
		int f = w.findRef(id);
		if (f >= 0 && (w.refs[f].dead || !w.refs[f].visible()))
			continue;
		left += (left.empty() ? "" : "|") + id;
		if (f < 0 || f == ri || !w.sameSpace(f, ri))
			continue;
		float dx = w.refs[f].pos[0] - r.pos[0], dy = w.refs[f].pos[1] - r.pos[1], d = dx * dx + dy * dy;
		if (d < bestD)
		{
			bestD = d;
			best = f;
		}
	}
	if (left != all)
		r.duelWith = left;
	return best;
}

// StartCombat on another actor (not the player): OpenMW gives it a combat package with that actor as the target. It
// walks up to its foe and swings (hit chance, damage and armor as for a blow on the player, no block or crit), the
// foe takes up the fight against it, and a death ends it, or the foe being disabled (AiCombat ends on a target not
// enabled). The player's own fights come first (AI_COMBAT: npcCombat)
void Session::npcDuel(int ri, float dt)
{
	Ref& r = w.refs[ri];
	const int fi = r.duelFoe;
	if (fi < 0 || fi >= (int)w.refs.size() || w.refs[fi].dead || w.refs[fi].actor < 0 || !w.refs[fi].visible() || !w.sameSpace(fi, ri))
	{
		r.duelFoe = -1;
		r.hitAt = -1.0f;
		if (Actor* a = w.actorOf(ri))
			a->showWeapon = false;
		return;
	}
	Ref& f = w.refs[fi];
	const ActorDef& def = w.game.actors[r.actor];
	const Object* wpn = w.game.object(r.weapon);
	if (wpn && (wpn->recType != REC_WEAP || isRanged(wpn)))
		wpn = nullptr;
	Actor* a = w.actorOf(ri);
	ActorSet* set = w.actorsOf(ri);
	if (f.duelFoe < 0 && f.ai != AI_COMBAT)
	{
		f.duelFoe = ri;                                  // whoever is struck back at takes up the fight
		w.duelAdd(f, r.idLower.str());
	}
	if (r.knockTimer > 0.0f)
		return;                                          // (npcKnockUpdate)
	float dx = f.pos[0] - r.pos[0], dy = f.pos[1] - r.pos[1], dist = sqrtf(dx * dx + dy * dy);
	float diff = angleDiff(atan2f(dx, dy), r.rot[2]);
	r.rot[2] += fmaxf(-kTurnSpeed * dt, fminf(kTurnSpeed * dt, diff));
	r.moved = true;
	if (a)
		a->showWeapon = wpn != nullptr;
	const float meleeAt = actorMeleeReach(w, r, wpn, def.creature);
	float reach = meleeAt + actorHalfLength(ri) + actorHalfLength(fi);   // (npcCombat)
	bool attacking = r.hitAt >= 0.0f;
	Cell* cell = w.cellOf(ri);
	// (one that flies or swims: within its reach up or down too, npcCombat)
	float level = cell && zMoverTop(w, r, *cell) > -1e8f ? meleeAt : 180.0f;
	if (!attacking && (dist > reach * 0.9f || fabsf(f.pos[2] - r.pos[2]) >= level))
	{
		r.sideStep = 0;
		r.backingUp = false;
		npcMoveTo(ri, f.pos, actorRunSpeed(ri), dt, false);
		if (a && !actorPlay(*set, *a, stanceGroup(*set, *a, "RunForward", wpn).c_str(), ANIM_LOOP))
			actorPlay(*set, *a, "WalkForward", ANIM_LOOP);
	}
	else
	{
		bool stepped = cell && combatMove(ri, *cell, dist, diff, false, w.game.object(f.weapon), dt);
		if (!stepped && a && (a->mode == ANIM_LOOP || a->mode == ANIM_IDLE))
		{
			// ready to strike: the weapon's stance (its idles otherwise, left to run on)
			std::string idle = stanceGroup(*set, *a, "Idle", wpn);
			if (idle != "Idle")
				actorPlay(*set, *a, idle.c_str(), ANIM_LOOP);
			else if (a->mode == ANIM_LOOP)
				actorPlay(*set, *a, "Idle", ANIM_IDLE);
		}
		r.attackTimer -= dt;
		if (!attacking && r.attackTimer <= 0.0f && fabsf(diff) < 0.6f)
		{
			float windup = 0.35f, length = 1.0f;
			if (a && actorPlay(*set, *a, blowGroup(*set, *a, r, wpn).c_str(), ANIM_ONCE))
			{
				const AnimGroup& g = actorSkeleton(*set, a->skeleton).groups[a->group];
				windup = g.loopStart - g.start;
				length = g.stop - g.start;
			}
			r.hitAt = w.time + windup;
			r.attackTimer = length + 0.4f + frand() * 0.8f / fmaxf(0.5f, wpn ? wpn->speed : 1.0f);
		}
	}
	if (r.hitAt >= 0.0f && w.time >= r.hitAt)
	{
		r.hitAt = -1.0f;
		if (dist < reach && fabsf(f.pos[2] - r.pos[2]) < meleeAt && fabsf(angleDiff(atan2f(dx, dy), r.rot[2])) < hitAngle(w))
		{
			float charge = frand();
			r.fatigue -= w.game.gmstf("ffatigueattackbase", 2.0f) + (wpn ? wpn->weight : 0.0f) * charge * w.game.gmstf("fweaponfatiguemult", 0.25f);
			float chance = roundf(attackTermOf(attackSkill(w, ri, wpn), w.actorAttribute(ri, ATTR_AGILITY), w.actorAttribute(ri, ATTR_LUCK),
				r.fatigue, r.fatigueMax, w.actorEffect(ri, 117), w.actorEffect(ri, 47))
				- npcDefense(fi, f.knockTimer > 0.0f || w.actorEffect(fi, 45) > 0.0f));
			BlowRoll roll = rollBlow(chance, false, false);
			if (a)
				attackFollowThrough(*set, *a, roll.lands ? charge : 0.0f);
			if (!roll.lands)
				playSound(ri, charge > 0.6f ? "SwishL" : "SwishM");
			else
			{
				blowSound(fi, roll);
				// HitOnMe: the weapon that hit it, whoever held it (OpenMW's onHit sets the last hit object for any attacker):
				// Valbrandr Barrow's draugr tells Ingmar's axe from the player's blows so
				f.hitBy = wpn ? lower(wpn->id) : std::string();
				bool fatigueOnly = false;
				float dmg;
				if (def.creature && (wpn || !def.attack.empty()))
					dmg = creatureDamage(def, wpn, charge, r.attackKind) * roll.damage;
				else if (wpn)
					dmg = weaponDamage(wpn, r.attackKind, charge, w.actorAttribute(ri, ATTR_STRENGTH)) * roll.damage
						* w.silverOnWerewolf(wpn, fi);
				else    // fists tire (health only on someone down; a werewolf's claws always wound)
				{
					float lo = w.game.gmstf("fminhandtohandmult", 0.1f), hi = w.game.gmstf("fmaxhandtohandmult", 0.5f);
					dmg = w.actorSkill(ri, SKILL_HAND_TO_HAND) * (lo + (hi - lo) * charge);
					if (w.isWerewolf(ri))
						dmg = w.werewolfClaw(dmg) * roll.damage;
					else if (f.knockTimer > 0.0f)
						dmg *= w.game.gmstf("fhandtohandhealthper", 0.1f);
					else
						fatigueOnly = true;
				}
				if (!fatigueOnly)
				{
					if (f.knockTimer > 0.0f && w.actorEffect(fi, 45) <= 0.0f)
						dmg *= w.game.gmstf("fcombatkodamagemult", 1.5f);
					dmg = fmaxf(1.0f, applyArmor(dmg, f.armor + w.actorEffect(fi, 3)));
				}
				logf("combat: %s hits %s for %.1f%s", r.id.c_str(), f.id.c_str(), dmg, fatigueOnly ? " fatigue" : "");
				if (!fatigueOnly && f.health - dmg <= 0.0f)
				{
					f.health = 0.0f;
					killNpc(fi, false);              // (a duel's death is nobody's murder)
				}
				else
					damageNpc(fi, dmg, fatigueOnly);
			}
		}
		else if (a)
			attackFollowThrough(*set, *a, frand());
		if (f.dead)
		{
			r.duelFoe = -1;
			if (a)
				a->showWeapon = false;
		}
	}
	w.syncActor(ri);
}

// Guards go for hostile creatures (OpenMW's engageCombat, as Morrowind does): a creature in a fight within fAlarmRadius
// of a Guard-class NPC, whose Fight towards the player reaches 100, unless the guard or the creature is calmed or the
// creature follows or escorts someone. The nearest such creature, or -1
int Session::guardFoe(int ri)
{
	const Ref& r = w.refs[ri];
	if (strcasecmp(w.game.actors[r.actor].cls.c_str(), "guard") != 0 || w.actorEffect(ri, 49) > 0.0f || r.calmUntil > w.time)
		return -1;
	const float radius = w.game.gmstf("falarmradius", 2000.0f);
	int best = -1;
	float bestD = radius * radius;
	for (int ci : w.loadedActors)
	{
		const Ref& c = w.refs[ci];
		if (ci == ri || c.actor < 0 || c.dead || !c.visible() || !w.active(ci) || c.ally || !w.game.actors[c.actor].creature)
			continue;
		if (c.ai != AI_COMBAT && c.duelFoe < 0)
			continue;                        // not fighting anyone
		if ((c.aiPackage == AIPKG_FOLLOW || c.aiPackage == AIPKG_ESCORT) && !c.aiDone)
			continue;
		if (w.actorEffect(ci, 50) > 0.0f || c.calmUntil > w.time || !w.sameSpace(ci, ri))
			continue;
		float dx = c.pos[0] - r.pos[0], dy = c.pos[1] - r.pos[1], dz = c.pos[2] - r.pos[2], d = dx * dx + dy * dy + dz * dz;
		if (d > bestD || fightTermOf(ci, w.distanceToPlayer(ci)) < 100.0f)
			continue;
		best = ci;
		bestD = d;
	}
	return best;
}

bool World::followsPlayer(int ri) const
{
	if (ri < 0 || ri >= (int)refs.size() || refs[ri].cell < 0 || refs[ri].dead || refs[ri].actor < 0)
		return false;
	const Ref& r = refs[ri];
	if ((r.aiPackage == AIPKG_FOLLOW || r.aiPackage == AIPKG_ESCORT) && r.aiTarget == "player")
		return true;
	// one following someone who follows the player counts too (OpenMW's getActorsFollowing takes followers of
	// followers): Bloodmoon's colony miners follow Gidar Verothan, who follows the player (a few links at most)
	if (r.aiPackage == AIPKG_FOLLOW && !r.aiTarget.empty())
	{
		int at = ri;
		for (int link = 0; link < 4; link++)
		{
			const Ref& f = refs[at];
			if (f.aiPackage != AIPKG_FOLLOW && f.aiPackage != AIPKG_ESCORT)
				return false;
			if (f.aiTarget == "player")
				return true;
			int next = findRef(f.aiTarget);
			if (next < 0 || next == ri || refs[next].dead || refs[next].actor < 0)
				return false;
			at = next;
		}
	}
	for (auto& e : effects)
		if (e.ref == ri)
			return true;
	return false;
}

void World::detachActor(int ri)
{
	Ref& r = refs[ri];
	ActorSet* set = r.anim >= 0 || r.cellActor >= 0 ? actorsOf(ri) : nullptr;
	Cell* cell = r.cellActor >= 0 ? cellOf(ri) : nullptr;
	if (set && r.anim >= 0 && r.anim < (int)set->actors.size())
		set->actors[r.anim].ref = -1;          // no longer drawn
	if (cell && r.cellActor >= 0 && r.cellActor < (int)cell->actors.size())
		cell->actors[r.cellActor].radius = 0.0f;   // nor in the way
	r.anim = r.cellActor = -1;
}

// A creature's soul goes into the smallest empty soul gem that holds it (capacity: the gem's value
// x fSoulgemMult)
bool World::trapSoul(const std::string& creature, int soul)
{
	int best = -1;
	float bestCap = 1e30f;
	for (size_t i = 0; i < inventory.size(); i++)
	{
		const InventoryItem& it = inventory[i];
		if (!it.soul.empty() || it.id.compare(0, 13, "misc_soulgem_") != 0)
			continue;
		const Object* o = game.object(it);
		float cap = (o ? o->value : 0) * game.gmstf("fsoulgemmult", 3.0f);
		if (cap >= soul && cap < bestCap)
		{
			best = i;
			bestCap = cap;
		}
	}
	if (best < 0)
		return false;
	std::string gem = inventory[best].id;
	removeItem(gem, 1);
	InventoryItem filled = { gem, 1, false };
	filled.soul = lower(creature);
	addStack(filled);
	return true;
}

// NPCs greet the player with a "Hello" voice line when they come close
void Session::greetings(float dt)
{
	// (looked up once per game data: a scan of every topic)
	static const Topic* hello = nullptr;
	static const GameData* helloData = nullptr;
	static u32 helloGen = ~0u;
	if (helloData != &w.game || helloGen != g_gameGeneration)
	{
		hello = w.game.topic("Hello");
		helloData = &w.game;
		helloGen = g_gameGeneration;
	}
	// Nobody greets during scripted scenes (controls taken away)
	if (!hello || !w.controlsEnabled)
		return;
	// OpenMW's updateGreetingState: an actor wandering, travelling or with no package, not in combat, swimming or
	// paralyzed, greets once when the player is within AI Hello x iGreetDistanceMultiplier, in sight and noticed; it
	// greets again only after the player has gone fGreetDistanceReset away
	float reset = w.game.gmstf("fgreetdistancereset", 512.0f);
	for (int i : w.loadedActors)
	{
		Ref& r = w.refs[i];
		if (r.actor < 0 || !w.active(i) || !r.visible() || r.dead)
			continue;
		// (each person every fourth frame: one in range who can't see the player cast a ray every frame)
		if ((w.frame + i) % 4 != 0 && cadenceOn(CAD_GREET))
			continue;
		float d = w.distanceToPlayer(i);
		if (r.greeted && d >= reset)
			r.greeted = false;
		if (r.greeted || r.ai == AI_COMBAT || r.helloTimer > 0.0f || !sayDone(i) || (w.actorOf(i) && w.actorOf(i)->swimming)
			|| (r.aiPackage != AIPKG_NONE && r.aiPackage != AIPKG_WANDER && r.aiPackage != AIPKG_TRAVEL
				&& r.aiPackage != AIPKG_IDLE)
			|| w.actorEffect(i, 45) > 0.0f || r.knockTimer > 0.0f)
			continue;
		int helloSetting = r.hello >= 0 ? r.hello : w.game.actors[r.actor].hello;
		if (helloSetting <= 0 || d > helloSetting * w.game.gmstf("igreetdistancemultiplier", 6.0f))
			continue;
		float head[3] = { r.pos[0], r.pos[1], r.pos[2] + 110.0f }, eye[3] = { w.player.feet[0], w.player.feet[1], playerEyeZ(w.player) };
		if (!w.lineOfSight(head, eye) || !awarenessCheck(i))
			continue;
		const Info* info = dialogueVoiced(w, *hello, i);
		r.greeted = true;
		r.helloTimer = 2.0f;
		if (info && !info->sound.empty())
			say(i, info->sound, dialogueSubstitute(w, info->text, i));
	}
}

// A held light burns down (OpenMW's updateEquippedLight): its time left (the stack's charge; -1 a fresh one) less the
// frame's; one that burns out is gone, and the next of the stack is lit
void Session::burnHeldLight(float dt)
{
	for (size_t i = 0; i < w.inventory.size(); i++)
	{
		InventoryItem& it = w.inventory[i];
		const Object* o = it.equipped ? w.game.object(it) : nullptr;
		if (!o || o->recType != REC_LIGH || o->lightTime <= 0.0f)
			continue;
		float left = (it.charge < 0.0f ? o->lightTime : it.charge) - dt;
		if (left > 0.0f)
		{
			it.charge = left;
			break;
		}
		logf("light: %s burned out", it.id.c_str());
		it.charge = -1.0f;
		std::string id = it.id;
		if (--it.count <= 0)
			w.inventory.erase(w.inventory.begin() + i);
		w.itemLeft(id);
		break;
	}
}
