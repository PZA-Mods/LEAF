# LEAF example cape

A template for a Kenshi mod with a hand-rigged cape, for RE_Kenshi and Meitou. It holds only `leaf.json` and this page. There are no
meshes in it: you make those, as below. The full rules are in [rigging.md](../../docs/rigging.md).

## The finished mod folder

```
Kenshi\mods\LEAF Example Cape\
  LEAF Example Cape.mod           made in the FCS: the cape item, pointing at the two WORN meshes
  leaf.json                       this folder's file
  leaf_example_cape_worn_m.mesh   what Kenshi draws: body bones only
  leaf_example_cape_worn_f.mesh
  leaf_example_cape_m.mesh        what LEAF draws: with the LEAF_cloth_cape bones
  leaf_example_cape_m.skeleton
  leaf_example_cape_f.mesh
  leaf_example_cape_f.skeleton
  (your own .dds textures)
```

**Why two meshes?** Kenshi makes every worn mesh share the body's skeleton. Extra bones on a worn mesh draw scrambled, so they go on a second
mesh, and LEAF draws that one instead.

## Building it in Blender

You need Blender and the Kenshi IO add-on (Kenshi_IO_Continued), with its **OgreXMLConverter 1.10** for the export.

**The rig mesh**

1. **Import a body** and its skeleton from your own Kenshi install (`data\character\`). It is only your reference. Don't ship it.
2. **Model the cape** around it: a sheet from the shoulders, with +Z as the wearer's front and 10 units per metre.
3. **Add the cloth bones** to the body's armature, 7 rows by 6 columns:
   - `LEAF_cloth_cape_r0_c0` to `LEAF_cloth_cape_r6_c5`. Row 0 runs along the shoulders, row 6 along the hem.
   - Parent row 0 to `Bip01 Spine2`, and each lower bone to the one above it.
   - Keep all the bones behind the body, so LEAF treats it as a back cape.
   - Leave the body bones exactly where they are.
4. **Weight it**, with at most 3 bones per vertex. The collar goes to the body bone, the strip below it is shared between the body bone and
   row 0, and the rest goes to the cloth bones only.
5. **Count the bones:** 42 cloth bones plus the body bones it uses must stay at 60 or fewer per submesh.
6. **Export** with tangents and binormals on. This gives you the `.mesh` and its `.skeleton`.

**The worn mesh**

7. **Copy the rig mesh.** Move every cloth bone's weights to `Bip01 Spine2`, then delete the cloth bones.
8. **Export it linked to Kenshi's own `male_skeleton.skeleton`**, by name.

**The rest**

9. Do the same on the female body, with `female_skeleton.skeleton`.
10. Make the item in the FCS with the two **worn** meshes, and save the `.mod`.

## Testing

Start the game, put the cape on and read the log.

- **RE_Kenshi** (`RE_Kenshi_log.txt`): look for `new cloth wearer`, with your worn mesh and your rig mesh in the same line, and then for
  `hidden - LEAF draws the cloth rig`. The second one means your rig is on screen.
- **Meitou** (`log.txt` in `%LOCALAPPDATA%\Meitou\versions\<your version>`, lines with `pza.leaf`): look for `hand-rig cape up`.

If you see neither, go through "When it doesn't move" in [rigging.md](../../docs/rigging.md).

## The other two lines in `leaf.json`

- `leaf_example_cloak.mesh`: a cloak without a hand rig, that LEAF rigs by itself.
- `leaf_example_vest.mesh`: a tight vest that LEAF leaves alone.

Delete the lines you don't need.

## Licence

This template (this page and `leaf.json`) is **CC0 1.0** (https://creativecommons.org/publicdomain/zero/1.0/): copy it into your mod and
change it freely, no notice needed. LEAF itself is GPLv3 or later. Your meshes and textures are yours to license as you like.
