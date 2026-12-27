# LEAF – Loose Ends Attachment Framework

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/V1V52D7I3O)

An RE_Kenshi plugin that gives **dangling things real motion**: prayer beads, pendants,
necklaces and tassels, with capes and cloaks coming next. Pieces swing as characters move.
They collide with the legs and the ground, react to the game's wind, and respect pause and
game speed.

LEAF runs its **own lightweight physics solver** on the game's main thread. It never touches
Kenshi's PhysX scene, so it cannot cause physics-engine crashes, and it works on **armour items**
(so stats are kept).

## For players
1. Install **RE_Kenshi**. (KenshiLib ships with it.)
2. Enable the **LEAF** mod, plus any mod that uses it.
3. Settings live in `LEAF.ini` next to `LEAF.dll`: settle speed, wind strength, weight, leg/ground collision.
   - Press **Shift+O** in game to open the **LEAF window**: an animated Beep previews the motion, with buttons for Liveliness (Calm to Dramatic), Wind (Off to High) and the on/off switches. It re-reads `LEAF.ini` when it opens, and every change is written to `LEAF.ini` and applies live.
   - Test hotkey: **Shift+N** turns cloth copies on/off and writes `LEAF.ini`. (The copy method is fixed at 1 since 1.0.0-beta.5: no Shift+U, no window button; `ClothCopyMethod` is set back to 1.) Change the keys with `HotkeyReload` (the window, default O), `HotkeyClothCopy` (a letter, or `0` to disable) and `HotkeyModifier` (default `Shift`; e.g. `Ctrl+Shift` for the old keys). Ctrl alone is avoided: it is Kenshi's camera rotate and Direct Control's camera key. The hotkeys are ignored while you type in a Kenshi text box, so capital letters in names don't trigger them. The window scales with the screen (4K uses a sharper 4x preview); `HotkeyMessages=0` turns off the in-game message.
   - `Liveliness=1..5` sets damping, wind and weight together (3 = Normal); `Liveliness=0` uses the raw `SwingDampingPct` / `WindPct` / `WeightPct` values. `Wind=0..3` (Off, Low, Normal, High) scales the wind.

## For modders (planned: config files)
Ship a `leaf.json` in your mod folder that declares which item gets which attachment:
bone, hang point, piece meshes, length, drag and colliders. LEAF picks it up automatically.
The format will be documented here once it is finalised.

## Mesh and skeleton writers (`src/MeshWriter.h`, `src/SkeletonWriter.h`)
Header-only C++03 (builds with v100), no Ogre or Kenshi dependency. They write the same binary formats Kenshi's own
files use: `.mesh` as `[MeshSerializer_v1.100]`, `.skeleton` as `[Serializer_v1.80]` (or `v1.10`). Built for the
auto-cloth rig cache, and usable for anything generated: capes, flags, auto-cloth rigs.

```cpp
leaf::MeshOut m; m.skeleton = "leaf_cape.skeleton";
leaf::MeshOutSub s; s.material = "LEAF/Cape";
s.geo.positions = ...; s.geo.normals = ...; s.geo.uvs.push_back(uv);   // + colours, more uv sets, raw elements
s.indices = ...; s.weights = ...;                                       // max 4 weights per vertex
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
- **Tests:** `tests\build_test_meshwriter.bat` (every vanilla mesh and skeleton rewritten byte for byte; generated capes
  byte-identical to OgreXMLConverter 1.10's output; refusals), `tests\fuzz\build_fuzz.bat meshwriter`, and
  `tests\render\render_meshload.cpp` (Kenshi's own Ogre loads, skins and draws a written mesh + skeleton).
- Format notes and what the tests found: the comments at the top of `src/MeshWriter.h` and `src/SkeletonWriter.h`.

## Building
- **Toolchain:** Visual Studio 2022 with the **VS2010 (v100) x64 toolset**. Release | x64 only.
  - v100 is required because Kenshi uses the VS2010 `std::string` layout.
  - Keep **Whole Program Optimization** ON (`/GL` + `/LTCG`), which KenshiLib's `GetRealAddress` needs.
- **MCM page (off by default):** ModConfigMenu rewrote `LEAF.ini` from its own saved values at every launch, undoing edits, so the page is no longer built. To build it anyway, copy `ModConfigMenu.h` from ModConfigMenu's `sdk` folder (Steam Workshop 3813761584) into `src/` and add `/p:LEAFMcm=1` to the MSBuild command.
- **Dependencies:** `KenshiLib_Examples_deps` (git clone with LFS, then run `Setup.bat`). See `BUILD.md`.

## Status
| Milestone | State |
|---|---|
| Detect wearers of a given item | done |
| Bead chain with leg collision, wind, ground | written; first in-game test pending |
| `LEAF.ini` + reload/test hotkeys (MCM page off by default) | written; hotkeys untested in game |
| Per-mod `leaf.json` configs | planned |
| Cloth grids for capes and cloaks | planned |

Licence: GPLv3 or later. Author: PZA.
