"""Animated actors: skeleton + idle animation keyframes + per-NPC meshes, written to cells/<cell>.act.

Layout (little endian):
  'MWA1' u32 version=1
  u32 num_skeletons, per skeleton:
    u32 num_bones, per bone: char name[32], i32 parent, f32 rest[12] (3x4 rows: rotation*scale | translation)
    u32 num_tracks, per track: i32 bone,
        u32 n, n x (f32 t, f32 w, x, y, z)   rotation keys
        u32 n, n x (f32 t, f32 x, y, z)      translation keys
        u32 n, n x (f32 t, f32 s)            scale keys
    u32 num_groups, per group: char name[16], f32 start, loop_start, loop_stop, stop
  u32 num_actors, per actor: i32 ref, i32 skeleton, f32 place[12], u8 idle_chances[8] (Idle2..Idle9),
    u32 num_meshes, per mesh:
      i32 tex, u8 flags, u8 alpha_ref, u8 kind (0 rigid on bone, 1 skinned), u8 has_morph, i32 bone,
      u32 num_vertices, u32 num_indices,
      vertices (24 bytes: f32 pos[3] source position, f32 uv[2], u8 rgba[4]), u16 indices, pad to 4
      kind 1: u32 palette size, palette x (i32 bone, f32 skin_to_bone[12]), vertices x (u8 index[4], u8 weight[4])
      has_morph: f32 talk_start, talk_stop, blink_start, blink_stop, u32 num_morphs,
                 per morph: u32 n, n x (f32 t, f32 weight), f32 delta[num_vertices * 3]
Rigid source positions are in the bone's space; skinned ones in the mesh's skin space.
"""
import bisect
import os
import struct
from pathlib import Path

import numpy as np

from meshes import nif_local
from npc import MIRROR_X

IDLE_GROUPS = ["Idle"] + [f"Idle{i}" for i in range(2, 10)]
# Groups the 3DS plays besides the idles (name -> text key group), for combat and chasing
# (hits and deaths: the runtime picks one of those there are at random, OpenMW's chooseRandomGroup; a death while
# down or out: DeathKnockDown / DeathKnockOut)
MOVE_GROUPS = ["RunForward", "WalkForward", "Hit1", "Hit2", "Hit3", "Hit4", "Hit5", "Death1", "Death2", "Death3", "Death4",
               "Death5", "DeathKnockDown", "DeathKnockOut", "KnockDown", "KnockOut", "Torch"]
# The ready stance's movement groups (hand to hand, one-handed, two-handed, two-handed wide)
STANCE_GROUPS = ["Idle1h", "Idle2c", "Idle2w", "IdleHH", "WalkForward1h", "WalkForward2c", "WalkForward2w",
                 "WalkForwardHH", "RunForward1h", "RunForward2c", "RunForward2w", "RunForwardHH"]
# Attacks: exported name -> text key group ("Chop ..." keys); the runtime picks one by weapon type.
# The group's hit moment is stored as its loop start.
ATTACK_GROUPS = {"AttackHH": "handtohand", "Attack1h": "weapononehand", "Attack2c": "weapontwohand",
                 "Attack2w": "weapontwowide"}
# Phased groups: exported name -> (text key group, start key, hit key, stop key). The hit moment
# (release / block hit) is stored as the loop start.
PHASED_GROUPS = {
    "AttackBow": ("bowandarrow", "shoot start", "shoot release", "shoot follow stop"),
    "AttackXbow": ("crossbow", "shoot start", "shoot release", "shoot follow stop"),
    "AttackThrow": ("throwweapon", "shoot start", "shoot release", "shoot follow stop"),
    "Block": ("shield", "block start", "block hit", "block stop"),
    "CastTarget": ("spellcast", "target start", "target release", "target stop"),
    "CastTouch": ("spellcast", "touch start", "touch release", "touch stop"),
    "CastSelf": ("spellcast", "self start", "self release", "self stop"),
}
FLAG_WEAPON = 128          # actor mesh drawn only while the actor fights


def mat34(m):
    return [float(v) for v in np.asarray(m)[:3, :4].ravel()]


