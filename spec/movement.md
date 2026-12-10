# Movement

Mirrors the OpenMW wiki page *Research:Movement*. Rules read from OpenMW's `mwclass/npc.cpp` (`getMaxSpeed`,
`getWalkSpeed`, `getRunSpeed`, `getSwimSpeed`, `getJump`), `mwclass/creature.cpp`, `mwclass/actor.hpp`
(`getSwimSpeedImpl`, `getCurrentSpeed`), `mwworld/class.cpp` (`getNormalizedEncumbrance`) and
`components/misc/constants.hpp`. In our words.

## Speeds

- **Walk (NPC / player):** `fMinWalkSpeed + 0.01 x Speed x (fMaxWalkSpeed - fMinWalkSpeed)`, times `(1 -
  fEncumberedMoveEffect x load)` (load = encumbrance / capacity), not below 0. Sneaking: x `fSneakSpeedMultiplier`.
  Encumbrance (`Actor::getEncumbrance`): the pack's weight less Feather plus Burden, never below 0 (0 as a werewolf);
  capacity `fEncumbranceStrMult x Strength`. The inventory shows encumbrance (rounded up) over capacity: it showed the
  bare pack weight, so a worn Feather ring looked as if it did nothing (`bug-constant-feather-bound`).
- **Run:** walk x `(0.01 x Athletics x fAthleticsRunBonus + fBaseRunMultiplier)`. Sneaking never runs.
- **Swim:** (run or walk) x `(1 + 0.01 x Swift Swim)` x `(fSwimRunBase + 0.01 x Athletics x fSwimRunAthleticsMult)`.
- **Fly (Levitate, or a flying creature):** `fMinFlySpeed + 0.01 x (Speed + Levitate) x (fMaxFlySpeed -
  fMinFlySpeed)`, times the encumbrance term.
- **Race weight (people):** every pace of an NPC or the player is scaled by the race's weight for their sex (Orc man
  1.35, woman 1.1; Nord 1.25 / 1.0; Imperial 1.25 / 0.95; Redguard and Argonian 1.1 / 1.0; Dark Elf, Breton 1.0 / 0.9;
  Wood Elf 0.95 / 0.9; Khajiit 1.0 / 0.95; High Elf 1.0), unless the "normalise race speed" setting is on (this game
  has no such setting). `CharacterController::update` multiplies the movement by it, and by the reference's own scale
  (`SetScale`) for everyone (2026-10-27, `bug-race-weight-speed`). The converter already wrote the weights; the engine
  read none before.
- **Creatures:** walk `fMinWalkSpeedCreature + 0.01 x Speed x (fMaxWalkSpeedCreature - fMinWalkSpeedCreature)`. A
  creature that does not fly runs its RUN cycle sped up by its walking speed over its WALK cycle's pace (`refreshMovementAnims`:
  "MW uses the Walk animation to calculate the animation velocity even if we are running"): a grey wolf (Speed 40) walks
  123 and runs about 400 (`bug-creature-run-speed`); one whose walk cycle does not move runs its run cycle's own pace x
  its size; fliers and creatures without a moving run cycle run at their walking speed. Swim as above from walk.
- **Spawned creatures' size:** a creature record's scale (Grizzly 1.5, big horkers 1.5, frost giant 1.2) applies to ones
  spawned (leveled lists, summons, PlaceAtMe) as it does to ones placed in a cell (`bug-spawned-scale`).
- **Over the limit** (load > 1): speed 0, levitating or not, and no jump.
- **Paralyzed, knocked down or dead:** 0.
- Strafing only (sideways): x 0.75.
- Storm wind: walking into an ash storm or blizzard is slower by `fStromWalkMult` x the angle to the wind.

## Movement cycles and morphs (2026-10-20)

- A walk / run / sneak / swim cycle left off is taken up where it stopped when the same group plays next (OpenMW's
  `CharacterController::refreshMovementAnims`: "start it from the point it ended"). Ours started the cycle over each
  time: a fighter's 0.1 to 0.2 s side steps and a chase taken up again replayed the cycle's first quick steps, a shuffle.
  `bug-fight-shuffle` tests it.
