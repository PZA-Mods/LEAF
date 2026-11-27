# LEAF example cape (content mod template)

A template for a Kenshi content mod that uses LEAF. It holds only `leaf.json` and this README: **no game files and
no binary assets**. You build the mesh yourself, as below. Spec: [`docs/modder-spec.md`](../../docs/modder-spec.md).

## What the finished mod folder looks like

```
Kenshi\mods\LEAF Example Cape\
  LEAF Example Cape.mod        <- made in the FCS: the cape item (armour, a back / cape slot), pointing at the meshes
  leaf.json                    <- this folder's file
  leaf_example_cape.mesh       <- male mesh, skeleton with LEAF_cloth_cape_r<row>_c<col> bones
  leaf_example_cape_f.mesh     <- female mesh, same bones
  leaf_example_cape.skeleton
  (textures: your own .dds files)
```

LEAF must be installed and enabled; your mod should list LEAF as a dependency on its Workshop page. Without LEAF the
cape still shows: it just hangs rigid, as rigged.

## Building the cape in Blender with Kenshi IO

You need Blender and the Kenshi IO add-on (Kenshi_IO_Continued). Use its **OgreXMLConverter 1.10** for export.

1. **Start from a vanilla body.** Import a body and its skeleton from your own Kenshi install (`data\character\`, e.g.
   the human male body mesh and its `.skeleton`). Don't ship those files; they are only your reference.
2. **Model the cape** around the body: a sheet hanging from the shoulders, in model space (+Z = the wearer's front,
   about 10 units per metre).
3. **Add the cloth bones** to the armature, a grid over the cape:
   - name them `LEAF_cloth_cape_r<row>_c<col>`: `LEAF_cloth_cape_r0_c0` ... `LEAF_cloth_cape_r6_c5` for 7 rows x 6
     columns; row 0 along the shoulders (pinned), the last row at the hem;
   - parent row 0 to a body bone (e.g. the upper spine), and each lower bone either to the bone directly above it
     (a "chained" column, what Blender's extrude gives you) or to the same body bone ("flat"). Both work; don't parent
     a bone to a neighbour in the same row or to a bone below it;
   - optionally add `LEAF_cloth_cape_root` between the body bone and row 0.
4. **Weight the cape** to the cloth bones (automatic weights are a good start), at most **3 bones per vertex**. Keep
   the shoulder edge weighted to row 0 and the body bone so it follows the body.
5. **Count bones**: Kenshi draws at most **60 bones per submesh**. 42 cloth bones + the body bones the cape uses must
   stay under 60.
6. **Export** with Kenshi IO: tangents ON, binormals ON (Kenshi's skin shader needs both), 1.10 converter. Export the
   female body version the same way (`_f`).
7. Make the item in the FCS, point it at the two meshes, save the `.mod`, and put everything in one mod folder.

## Testing

- Start Kenshi, equip the cape, then read `Kenshi\RE_Kenshi_log.txt` (lines starting `[LEAF]`):
  - your `leaf.json` was read, with any warnings (fix every one: a warning usually means a typo);
  - `rig source for '<item>' (leaf_example_cape.mesh): Rig Convention bones - ...`;
  - the grid found (`cape`, 7 x 6) or the reason it was rejected.
- Nothing moves? Check the bone names first (one typo rejects the whole grid; the log says which), then the 60-bone
  limit, then the vertex layout.

## The other entries in leaf.json

- `leaf_example_belt.mesh`: a belt with a bead tassel that LEAF builds itself on `Bip01 Pelvis` (no extra bones).
- `leaf_example_vest.mesh`: a tight vest opted out of auto-cloth.

## Licence

This template (this README and `leaf.json`) is released under **CC0 1.0** (public domain dedication,
https://creativecommons.org/publicdomain/zero/1.0/): copy it into your mod and change it freely, no notice needed.
A credit to PZA's LEAF is welcome but not required. LEAF itself stays GPLv3 or later. Your own meshes and textures
are yours to licence as you like.