def animation_groups(nif):
    """Idle groups first (the runtime picks idles among the leading "Idle*" groups), then
    MOVE_GROUPS and the attacks that the skeleton's text keys define."""
    keys = next((b["keys"] for b in nif.blocks if b["type"] == "NiTextKeyExtraData"), [])
    marks = {}
    for t, text in keys:
        for line in text.replace("\r", "").split("\n"):
            if ":" in line:
                group, what = (s.strip().lower() for s in line.split(":", 1))
                marks.setdefault((group, what), t)
    groups = []
    for g in IDLE_GROUPS + MOVE_GROUPS:
        gl = g.lower()
        if (gl, "start") in marks and (gl, "stop") in marks:
            start, stop = marks[(gl, "start")], marks[(gl, "stop")]
            groups.append({"name": g, "start": start, "stop": stop,
                           "loop_start": marks.get((gl, "loop start"), start),
                           "loop_stop": marks.get((gl, "loop stop"), stop)})
    # With a weapon out (an armed creature's own: the sphere archers' unfolded stance), OpenMW plays the movement group
    # with the weapon's short group on (CharacterController: Idle1h, RunForward1h) when the skeleton has it
    for g in STANCE_GROUPS:
        gl = g.lower()
        if (gl, "start") in marks and (gl, "stop") in marks:
            start, stop = marks[(gl, "start")], marks[(gl, "stop")]
            groups.append({"name": g, "start": start, "stop": stop,
                           "loop_start": marks.get((gl, "loop start"), start),
                           "loop_stop": marks.get((gl, "loop stop"), stop)})
    # Creatures attack with Attack1..3, one at random (its "Hit" key is when the blow lands; OpenMW's Creature::hit
    # takes the damage of the attack the group names)
    for k in (1, 2, 3):
        gl = f"attack{k}"
        if (gl, "start") in marks and (gl, "stop") in marks:
            start, stop = marks[(gl, "start")], marks[(gl, "stop")]
            hit = marks.get((gl, "hit"), (start + stop) / 2)
            groups.append({"name": f"Attack{k}", "start": start, "stop": stop, "loop_start": hit, "loop_stop": hit})
    # Weapon blows: chop (Attack1h), slash (Attack1hSl), thrust (Attack1hTh), each from its start to its large
    # follow-through, the hit as the loop
    for name, gl in ATTACK_GROUPS.items():
        for kind, tag in (("chop", ""), ("slash", "Sl"), ("thrust", "Th")):
            start = marks.get((gl, f"{kind} start"))
            stop = next((marks[(gl, k)] for k in (f"{kind} large follow stop", f"{kind} medium follow stop",
                                                   f"{kind} small follow stop") if (gl, k) in marks), None)
            if start is None or stop is None or stop <= start:
                continue
            hit = next((marks[(gl, k)] for k in (f"{kind} hit", f"{kind} min hit", f"{kind} max attack") if (gl, k) in marks),
                       (start + stop) / 2)
            groups.append({"name": name + tag, "start": start, "stop": stop, "loop_start": hit, "loop_stop": hit})
            # The medium / small follow-throughs ("Attack1hM" / "Attack1hSlS"): the runtime cuts over to one at the
            # hit by the blow's strength (OpenMW)
            for sfx, size in (("M", "medium"), ("S", "small")):
                f0, f1 = marks.get((gl, f"{kind} {size} follow start")), marks.get((gl, f"{kind} {size} follow stop"))
                if f0 is not None and f1 is not None and f1 > f0:
                    groups.append({"name": name + tag + sfx, "start": f0, "stop": f1, "loop_start": f0, "loop_stop": f1})
    for name, (gl, k0, kh, k1) in PHASED_GROUPS.items():
        start, hit, stop = marks.get((gl, k0)), marks.get((gl, kh)), marks.get((gl, k1))
        if start is not None and stop is not None and stop > start:
            hit = hit if hit is not None else (start + stop) / 2
            groups.append({"name": name, "start": start, "stop": stop, "loop_start": hit, "loop_stop": hit})
    return groups