- A mesh's own morphs (`NiGeomMorpherController`) run on the playing group's time when the mesh has no Talk / Blink keys
  (OpenMW drives a mesh's controllers from the animation's time). Only heads' talk and blink ranges moved a morph, so the
  Kwama Forager, all morph and no skin, slid along stiff. `issue-60` tests it.

## Jump

    a = min(Acrobatics, 50), b = max(0, Acrobatics - 50)
    x = fJumpAcrobaticsBase + (a / 15) ^ fJumpAcroMultiplier + 3 b x fJumpAcroMultiplier + 64 x Jump
    x x= fJumpEncumbranceBase + fJumpEncumbranceMultiplier x (1 - load)
    x x= fJumpRunMultiplier while running;  x x= fatigue term
    vertical speed = (x + gravity) / 3,   gravity = 8.96 m/s^2 x 69.99 units/m = 627 units/s^2

Moving, the take-off goes along the move direction at 0.707 of that, up and forward.

In the air (OpenMW's `CharacterController::updateState` and `MovementSolver`): the take-off's speed along the ground
is kept until landing (inertia), and the pad adds only `min(1, fJumpMoveBase + fJumpMoveMult x Acrobatics / 100)` of
the run speed on top. A standing jump has no inertia. Landing, swimming, levitating and doors / travel end it. This is
what makes the speedrunners' jump (Fortify Speed, Scroll of Icarian Flight, run and jump) cover whole cells.

## Levitation

Levitate is read while it lasts (`Player::levitate`): flying where the view points at `fMinFlySpeed` to
`fMaxFlySpeed` by Speed + Levitate, up with R / B, down with L, with collision like walking.

## Fatigue spent moving

Per second: running `fFatigueRunBase + load x fFatigueRunMult`, swimming (running / walking) `fFatigueSwimRunBase /
fFatigueSwimWalkBase + load x ...Mult`, sneaking `fFatigueSneakBase + load x fFatigueSneakMult`; each jump
`fFatigueJumpBase + load x fFatigueJumpMult`. Athletics trains per second running (use 0) or swimming (use 1).

## Footsteps

Each step plays by where the walker is (`Npc::getSoundIdFromSndGen`): flying, none; swimming, `Swim Left` / `Swim Right`;
feet under the water's surface, `FootWaterLeft` / `FootWaterRight`; else on the ground by the boots: none (or shoes),
`FootBareLeft` / `FootBareRight`; boots by their armor skill, `FootLight`, `FootMed`, `FootHeavy` + `Left` / `Right`.

A step comes where the moving animation's `SoundGen: Left` / `Right` keys fall, and OpenMW plays that animation at the
speed the walker goes, so on the ground a step comes every so far walked. base_anim.nif's cycles, each the group's
loop (Loop Start to Loop Stop, where it plays on): walking carries the body 203.5 units (right foot at 0.133 of the
loop, left at 0.667), running 263.6 (0.357, 0.857: half a loop apart), sneaking 124.1 (0.130, 0.565). Swimming steps
every 0.65 s. Ours stepped every 0.42 s at any pace, barefoot whatever was worn (2026-10-24); then placed the keys by
the group's whole Start..Stop span, which limped the run 35 / 65 (2026-10-25). Every step plays at OpenMW's footsteps
volume, 0.2 of the sound's own ([Sound] footsteps volume; MWSound::Type::Foot): ours played them at full volume.
Tests: `issue-27`, `bug-footsteps-gait`, `bug-footsteps-run-even`, `bug-footsteps-walk-even`, `bug-footsteps-sneak-even`,
`bug-footsteps-volume`.

### Creatures' noises (2026-12-08, issue 144)

A creature's animations carry `SoundGen: <kind>` keys: `Left` / `Right` (steps), `SwimLeft` / `SwimRight`, `Moan`
(idles, knocked down), `Roar` (attacks), `Scream` (hits, knocked down, deaths) and `Land` (deaths). As the animation
passes one, the creature plays one of its sounds of that kind at random (`CharacterController::handleTextKey`,
`Creature::getSoundIdFromSndGen`). The sounds are the SNDG records: the creature's own of that kind; without any, those
of the first other creature with the same model in the game's record order (OpenMW's store keeps it), even when that
one has none: the diseased mudcrab and scrib sound like their healthy kin, the diseased rat (which comes before the rat)
generic; without those, the generic record of the kind (`Default Roar`, `Body Fall Medium`, `FootBareLeft` ...). Steps
play only on the ground, at the footsteps volume, swim strokes in water, none while the creature flies (a cliff
racer's wing beats carry `Left` / `Right` keys but make no sound). People's `Moan`, `Roar`, `Scream` and `Land` keys
play nothing (`Npc::getSoundIdFromSndGen`). Ours converted no SNDG records and read no SoundGen keys: every creature
was silent but for its model's plain `Sound:` keys (the centurions, the ghosts), and every death and knockdown played
`Body Fall Medium` instead of the creature's own keys. People keep that fall sound (OpenMW plays them none). Water
walking's strokes are not played. Test: `issue-144`.

## The camera: first / third person and the view key held (2026-11-08, issue 102)

OpenMW's `scripts/omw/camera/camera.lua` (`updatePOV`, `zoom`) and `mwrender/camera.cpp`. Our view key is SELECT.

- A tap switches first / third person when the key is let go, if it was held no longer than 0.25 s (`switchLimit`).
- Held in third person, the camera goes at once into preview: the look turns the camera round the player, who
  doesn't turn. Held in first person, preview starts once the key has been held past 0.25 s.
- Let go, the view is the one it was before the key went down (or the other one after a tap), and the camera is
  behind the player again.
- Zoom (OpenMW's Zoom3rdPerson, the mouse wheel) changes the third-person distance, 30 to the Maximum Camera
  Distance setting (800 by default), and the distance is kept. OpenMW zooms in first person too (out of it into third)
  and keeps the distance in saves.

Ours (`Session::povUpdate`, `viewCamera`): the same tap and hold. While held, the look (the C-stick, the D-pad where it
looks, gyro aim, a stylus slide) and the Circle Pad's left / right turn and tilt the camera, and the Circle Pad's
up / down zooms (it has no wheel, and nothing else is free while the player stands still); the player doesn't walk
meanwhile, and the crosshair and the name under it are hidden. The zoom is 60 to 800 (nearer, our camera, which turns
round a point over the head, sees into it), 220 by default, kept until the game is closed, not in saves (differs, kept).
`issue-102` checks it.

## Findings (2026-09-29)

1. **Levitation speed** was the run speed x `(0.3 + Levitate / 50)`, at most 2x; OpenMW: `fMinFlySpeed` to
   `fMaxFlySpeed` by Speed + Levitate. (`Player::flySpeed`, set in `Session`.)
2. **Over-encumbered while levitating** could still fly; OpenMW: speed 0. Jumping over the limit was allowed; OpenMW:
   no jump.
3. **`fJumpRunMultiplier`** was applied to every jump; OpenMW only while running.
4. **NPC and creature speeds** were constants (walk 110, chase 260, flee 280, fighting ally 250, guard 200); now by each
   actor's Speed and Athletics (`Session::actorWalkSpeed` / `actorRunSpeed`), creatures running at walking speed.
5. **NPC arrows and thrown weapons** flew at a fixed 2500 / 1000; now `fProjectileMin/MaxSpeed`,
   `fThrownWeaponMin/MaxSpeed` by the draw, as the player's.

## Findings (2026-10-07, while planning the uber quest tests)

6. **Levitate went through walls.** The effect switched on the free fly mode (`Player::flying`): a fixed 300
   units/s, no collision, through any wall. Now only `Player::levitate` (the collision-checked path, the
   `fMinFlySpeed` / `fMaxFlySpeed` speed of finding 1). Test: `bug-levitate-noclip` (the player flew 1210 units
   backwards through the Balmora guild's entrance wall before; stops after 118 now).
7. **Jumps had no momentum.** A running jump went straight up at the full jump speed and the pad steered the whole
   run speed in the air; standing still in the air stopped dead. Now the 45-degree take-off, inertia until landing,
   and `fJumpMoveBase` / `fJumpMoveMult` air control. Test: `bug-jump-momentum` (29 units covered before, 3222 after).
   The "falling for over 3 s" monitor now leaves a jump's flight alone (an Icarian Flight jump is long).
8. **Levitating in the water** stayed at the surface: swimming won over levitation. OpenMW's flying actors fly in
   and out of the water. Now levitation wins (`Player::swimming` cleared while levitating). Test:
   `bug-levitate-water`.

Test: `openmw-spec-movement` (generated): run speed from Speed and Athletics; jump speed from Acrobatics, Jump, load,
running and fatigue (`Session::runSpeedFor`, `jumpSpeedFor`). EXPECT kinds `npcwalk:<id>` / `npcrun:<id>` exist for
hand-written checks.

## Steep faces (2026-10-07, uber bug 68)

The floor test takes only faces up to 60 degrees as floor; steeper ones are walls. A body falling onto the ridge
between two steep faces (Ascadian Isles, `terrain_rock_ai_08` / `_10`) found no floor and its fall step was refused by
the never-through-a-surface check, so it hung in the air for good. Now such a refused fall step pushes the low body
sphere out of the face in 3D and takes the sideways part: the body slides off the ridge and lands, as OpenMW's
actors slide down a slope too steep to stand on (`bug-fall-steep-ridge`).

A fast fall onto land too steep to walk on (2026-10-20, Ascadian Isles hill at 32400 -33200) went through it: the
feet passed the face in one frame (it is no floor), and the chest's ray met it the frame after, when the face was
more than a step over the feet, out of the floor test's reach. The body fell inside the hill to the sea. Now the
feet crossing the land straight down from where they were count as meeting it, and the body is put on it and slides
off as above (`bug-fall-through-steep-hill`).

## Steepest walkable ground (2026-10-09)

The player walks on ground up to 46 degrees (OpenMW's `Constants::sMaxSlope`, used by its movement solver's
`isWalkableSlope` and the stepper); anything steeper is a wall it slides down. Ours took 60 degrees for every floor,
so the player walked up hills OpenMW stops at. Now the player's floor test uses 46 (`kWalkSlope`); placing items,
snapping things to the ground and the floor resting actors stand on keep 60. Step height is 34 in both
(`sStepSizeUp`, `kStepUp`).

## Falling against a face (2026-10-09)

Falling with the pad held into a rock face, the chest went into the face, so the never-through-a-surface check undid
the step, fall and push together, and the body hung in the air for good (Gnisis, by the Arvs-Drelen door). OpenMW's
solver clips the velocity at what it hits and gravity goes on. Now such a refused step in the air falls straight down
from where it was: only a face under the feet stops it (a ledge the body already straddles does not), a walkable one
lands it, and one too steep to stand on holds the feet while the body slides off, the slide growing with the fall speed
(`bug-fall-against-face`). Levitating and swimming keep the 60 degree floor test: a flier meeting a steep slope rises
along it, as OpenMW's solver slides it along what it hits.

## Walls in the air (2026-10-08, uber bug 105)

A body in the air that meets a surface loses its take-off speed along the ground: OpenMW's solver clips the velocity
at what it hits and gravity goes on. Our never-through-a-surface check undoes a refused step but used to keep the
inertia of a running jump, so an Icarian Flight jump (speed 5000, 160 units a frame) pushed into a cliff face every
frame, every step undone, and the player hung at 57900,-15670,2670 for good. A refused step in the air now clears
the inertia, so the body drops (`zz-open-icarian-hop-hang`, needs the uber-mg checkpoint).

## Places that looked closed (2026-10-08, uber bugs 46, IL_RescueKnight, IC29)

Checked with the player code on the baked collision (`tools/test/physim`, a flood over run / jump / swim / levitate
moves): Shallit's upper tunnel is reached by levitating up the rocks at x 300-700 on the entrance side, not straight up
(`bug-shallit-upper-tunnel`); Ashurnibibi, Shrine's pocket opens into a flooded cave whose way on is a dive under an
arch (x 700-1000, y -1670, z -950; a swim at the surface is stopped by the arch); Omaren's forge door is a flight low over
the pit (`FLYTO:@x,y,z:<cruise>` with a cruise just above the ledge: the default of 1500 above climbs into the big rocks
of the cavern roof). None is a collision fault.

## Open

- Slow Fall: OpenMW scales the fall and the inertia by `1 - 0.005 x magnitude` each physics step; ours quarters
  gravity and caps the fall at 200 units/s, and leaves the inertia alone.
- Slopes: OpenMW keeps the inertia while sliding on a steep slope; ours ends it on any ground.
- Past the edge of the map: OpenMW has empty exterior cells with water everywhere; ours has no cell there (no water,
  no floor). An Icarian jump west from Seyda Neen landed 115000 units out, in "Wilderness".

- The player moves by the Circle Pad's tilt (full tilt = run); OpenMW has a walk / run toggle. The swim speed uses the
  run speed.
- The strafing x 0.75 is not applied (analog movement mixes forward and sideways).
- NPC encumbrance is not tracked, so NPCs are never slowed by their load.
- NPC fall damage and movement animations are driven by our own animation speeds, not `mSpeedFactor`.

## Long frames up a hill, and cells not yet there (2026-10-13)

The player's move used to be taken whole, sideways, and the floor looked for after it from a step's height (34) above
the feet. A long frame up a hill (the frame step is capped at 0.1 s; after a stall on the console a run moves 50 units
in it, 40 of them up a 40 degree slope) put the floor out of that reach, the body went on down inside the hill and fell
through it; a little shorter, the low body sphere met the slope and was pushed back off it, a jolt at every long frame.
Now, outdoors, in a long frame (0.06 s and up: a stall's frame is capped at 0.1 s), the feet follow a walkable floor
up at each part of the move (half a radius at a time), as OpenMW's solver steps up at each thing it meets
(`Stepper::step`). A usual frame and interiors keep the one step at the end of the move: it is what the chained quest
runs are tuned on (their kit walks at 70 units a frame at a fixed 1/30 s), and following in them too moved the body by
units where it brushed a rock, a wall or a Telvanni ramp, enough to send a run another way (escorts lost, a door
missed). Land past `sMaxSlope` is treated as before (no floor, the body pushed back off
it and dropped, sliding off: OpenMW slides along it as a wall; ours bounces, kept). A body still under the land by more
than a step with nothing to stand on (an actor's push, something unforeseen) is put back on the land and says so
(`monitor: player under the land`) (`bug-walk-fast-uphill`, with the `DT:` step token for long frames; the test fails
on the engine before the change).

Outdoors, a cell the player walks into that is not loaded yet (the console streams one in 1 to 5 s; after a door only
the player's own cell is there) used to stay unloaded for 512 units: the border rule that keeps the cell behind as
current (uber bug 39) applied to it, so there was no ground under the player, the body fell, and was under the land when
the cell came. Now feet with nothing loaded under them stay where they are until it is (then onto its land if that
came in over them, as up a hill; land below is left to gravity, as what the feet were on may be a platform or a bridge
whose collision is in a cell still to come), and, with the cells streaming on a thread (the console, the emulator), such
a cell loads as it is entered (OpenMW loads a cell before the player can be in it). The PC build of the tests, which reads a neighbour on the spot a frame after asking, keeps the 512 unit rule
so the chained quest runs keep their timing (`bug-walk-unloaded-cell`, with `STREAM:off`; written with the change: the
engine before it has no `STREAM:` token).

A worn constant Fortify Attribute (or an ability's) is a modifier on top of the attribute: only the base is held to 100
(`World::recomputeStats`), as OpenMW's modified value isn't capped, so the Boots of Blinding Speed's +200 takes Speed 50 to
250 (`bug-fortify-over-100`). The same goes for Fortify / Drain Skill abilities.
