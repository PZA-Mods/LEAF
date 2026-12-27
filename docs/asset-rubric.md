# LEAF Asset Rubric: making garments LEAF rigs well

How to build a garment, from Meshy or anywhere else, so LEAF's auto-cloth rigs it well in Kenshi and Meitou. LEAF reads the mesh's
shape and its body weights at run time and picks what swings, so most of the result is decided when the asset is made.
Rigging by hand instead: [rigging.md](rigging.md). Every `leaf.json` key: [modder-spec.md](modder-spec.md).

## The scorecard

Score each line 0, 1 or 2. A garment with every **must** at 2 and 14 or more out of 20 on the rest should rig well. Open an issue
and we'll run it through the auto-cloth sweep, which reports exactly what moves.

| # | Check | 2 = good | 0 = fix it |
|---|---|---|---|
| M1 (must) | Skinned to Kenshi's body skeleton only | weights only on male_skeleton / female_skeleton bones | unweighted, or Meshy's own rig |
| M2 (must) | 3 weights per vertex, 60 bones per submesh | within both | 4+ weights, or over 60 bones |
| M3 (must) | Tangents and binormals exported | both in the .mesh | missing (Kenshi may not draw it) |
| M4 (must) | Fitted on Kenshi's body in its bind pose | male and female mesh, each on its body | Meshy's pose, or one mesh for both |
| M5 (must) | Scale and facing | about 10 units per metre, front toward +Z | metres, or turned |
| S1 | Hanging cloth stands off the legs | a clear gap from hip down to hem | hugs the thighs like leggings, under 9 cm away |
| S2 | Hangs below the pelvis | the moving part starts at the hips or lower | loose only around the shoulders (then use `"cloak": true`) |
| S3 | Splits between panels | open front or side slits, 15° or wider | one closed tube |
| S4 | Fringe, tassels, cords as separate pieces | each strip its own mesh island | welded into the garment |
| S5 | Strip proportions | 6 cm or longer, 2.5× as long as it is wide, hanging down | stubby, or lying flat |
| S6 | Thin sheet, not a solid block | a single cloth surface, modest thickness | a thick closed solid with inner faces |
| S7 | Stiff parts kept apart from swinging parts | fur mantle, pauldrons, plates as their own pieces, ending above the skirt | mantle and skirt fused into one shell |
| B1 | Vertex count | under 15,000 | over 50,000 |
| B2 | Body bones used | under 20, leaving room for cloth bones | over 40 |
| B3 | Item record fits the shape | clothing or light class, cloth or leather, body / belt / back slot | medium, heavy or plate class on a cloak |

## Must: what Kenshi and LEAF need to load it at all

- **Body weights from Kenshi's skeleton.** The worn mesh is skinned to Kenshi's body skeleton and nothing else. Kenshi makes every
  worn mesh share the body's skeleton without checking it matches, so extra bones draw scrambled. LEAF hangs each cloth bone from
  the body bones its vertices already follow, so good body weights give a good attachment line. Meshy's own auto-rig doesn't
  carry over: re-skin it in Blender from Kenshi's body (a weight transfer from the body mesh is a good start).
- **3 weights per vertex, 60 bones per submesh.** Kenshi's skin shader reads 3 weights and 60 bones per submesh. LEAF adds its
  cloth bones inside that same 60, so a garment that already uses 40 body bones leaves little room for motion. A garment whose own
  weights use more than 60 bones is refused.
- **Tangents and binormals.** Export with both, like the vanilla meshes (Kenshi IO: export_tangents, export_binormals). Without
  binormals a mesh draws in some sessions and not others. On RE_Kenshi, LEAF works out missing ones for its automatic rig, but refuses a
  `rig_mesh` without them. LEAF on Meitou doesn't check. No shared geometry either: one vertex buffer per submesh.
- **Kenshi's bind pose, both bodies.** Fit the garment on Kenshi's male and female bodies in their bind pose, and export one mesh
  for each. Model space, about 10 units per metre, front toward +Z. A garment generated in another pose has to be posed onto
  Kenshi's body before skinning.

## Shape: what decides what swings

Auto-cloth frees vertices that sit away from the body, below the pelvis, and outside the sleeves and feet. A long cape that hangs off the
back as its own piece is freed from near its top. It groups them into
panels around the body and gives each panel a grid of cloth bones, pinned at its top. Long thin separate pieces become chains that
swing like pendulums. Everything else keeps its body weights exactly.

- **Leave air between cloth and legs.** Looseness is measured as distance from the body. Robes and dresses that hug the legs are
  found mostly tight and barely move (a monk robe came out under 3% loose). Flare the hem away from the thighs.
- **Panels, with gaps between them.** Loose cloth is cut into panels wherever there is a gap of 15° or more around the body, and no
  panel spans more than 150° (220° with `"cloak": true`, or one closed ring with `"wrap": true`). An open-front coat or a skirt with side slits splits cleanly; a closed tube gets split wherever the
  arcs happen to fall.
- **Fringe and tassels as separate islands.** A strip becomes a chain when it is its own connected piece, at least about 6 cm
  (0.6 units) long, at least 2.5× as long as it is wide, hanging down, under 8 cm (0.8 units) thick, and under a third of the garment.
  At most the 8 biggest strips of a garment become chains, fewer if bones run short. Fused into the main
  surface, it moves with the panel or not at all. Generators often weld everything into one shell, so cut strips loose before export.