def skeleton_export(nif, groups=None):
    """Bones, keyframe tracks (only keys inside the exported groups) and groups of a skeleton NIF;
    groups defaults to animation_groups(nif)."""
    keyframes = {}
    for i, b in enumerate(nif.blocks):
        c = b.get("controller", -1)
        while c is not None and c >= 0:
            cb = nif.get(c)
            if cb["type"] == "NiKeyframeController" and cb["data"] >= 0:
                keyframes[i] = nif.get(cb["data"])
            c = cb.get("next_controller", -1)

    groups = animation_groups(nif) if groups is None else groups
    intervals = [(g["start"], g["stop"]) for g in groups]
    bones, tracks, index = [], [], {}

    def in_range(keys):
        # keys inside the exported groups, plus the one before and after each for interpolation
        times = [k[0] for k in keys]
        keep = set()
        for s, e in intervals:
            i0 = max(bisect.bisect_right(times, s) - 1, 0)
            i1 = min(bisect.bisect_left(times, e), len(keys) - 1)
            keep.update(range(i0, i1 + 1))
        return [keys[i] for i in sorted(keep)]

    def walk(idx, parent):
        b = nif.get(idx)
        if b is None or "translation" not in b:
            return
        bi = len(bones)
        index[b["name"].lower()] = bi
        bones.append({"name": b["name"].lower(), "parent": parent, "rest": mat34(nif_local(b))})
        kd = keyframes.get(idx)
        if kd:
            tracks.append({"bone": bi, "rot": in_range(kd["rotations"]), "trans": in_range(kd["translations"]),
                           "scale": in_range(kd["scales"])})
        for c in b.get("children", []):
            walk(c, bi)

    for r in nif.roots:
        walk(r, -1)
    return {"bones": bones, "tracks": tracks, "groups": groups, "index": index, "sounds": sound_keys(nif, intervals, True)}


def sound_keys(nif, intervals, gens=False):
    """The skeleton's "Sound: <id>" text keys inside its exported groups, [(time, sound id)]: OpenMW's
    CharacterController::handleTextKey plays each as the animation passes it, at the actor (the Heart of Lorkhan's
    Hearthit1..4 as each Keening blow starts its Idle2..5, Heartdead with its Death1; the centurions' own attack and
    rolling sounds). Not the swings' swishes nor the bows' and crossbows' pull and shot (base_anim's): the combat code
    plays those (mwmechanics/combat.cpp, aicombat.cpp). gens: its "SoundGen: <kind>" keys too, as "!<kind>" (lowercase:
    left, right, swimleft, swimright, moan, roar, scream, land): the engine plays a creature's sound of that kind
    (build_game.sound_gens), as OpenMW's Creature::getSoundIdFromSndGen."""
    out = []
    for b in nif.blocks:
        if b["type"] != "NiTextKeyExtraData":
            continue
        for t, text in b.get("keys", []):
            for line in text.replace(chr(13), "").split(chr(10)):
                what, _, sound = line.partition(":")
                sound = sound.strip()
                if gens and what.strip().lower() == "soundgen" and sound:
                    if any(s - 1e-4 <= t <= e + 1e-4 for s, e in intervals):
                        out.append((float(t), "!" + sound.split()[0].lower()))
                    continue
                if what.strip().lower() != "sound" or not sound or sound.lower().startswith("swish")                         or sound.lower() in ("bowpull", "bowshoot", "crossbowpull", "crossbowshoot"):
                    continue
                if any(s - 1e-4 <= t <= e + 1e-4 for s, e in intervals):
                    out.append((float(t), sound))         # (as the groups' own times: a key on a start is on it)
    return sorted(out)


