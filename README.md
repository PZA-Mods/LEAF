# LEAF: Loose Ends Attachment Framework

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/V1V52D7I3O)

| | |
|---|---|
| **Version** | 1.0.0-beta.8.2 for RE_Kenshi, December 2026 |
| **Needs** | RE_Kenshi 0.3.5 or newer |
| **Download** | [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3846717847), one download for RE_Kenshi and Meitou |
| **On Meitou** | [PZA-Mods/LEAFMeitou](https://github.com/PZA-Mods/LEAFMeitou) |

LEAF makes the loose ends of Kenshi move. Coats, capes, cloaks and ponchos swing and drape as cloth, backpacks sway, and tassels, rags and
the tails of headbands flutter in the game's own wind. It works on ordinary items, with nothing to set up, and it changes no item stats.

It uses its own small physics solver and stays out of Kenshi's PhysX scene.

## Hotkeys

| Key | What it does |
|---|---|
| **Shift+O** | opens or closes the LEAF window |
| **Shift+N** | switches automatic cloth, swaying packs and headband tails on or off |
| **F7** | Kenshi's "hide interface" hides the LEAF window too |

Nothing fires while you type in a text box. To change the keys, use `HotkeyReload`, `HotkeyClothCopy` and `HotkeyModifier` in `LEAF.ini`.

## Install

1. Install RE_Kenshi 0.3.5 or newer.
2. Subscribe on the Workshop and tick **LEAF** in the mod list.
3. Start Kenshi through RE_Kenshi. `RE_Kenshi_log.txt` then shows lines with `[LEAF]`.

## The window

- **Main:** Liveliness (Calm to Dramatic), Wind (Off to High), Storm wind.
- **Coats:** the automatic cloth on or off, and three feels. Heavy and medium armour and metal plate stay still, but their cords, rags
  and straps swing.
- **Packs:** backpacks swing and bounce as one piece, three feels.
- **Cape:** feels and tuning for capes made for LEAF.
- **?:** help.

Your choices are saved in `LEAF.ini`, next to `LEAF.dll`.

## For mod makers

LEAF is a framework you can build on. Put a `leaf.json` in your mod to steer the automatic cloth, or rig a cape by hand.

| Guide | What's in it |
|---|---|
| [Start here](docs/modders.md) | which route fits your item, and the smallest `leaf.json` |
| **[Rigging conventions](docs/rigging.md)** | the two meshes, bone names, parenting, weights, and what to do when nothing moves |
| [The `leaf.json` spec](docs/modder-spec.md) | every key, its limits, and which game reads it |
| [Asset rubric](docs/asset-rubric.md) | building a garment that the automatic cloth rigs well |
| [Example cape](examples/leaf-example-cape/README.md) | a template for a hand-rigged cape |

The same `leaf.json` works in both games. LEAF for RE_Kenshi doesn't move weapon sashes or tails yet. The
[spec](docs/modder-spec.md) lists what works where.

## What's planned

- **LEAF 1.0:** this beta, polished from your reports, with a fixed `leaf.json` version 1.
- **leaf_check:** a tool that checks your mod folder and shows how LEAF will treat each item.

## Reporting a bug

Open an issue, or write on the Workshop page. Say which garment it was, on whom (race, male or female) and what it did. A short clip and
`RE_Kenshi_log.txt` from that session help most. Copy the log before you start the game again, because every start overwrites it.

## Mesh and skeleton writers (`src/MeshWriter.h`, `src/SkeletonWriter.h`)
For programmers. Header-only C++03 (builds with v100), no Ogre or Kenshi dependency. They write the same binary formats Kenshi's own
files use: `.mesh` as `[MeshSerializer_v1.100]`, `.skeleton` as `[Serializer_v1.80]` (or `v1.10`). Built for the
auto-cloth rig cache, and usable for anything generated: capes, flags, auto-cloth rigs.

```cpp
leaf::MeshOut m; m.skeleton = "leaf_cape.skeleton";
leaf::MeshOutSub s; s.material = "LEAF/Cape";
s.geo.positions = ...; s.geo.normals = ...; s.geo.uvs.push_back(uv);   // + colours, more uv sets, raw elements
s.indices = ...; s.weights = ...;                                       // max 4 weights per vertex (Kenshi draws 3)
leaf::ComputeTangentFrame(s.geo, s.indices);   // tangents AND binormals: Kenshi's skin shader needs both (F77)
m.subs.push_back(s);
std::string err; leaf::WriteMeshFile(m, "cache/leaf_cape.mesh", err);  // or WriteMeshToBuffer(m, bytes, err)

leaf::SkeletonOut k; k.bones = ...;            // SkelBone / SkelAnim from SkeletonFile.h; bones[i] = handle i
leaf::WriteSkeletonFile(k, "cache/leaf_cape.skeleton", err);
```
- **Layouts:** `ML_SINGLE` (one buffer: position, normal, tangent, binormal, colour, uvs: what `leaf_testcape.mesh` uses),
  `ML_SPLIT` (position + normal, then the rest: Kenshi's skinned gear), `ML_CUSTOM` (an exact declaration).
- **Refused with an error, never written:** a skinned submesh without tangents + binormals (F77; opt out with
  `MeshWriteOptions::requireTangentFrame = false`), more than 4 weights on a vertex, non-finite values, indices or weights
  out of range, wrong array sizes, bad names; skeletons with cycles, duplicate names, bad parents, zero rotations,
  keyframes out of order. Files are written to `path.tmp` and renamed, so nothing ever reads half a file.
- **Read, edit, write:** `MeshOutFromFile` / `SkeletonOutFromFile` load any Kenshi mesh (v1.100, v1.8, v1.41) or skeleton
  into the same structs, every vertex element, LOD and edge-list chunk included. Clear `lodChunk` / `tailChunks` after
  changing a mesh's triangles (they index the old vertices). Helpers: `LimitBoneWeights`, `ComputeMeshBounds`, `PackColourARGB`.
- Format notes and what the tests found: the comments at the top of `src/MeshWriter.h` and `src/SkeletonWriter.h`.

## Building

See [BUILD.md](BUILD.md). In short: Visual Studio 2022 with the VS2010 (v100) x64 compilers, Release x64 only, and
`KenshiLib_Examples_deps` next to this folder.

## Licence

GPLv3 or later (`LICENSE`), with an attribution term (`LICENSE-ADDITIONAL-TERMS.md`). By PZA. An unofficial fan-made mod, not affiliated
with Lo-Fi Games.