- **A sheet, not a block.** Hanging cloth works best as one surface with modest thickness. A thick closed solid with inner faces
  doubles the vertices and gives the panel finder two surfaces to fight over. Remove hidden inner faces.
- **Keep heavy parts out of the hanging part.** A fur mantle, pauldrons or plates fused with a long skirt let the pinned top of the
  cloth climb into the mantle, which then tears or flies out as a slab. Model them as separate pieces that end above where the
  cloth starts to hang. Stiff items (85% or more on one bone, or only one or two
  bones in all) stay completely still, on purpose. Backpacks are the exception: they sway, and their straps swing.
- **Tight where it should be tight.** Sleeves, boots and fitted bodices stay on their body weights. A full bodysuit is detected and
  kept still.
- **At least 10 % loose.** An item moves when 10 % or more of its vertices stand away from the body: more than 9 cm (0.9 units) below the hips, or
  14 cm (1.44 units) above them. For one that is just under,
  use `"autocloth": "force"`.

**If the cloth comes loose in the wrong place,** `leaf.json` can tell LEAF where it is attached: `"pin"` (`"auto"`, `"top"` or
`"rigid"`), and `"wrap": true` for a closed skirt or poncho ([modder-spec.md](modder-spec.md), "Automatic cloth").

## Budget: cost per wearer

| Garment (measured) | Vertices | Cloth cost per frame |
|---|---|---|
| Dustcoat (vanilla, moves well) | 13,698 | 0.49 ms |
| Median cloth garment in the sweep | - | 0.30 ms |
| A 362,000-vertex Workshop cloak | 362,000 | 8.7 ms |

LEAF's budget is 2 ms per frame for every character on screen together. Aim for under 15,000 vertices per garment; decimate or
remesh generator output to a target count before skinning.

**The item record:** LEAF keeps heavy, medium and plate armour still, except its cords, rags and straps. Give a cloak clothing or light class and a cloth or leather
material, on the body, belt, back or neck slot. If a heavy item really should move, whitelist it in your `leaf.json` with
`"autocloth": "force"`, and pick how it moves with `"feel"`. A long cloak that tears at the waist can drape as one sheet with
`"cloak": true` ([modder-spec.md](modder-spec.md), Item rules).

## A Meshy workflow that scores well

1. Generate the garment on its own, upright and symmetric, with no body inside it.
2. Remesh or decimate to about 15,000 vertices or fewer; delete inner and hidden faces.
3. Separate the fringe, tassels and cords into their own mesh pieces; keep mantles and plates as separate pieces that end above the
   hanging cloth.
4. In Blender with Kenshi IO, load Kenshi's male body and skeleton, then scale, turn and fit the garment onto it in the bind pose.
   Leave clearance from the legs.
5. Transfer weights from the body mesh, clean up the attachment line, and limit to 3 weights per vertex.
6. Export the .mesh with tangents and binormals, linked to male_skeleton.skeleton.
7. Repeat steps 4 to 6 on the female body. Convert textures to Kenshi's DDS set; generator PBR maps need converting.
8. For a test run, open an issue and say it's OK for our tools to work on your meshes. We run them through LEAF's sweep (walk, run,
   stop, turn and jump, in still air and in wind), keep the files outside our repositories, and send back only the measurements.

## Ownership: your assets stay yours

- **Making a garment LEAF-ready doesn't change who owns it.** Bone names from the Rig Convention and a `leaf.json` are instructions
  LEAF reads, not LEAF code, so your mesh and textures keep whatever licence you give them. LEAF's GPL covers LEAF itself.
- **Your Meshy plan sets the terms.** Per Meshy's help pages: models made on the free plan are CC BY 4.0 (commercial use allowed with
  a credit to Meshy); models made on a paid plan are yours outright. Check Meshy's current terms before you ship.
- **Never ship Kenshi's own files.** Kenshi's body meshes and skeletons are for fitting and skinning in Blender only. Your mod links
  to the game's skeleton by name; it never includes the game's files.
- **Your inputs.** Reference images or concepts you give a generator should be your own or licensed for this use.
- **Credits.** List everyone whose work is in the item in your `leaf.json` `"credits"`.

## Where the automatic rig is weak

- **Capes that hang from the shoulders.** A long one that hangs off the back as its own piece works by itself. A short one, or one that
  wraps the torso, stays quiet. Use
  `"autocloth": "force", "cloak": true`, or a hand rig ([rigging.md](rigging.md)).
- **Long robes between the legs.** Cloth that hugs the legs barely moves. Score S1 honestly.
- **Layered capes, wings and ponchos** that must hang exactly one way: these are worth a hand rig.
- **Other races.** The rules are tuned on Kenshi's human male and female bodies.

By PZA. Part of LEAF's documentation, GPLv3 or later. Numbers from LEAF's auto-rig and the auto-cloth sweep of 311 garments
(3,732 runs, November 2026). Kenshi, Meshy and Kenshi IO belong to their owners and are named only to describe the workflow.
Not legal advice.