def actor_mesh(s, skeleton, tex, colors):
    """Runtime mesh record from an NPC part shape (see npc.NpcBuilder.build)."""
    raw = s["raw"]
    n = len(raw["pos"])
    # (bit 128 is a flame's rise for the world's meshes, the weapon's for actors: a creature's fire isn't a weapon)
    flags = (s["flags"] & ~FLAG_WEAPON) | (FLAG_WEAPON if s.get("weapon") else 0)
    mesh = {"tex": tex, "flags": flags, "alpha_ref": s["alpha_ref"], "tris": s["tris"],
            "uv": s["uv"] * [1.0, -1.0] + [0.0, 1.0], "colors": colors, "bone": -1, "kind": 0}
    if s.get("zwrite"):
        mesh["zwrite"] = True
    local = np.identity(4)
    if s["skinned"]:
        mesh["kind"] = 1
        mesh["pos"] = raw["pos"]
        palette, idx, w = [], np.zeros((n, 4), dtype=int), np.zeros((n, 4))
        for name, skin_to_bone, vi, vw in raw["skin"]:
            bi = skeleton["index"].get(name)
            if bi is None:
                continue
            pi = len(palette)
            palette.append((bi, mat34(skin_to_bone)))
            for v, weight in zip(vi, vw):
                slot = int(np.argmin(w[v]))      # keep the 4 strongest influences
                if weight > w[v, slot]:
                    idx[v, slot], w[v, slot] = pi, weight
        total = np.maximum(w.sum(axis=1, keepdims=True), 1e-6)
        wq = np.round(w / total * 255).astype(int)
        wq[:, 0] += 255 - wq.sum(axis=1)          # exact sum of 255 per vertex
        mesh["palette"], mesh["vidx"], mesh["vw"] = palette, idx, np.clip(wq, 0, 255)
    else:
        local = (MIRROR_X if s.get("mirror") else np.identity(4)) @ raw["node"]
        mesh["pos"] = raw["pos"] @ local[:3, :3].T + local[:3, 3]
        mesh["bone"] = skeleton["index"].get(s.get("bone") or "", -1)
    if s.get("vis"):
        mesh["vis"] = s["vis"]
    if s.get("fade"):
        mesh["fade"] = s["fade"]
    if s.get("hand"):
        mesh["hand"] = s["hand"]
    if s.get("glow"):
        mesh["glow"] = s["glow"]
    if "morph" in raw and len(raw["morph"]["morphs"]) > 1:
        md = raw["morph"]
        marks = {text.strip().lower(): t for t, text in raw["text_keys"]}
        mesh["morph"] = {
            "talk": (marks.get("talk: start", 0.0), marks.get("talk: stop", 0.0)),
            "blink": (marks.get("blink: start", 0.0), marks.get("blink: stop", 0.0)),
            "morphs": [(m["keys"], np.array(m["vectors"]).reshape(-1, 3) @ local[:3, :3].T)
                       for m in md["morphs"][1:]] if md["relative"] else [],
        }
    return mesh


def merge_meshes(meshes):
    """Fewer draw calls: skinned meshes sharing texture and render state are concatenated
    (palettes appended), rigid ones also need the same bone. Morphing heads stay separate."""
    groups, out = {}, []
    for m in meshes:
        if m.get("morph") and m["morph"]["morphs"]:
            out.append(m)
            continue
        key = (m["kind"], m["tex"], m.get("tex_name"), m["flags"], m["alpha_ref"], m["bone"] if m["kind"] == 0 else None,
               tuple(m.get("vis") or ()), tuple(m.get("fade") or ()), m.get("hand"), m.get("glow"), m.get("zwrite"))
        groups.setdefault(key, []).append(m)
    for key, ms in groups.items():
        if len(ms) == 1 or sum(len(m["pos"]) for m in ms) > 65000:
            out.extend(ms)
            continue
        merged = dict(ms[0])
        merged["pos"] = np.concatenate([m["pos"] for m in ms])
        merged["uv"] = np.concatenate([m["uv"] for m in ms])
        merged["colors"] = np.concatenate([m["colors"] for m in ms])
        base, tris = 0, []
        for m in ms:
            tris.append(np.asarray(m["tris"]) + base)
            base += len(m["pos"])
        merged["tris"] = np.concatenate(tris)
        if key[0] == 1:
            palette, vidx = [], []
            for m in ms:
                vidx.append(m["vidx"] + len(palette))
                palette += m["palette"]
            merged["palette"], merged["vidx"] = palette, np.concatenate(vidx)
            merged["vw"] = np.concatenate([m["vw"] for m in ms])
        out.append(merged)
    return out


def animation_sounds(db, arch):
    """Every sound a creature's model names in its "Sound:" text keys (sound_keys), lowercase ids: what the level's
    sounds must hold for the engine to play them as the animations pass the keys. And an activator's in the groups its
    world entry keeps (particles.world_entry "sounds": Akulakhan's collapse, the bridge to the Heart breaking)."""
    from nif import Nif
    from particles import world_entry, scripted_group_objects
    scripted = scripted_group_objects(db)
    out, seen = set(), set()
    for rec in db["objects"].values():
        model = (rec.zstr("MODL") or "").lower() if rec.tag in ("CREA", "ACTI") else ""
        if not model or model in seen:
            continue
        seen.add(model)
        try:
            nif = Nif(arch.read("meshes/" + model))
        except Exception:
            continue
        if rec.tag == "CREA":
            out.update(s.lower() for _, s in sound_keys(nif, [(-1e9, 1e9)]))
        elif any(b["type"] == "NiTextKeyExtraData" for b in nif.blocks):
            for keys in world_entry(nif, "", False, rec.id.lower() in scripted).get("sounds", {}).values():
                out.update(s for _, s in keys)
    # (and the still activators' idle calls: idle_sounds)
    for entry in idle_sounds(db, arch).values():
        out.update(s for _, s in entry["keys"])
    return out


def idle_sounds(db, arch):
    """Activators drawn still whose model's "Idle" group carries "Sound:" keys (the silt striders' Silt_1 / Silt_2 calls):
    OpenMW gives every animated object a CharacterController that plays its Idle over and over from the cell's load
    (CharacterController::refreshIdleAnims, no loop count), so the keys sound once per round. The model here stays baked
    in its cell, so only its sounds are kept: {object id: {"cycle": seconds per round, "keys": [[seconds in, sound id]]}}.
    Not the world objects drawn as their pieces (particles.WORLD_FX, the scripted and animated-collision ones): their
    groups are played by the engine's world visuals."""
    from nif import Nif
    from particles import WORLD_FX, scripted_group_objects
    drawn = set(WORLD_FX) | scripted_group_objects(db)
    out, by_model = {}, {}
    for oid, rec in db["objects"].items():
        model = (rec.zstr("MODL") or "").lower() if rec.tag == "ACTI" else ""
        if not model or oid in drawn:
            continue
        if model not in by_model:
            by_model[model] = None
            try:
                nif = Nif(arch.read("meshes/" + model))
            except Exception:
                continue
            span = {}
            for b in nif.blocks:
                if b["type"] != "NiTextKeyExtraData":
                    continue
                for t, text in b.get("keys", []):
                    for line in text.replace(chr(13), "").split(chr(10)):
                        name, _, what = (x.strip().lower() for x in line.partition(":"))
                        if name == "idle" and what in ("start", "stop"):
                            span[what] = float(t)
            if "start" in span and span.get("stop", 0.0) > span["start"]:
                keys = sound_keys(nif, [(span["start"], span["stop"])])
                if keys:
                    by_model[model] = {"cycle": round(span["stop"] - span["start"], 3),
                                       "keys": [[round(t - span["start"], 3), s.lower()] for t, s in keys]}
        if by_model[model]:
            out[oid] = by_model[model]
    return out


def write_skeletons(path, skeletons):
    """Every skeleton the level's actors use, once: 'MWS2' u32 count, then skeletons as in .act v1, each followed by
    its sound keys (u32 n, n x (f32 time, char[32] sound id): sound_keys)."""
    with open(path, "wb") as f:
        f.write(b"MWS2" + struct.pack("<I", len(skeletons)))
        write_skeleton_list(f, skeletons, sounds=True)


def write_skeleton_list(f, skeletons, sounds=False):
    for sk in skeletons:
        f.write(struct.pack("<I", len(sk["bones"])))
        for b in sk["bones"]:
            f.write(b["name"].encode("latin-1")[:31].ljust(32, b"\x00"))
            f.write(struct.pack("<i12f", b["parent"], *b["rest"]))
        f.write(struct.pack("<I", len(sk["tracks"])))
        for t in sk["tracks"]:
            f.write(struct.pack("<iI", t["bone"], len(t["rot"])))
            for time, q in t["rot"]:
                f.write(struct.pack("<5f", time, *q))
            f.write(struct.pack("<I", len(t["trans"])))
            for time, v in t["trans"]:
                f.write(struct.pack("<4f", time, *v))
            f.write(struct.pack("<I", len(t["scale"])))
            for time, v in t["scale"]:
                f.write(struct.pack("<2f", time, v[0]))
        f.write(struct.pack("<I", len(sk["groups"])))
        for g in sk["groups"]:
            f.write(g["name"].encode("latin-1")[:15].ljust(16, b"\x00"))
            f.write(struct.pack("<4f", g["start"], g["loop_start"], g["loop_stop"], g["stop"]))
        if sounds:
            keys = sk.get("sounds") or []
            f.write(struct.pack("<I", len(keys)))
            for t, sound in keys:
                f.write(struct.pack("<f", t) + sound.encode("latin-1")[:31].ljust(32, b"\x00"))


def write_mesh(f, m, tex_name=None):
    """One actor mesh; in library files (tex_name given) the texture goes by name. The byte after kind: 1 morphs
    follow, 2 visibility keys follow (after the morphs), 4 a torch (held out at night), 8 a shield (put away then),
    16 an enchanted glow's colour follows (u32 0xRRGGBB, last), 32 its material's alpha keys follow (after the
    visibility keys), 64 blended and still writing depth (meshes.py zwrite: nothing follows)."""
    n = len(m["pos"])
    if tex_name is None:
        f.write(struct.pack("<i", m["tex"]))
    else:
        name = tex_name.encode("latin-1")
        f.write(struct.pack("<H", len(name)) + name)
    more = (1 if m.get("morph") and m["morph"]["morphs"] else 0) | (2 if m.get("vis") else 0)
    more |= {"torch": 4, "shield": 8}.get(m.get("hand"), 0) | (16 if m.get("glow") else 0) | (32 if m.get("fade") else 0)
    more |= 64 if m.get("zwrite") else 0
    f.write(struct.pack("<BBBBiII", m["flags"], m["alpha_ref"], m["kind"], more, m["bone"], n, len(m["tris"])))
    v = np.zeros(n, dtype=[("pos", "<f4", 3), ("uv", "<f4", 2), ("color", "u1", 4)])
    v["pos"], v["uv"], v["color"] = m["pos"], m["uv"], m["colors"]
    f.write(v.tobytes())
    f.write(np.asarray(m["tris"]).astype("<u2").tobytes())
    if len(m["tris"]) & 1:
        f.write(b"\x00\x00")
    if m["kind"] == 1:
        f.write(struct.pack("<I", len(m["palette"])))
        for bi, mat in m["palette"]:
            f.write(struct.pack("<i12f", bi, *mat))
        inf = np.concatenate([m["vidx"], m["vw"]], axis=1).astype(np.uint8)
        f.write(inf.tobytes())
    if m.get("morph") and m["morph"]["morphs"]:
        mo = m["morph"]
        f.write(struct.pack("<4fI", *mo["talk"], *mo["blink"], len(mo["morphs"])))
        for keys, delta in mo["morphs"]:
            f.write(struct.pack("<I", len(keys)))
            for t, wgt in keys:
                f.write(struct.pack("<2f", t, wgt))
            f.write(np.asarray(delta, dtype="<f4").tobytes())
    if m.get("vis"):
        # shown or hidden from each key's time on (its nodes' NiVisController): u32 n, n x (f32 time, f32 shown)
        f.write(struct.pack("<I", len(m["vis"])))
        for t, shown in m["vis"]:
            f.write(struct.pack("<2f", t, 1.0 if shown else 0.0))
    if m.get("fade"):
        # how much of it shows from each key's time on, linear between (its material's NiAlphaController): u32 n,
        # n x (f32 time, f32 alpha)
        f.write(struct.pack("<I", len(m["fade"])))
        for t, alpha in m["fade"]:
            f.write(struct.pack("<2f", t, alpha))
    if m.get("glow"):
        f.write(struct.pack("<I", m["glow"]))


def write_actor_library(path, meshes, tex_names):
    """'MWL1': one NPC / creature record's meshes (actor space, neutral lighting), shared by every
    placement: u32 version 1, u32 mesh count, meshes as in .act with the texture as u16 length + name."""
    # (written beside it and swapped in: the cell conversion's worker processes (level.py --jobs) may write the same
    # record's library at once; the two are the same bytes)
    tmp = Path(str(path) + f".{os.getpid()}.tmp")
    with open(tmp, "wb") as f:
        f.write(b"MWL1" + struct.pack("<II", 1, len(meshes)))
        for m, name in zip(meshes, tex_names):
            write_mesh(f, m, name)
    try:
        os.replace(tmp, path)
    except OSError:
        if not Path(path).exists():
            raise
        tmp.unlink()


def write_actor_placements(path, actors, cell_light=(0, 0, 0)):
    """.act version 5: per actor its reference, skeleton, placement, idles, light tint (rgb x 64, pad), the lamps'
    share of it (rgb x 64, pad: what night outdoors leaves alone) and the library file with its meshes (u16 length +
    path under the data folder); then the cell's light without lamps (rgb x 64, pad): those placed while playing."""
    with open(path, "wb") as f:
        f.write(b"MWA1" + struct.pack("<II", 5, 0))
        f.write(struct.pack("<I", len(actors)))
        for a in actors:
            f.write(struct.pack("<ii12f", a["ref"], a["skeleton"], *mat34(a["place"])))
            f.write(bytes(a["idle"]))
            f.write(bytes(a["tint"]) + b"\x00")
            f.write(bytes(a.get("lamp", [0, 0, 0])) + b"\x00")
            lib = a["lib"].encode("latin-1")
            f.write(struct.pack("<H", len(lib)) + lib)
        f.write(bytes(cell_light) + b"\x00")


def write_actors(path, actors):
    """.act version 2: no skeletons inside; actors index into cells/skeletons.skl."""
    with open(path, "wb") as f:
        f.write(b"MWA1" + struct.pack("<II", 2, 0))
        f.write(struct.pack("<I", len(actors)))
        for a in actors:
            f.write(struct.pack("<ii12f", a["ref"], a["skeleton"], *mat34(a["place"])))
            f.write(bytes(a["idle"]))
            f.write(struct.pack("<I", len(a["meshes"])))
            for m in a["meshes"]:
                n = len(m["pos"])
                f.write(struct.pack("<iBBBBiII", m["tex"], m["flags"], m["alpha_ref"], m["kind"],
                                    1 if m.get("morph") and m["morph"]["morphs"] else 0, m["bone"], n, len(m["tris"])))
                v = np.zeros(n, dtype=[("pos", "<f4", 3), ("uv", "<f4", 2), ("color", "u1", 4)])
                v["pos"], v["uv"], v["color"] = m["pos"], m["uv"], m["colors"]
                f.write(v.tobytes())
                f.write(np.asarray(m["tris"]).astype("<u2").tobytes())
                if len(m["tris"]) & 1:
                    f.write(b"\x00\x00")
                if m["kind"] == 1:
                    f.write(struct.pack("<I", len(m["palette"])))
                    for bi, mat in m["palette"]:
                        f.write(struct.pack("<i12f", bi, *mat))
                    inf = np.concatenate([m["vidx"], m["vw"]], axis=1).astype(np.uint8)
                    f.write(inf.tobytes())
                if m.get("morph") and m["morph"]["morphs"]:
                    mo = m["morph"]
                    f.write(struct.pack("<4fI", *mo["talk"], *mo["blink"], len(mo["morphs"])))
                    for keys, delta in mo["morphs"]:
                        f.write(struct.pack("<I", len(keys)))
                        for t, wgt in keys:
                            f.write(struct.pack("<2f", t, wgt))
                        f.write(np.asarray(delta, dtype="<f4").tobytes())
