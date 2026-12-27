# LEAF rigging conventions

How to rig a cape, a skirt, a tassel, a tail or a weapon sash by hand so LEAF moves it. For the `leaf.json` keys see
[modder-spec.md](modder-spec.md); to choose between a hand rig and the automatic one, start at [modders.md](modders.md).

Checked against the released code: **LEAF 1.0.0-beta.8.2** (RE_Kenshi) and **LEAF on Meitou 0.6.25**, December 2026.

## Which rig do you need?

| You are rigging | Bones | Rule in `leaf.json` | RE_Kenshi | Meitou |
|---|---|---|---|---|
| A cape, poncho, skirt, wing or banner worn as an item | `LEAF_cloth_<name>_r<row>_c<col>` | `rig_mesh` | yes | yes |
| Tassels, ribbons, hood strips on that same item | `LEAF_chain_<name>_<NN>` | `rig_mesh` | yes | yes |
| A sash or tassel on a weapon | `Root` + `LEAF_chain_<name>_<NN>` | `attach_rig` | being tested | yes |
| A cord tied to a weapon at both ends | `Root` + `LEAF_cord_<name>_<NN>` | `attach_rig` | being tested | yes |
| A tail, braid or cable that is part of a body mesh | `Sway_<name>_<NN>` | `chains` | no | yes |

"Being tested" means it is in test builds and not in the Workshop version yet.

## The four rules that matter most

1. **Ship two meshes: a worn mesh and a rig mesh.** The cloth bones go on the rig mesh only.
2. **Name the rig mesh in `leaf.json` with `rig_mesh`.** Cloth bones do nothing without that line, in either game.
3. **Row 0 and link 01 are the pinned ones.** They ride on the body. Everything after them swings.
4. **One missing or misnamed cell rejects the whole grid.** If a whole last row or column is misnamed, LEAF builds a smaller grid without
   saying so. Compare the number of grids and chains in the log with yours.

## 1. Worn mesh and rig mesh

Kenshi makes every worn mesh share the body's skeleton and never checks that the two match. A worn mesh weighted to extra bones
draws scrambled. So a hand-rigged item is two meshes per body:

| | Worn mesh | Rig mesh |
|---|---|---|
| Example | `my_cape_worn_m.mesh` | `my_cape_m.mesh` |
| Who draws it | Kenshi | LEAF |
| When you see it | portraits, far away, or without LEAF | when LEAF moves the item |
| Named in | the item in the FCS | `rig_mesh` in `leaf.json` |
| Skeleton | Kenshi's own, by name: `male_skeleton.skeleton` or `female_skeleton.skeleton` | your own file: the body skeleton with your cloth bones added at the end |
| Weighted to | body bones only | body bones and cloth bones |

```json
{
  "leaf": 1,
  "mod": "My Cape Mod",
  "items": [
    { "mesh": "my_cape_worn_m.mesh", "rig_mesh": "my_cape_m.mesh" },
    { "mesh": "my_cape_worn_f.mesh", "rig_mesh": "my_cape_f.mesh" }
  ]
}
```

- **Rig first, then make the worn mesh from it.** Copy the rig mesh, move every cloth bone's weights to the body bone that cloth hangs
  from, delete the cloth bones, and link it to Kenshi's skeleton. The two then have the same shape.
- **Same submeshes in the same order.** The rig then takes the worn item's textures and dye. If the number of submeshes differs, it can't.
- **Keep the rig's `.skeleton` next to the rig mesh.** LEAF on Meitou looks only in that folder.
- **Don't move the body bones.** They must stay where Kenshi's skeleton has them in the bind pose. LEAF on Meitou refuses a rig whose
  body bones are more than 0.05 units off, and uses the automatic rig instead.
- **One hand rig per character on RE_Kenshi.** If someone wears two items with a `rig_mesh`, the first one found is drawn. The
  other keeps its still worn mesh.

## 2. Bone names

| Pattern | What it is |
|---|---|
| `LEAF_cloth_<name>_r<row>_c<col>` | one cell of a cloth grid |
| `LEAF_cloth_<name>_root` | optional: a bone between the body and row 0 |
| `LEAF_chain_<name>_<NN>` | one link of a chain |

- **`<name>`** is 1 to 47 characters from `A-Z a-z 0-9 _ -`. Underscores are fine (`coat_g0`), because the row, column and link numbers
  are read from the end.
- **Upper and lower case count**, in the prefix too: `leaf_cloth_...` is not found.
- **Numbers** have 1 to 3 digits, and leading zeros are fine: `r01_c02` is `r1_c2`.
- **Rows and columns start at 0. Chain links start at 01.**

### Cloth grids

```
LEAF_cloth_cape_r0_c0   r0_c1   r0_c2   ...   <- row 0: pinned, along the shoulders
LEAF_cloth_cape_r1_c0   r1_c1   r1_c2   ...
        ...
LEAF_cloth_cape_r6_c0   r6_c1   r6_c2   ...   <- last row: the hem
```

- From 2 x 2 to **14 rows x 12 columns**.
- Every cell must be there exactly once. A missing cell rejects the grid.
- 7 rows x 6 columns is a good first cape.

### Chains

- **2 to 32 links**, numbered 01, 02, 03 without gaps or repeats.
- Space the links evenly. Two links in the same place are refused.

### Per skeleton

Up to **8 grids and 8 chains**. Give each its own name: `LEAF_cloth_back_...`, `LEAF_cloth_front_...`, `LEAF_chain_hoodL_...`.

## 3. Parenting

The **anchor** is the body bone that row 0 or link 01 hangs from, directly or through the root.

| Bone | May hang from | May not hang from |
|---|---|---|
| Row 0 of a grid | a body bone, or the grid's `_root` | a cell of its own grid |
| Any lower cell | the cell directly above it, the `_root`, or a body bone | a neighbour in its row, a cell below it |
| `_root` | a body bone | its own cells |
| Chain link 01 | a body bone, or a bone of another rig | its own chain |
| Any later link | the link before it, or a bone outside the chain | any other link of its chain |

- **Chained or flat, both work.** Chained means each cell hangs from the one above, which is what extruding in Blender gives you. Flat means
  every cell hangs from the same body bone.
- **Every cloth bone must lead up to a body bone** (`Bip01 ...`). LEAF on Meitou refuses a cloth bone with no parent.
- **Parents come first.** Add the body bones, then the cloth bones, each after its parent. LEAF on Meitou refuses one that hangs from a
  later bone.
- **A tassel on a cape's hem doesn't follow the hem on RE_Kenshi.** Link 01 may hang from a cell of the cape, but LEAF pins it to the first
  body bone above that. Model hem fringe as part of the grid.

Good anchors: `Bip01 Spine2` for capes and ponchos, `Bip01 Pelvis` for skirts, `Bip01 Head` for headwear.

## 4. Front, back or all the way round

LEAF looks at where a grid's cells sit in the bind pose, compared with its anchor bone. **Row 0 counts too**, so model it behind the bone
for a back cape, not on top of the shoulder line.

| The cells are | LEAF treats it as | What it does |
|---|---|---|
| all behind | a back cape | keeps it behind the body |
| all in front | a front panel | keeps it in front of the body |
| on both sides | a wrap | pushes it straight out of the body, with no side of its own |

So a poncho works best as **two grids**, one behind and one in front. A few cells that reach round the side turn a cape into a wrap, and it
loses the help that keeps it on the back. End the columns at the sides, and weight what goes past them to the body.

## 5. Weights and mesh rules

- **At most 3 bones per vertex.** Kenshi's skin shader reads three.
- **At most 60 bones per submesh**, body bones included. A 7 x 6 grid is 42 bones, which leaves 18 for the body. If you need more, split the
  garment into submeshes. LEAF on Meitou also has a limit of 255 bones for the whole character.
- **Blend the attachment.** Weight the collar or waistband to the body bone, share the next strip between the body bone and row 0, and leave
  the hanging part to the cloth bones only.
- **Leave no body weight in the hem.** It would pull at the thighs with every step.
- **Export with tangents and binormals** (Kenshi IO: `export_tangents`, `export_binormals`). A rig mesh without binormals is refused on
  RE_Kenshi, and the log names the missing input.
- **Model space:** +Z is the wearer's front, +Y is up, and 10 units are one metre. Use Kenshi's bind pose, and make one set for the male body
  and one for the female body.

## 6. Tuning a hand rig

Five numbers in `leaf.json` tune a hand rig's grids on top of the player's settings. Set them for the whole item, or per grid under `rigs`:

```json
{
  "mesh": "my_cape_worn_m.mesh",
  "rig_mesh": "my_cape_m.mesh",
  "stiffness": 0.5,
  "max_swing": 30,
  "rigs": { "front": { "stiffness": 0.6, "wind_drag": 0.5 } }
}
```

| Key | Range | On a hand rig | Meitou, default solver |
|---|---|---|---|
| `stiffness` | 0 to 1 | resists bending, and pulls back to the shape you modelled. 0.3 is loose cloth, 0.85 is a stiff wing | only the pull back to the shape, from about 0.36 up, and not on a front panel |
| `looseness` | 0 to 1 | flutter. 0.5 leaves the player's setting alone | no effect |
| `max_swing` | 1 to 180 | limits how far the cloth twists, in degrees. Only a value below the player's own limit (45 at first) changes anything. 0 is ignored | no effect |
| `gravity` | 0 to 4 | multiplies the weight. 1 changes nothing | works |
| `wind_drag` | 0 to 4 | multiplies the air and wind. 1 changes nothing | the wind only, not the air from running |

- LEAF on Meitou has two cape solvers. The last column is **XPBD**, the default. With **Cape solver** on *Legacy*, all five keys work as on
  RE_Kenshi.
- `stiffness` never makes a grid looser than the player's settings.
- Give each worn mesh its own `rig_mesh` if they need different numbers. On RE_Kenshi the numbers belong to the rig mesh.
- These keys tune **grids**. Chains on a hand rig follow the player's settings. On Meitou, `"trail": 1` makes them stream behind a runner.
- Give the rule a `mesh` and no `item`: a rule with an `item` id can draw a hand rig on Meitou, but its tuning, `spread`,
  `flight`, `trail` and `air` are ignored.
- A grid can open when its wearer runs, like a wing: see `spread` and `flight` in the [spec](modder-spec.md).

## 7. Weapon sashes and cords (Meitou)

A ribbon on a polearm, a tassel on a scabbard. The weapon stays an ordinary Kenshi weapon and LEAF hangs a second mesh on it.

- **The rule goes on the weapon's mesh**, and `attach_rig` names the sash mesh:
  `{ "mesh": "my_polearm.mesh", "attach_rig": "my_polearm_sash.mesh", "hang": 0.6 }`
- **Model the sash in the weapon's own space.** The origin is where the hand holds the weapon, with the weapon mesh's axes.
- **It has its own small skeleton with no body bones:** one bone without a parent (call it `Root`, the knot) and everything else under it,
  3 to 64 bones in all: the knot and at least two links, or the knot and three cord joints. Keep the `.skeleton` next to the sash mesh.
- **Hanging sash or tassel:** chains named `LEAF_chain_<name>_<NN>` under the knot.
- **Cord held at both ends:** at least three joints named `LEAF_cord_<name>_<NN>`, in a line from one ring to the other. The first and last
  joint stay on the weapon. Tassels named `LEAF_chain_...` can hang from any joint of the cord.
- **Same mesh rules:** 3 weights per vertex, with tangents and binormals.

The keys (`hang`, `max_swing`, `colliders`, `follow` and more) are in the [spec](modder-spec.md), "Weapon sashes".

## 8. Chains on a body mesh (Meitou)

For a race or creature whose own body has a tail, a braid or cables:

- **Every bone of the chain starts with `Sway_`**, for example `Sway_Tail_01`, `Sway_Tail_02`, `Sway_Tail_03`. Upper and lower case don't
  matter here.
- The first one hangs from a body bone, and each later one from the one before. The last bone is the tip.
- The rule names the **body** mesh: `{ "mesh": "my_race_body.mesh", "chains": ["Sway_Tail"], "preset": "tail", "max_swing": 60 }`

Without a rule, LEAF leaves these bones alone. On the original game the rule is ignored.

## 9. Checklist before you publish

- [ ] The item in the FCS points at the **worn** meshes.
- [ ] The worn meshes have no `LEAF_` bones and use Kenshi's skeleton by name.
- [ ] `leaf.json` has a `mesh` and `rig_mesh` line for the male and the female mesh.
- [ ] Every grid has all its cells, from `r0_c0` to the last one.
- [ ] Row 0 and link 01 lead to a body bone.
- [ ] 3 weights per vertex, 60 bones per submesh, tangents and binormals.
- [ ] Your `.skeleton` files are in the mod, next to the rig meshes. None of Kenshi's own files are.
- [ ] You ran, stopped, turned and got knocked down in it, in both body shapes.
- [ ] You looked at it once with LEAF switched off. The worn mesh should look right on its own.

## 10. When it doesn't move

**RE_Kenshi:** open `RE_Kenshi_log.txt` in Kenshi's folder and look for lines with `[LEAF]`.
**Meitou:** open `log.txt` in `%LOCALAPPDATA%\Meitou\versions\<your version>` and look for lines with `pza.leaf`.

On Meitou, test on **your own character at normal speed**. At first LEAF moves cloth only on the player's characters, on the nearest 6, and
stops when the game runs faster than 1.5x. The **Auto-cloth** switch also turns hand rigs and weapon sashes off.

| What you see | What it means |
|---|---|
| No line about your `leaf.json` | wrong folder, or the mod isn't enabled. It belongs next to your `.mod` |
| `leaf.json: ... 0 rig_mesh rule(s)` (RE_Kenshi) | no `rig_mesh` rule was read. Look for a warning just above |
| `new cloth wearer ... -> cloth rig ...` (RE_Kenshi) | the rule matched. That is not yet proof that the rig is drawn |
| `worn '...': hidden - LEAF draws the cloth rig` (RE_Kenshi) | your rig is on screen |
| `NOT found by Ogre` (RE_Kenshi) | the `rig_mesh` file name is wrong |
| `hand-rig cape up: ... grid(s), ... chain(s)` (Meitou) | the rig is running. Compare the counts with yours: Meitou drops a bad grid without naming it |
| `hand-rig cape refused: ...` (Meitou) | no grid or chain could be used. The reason follows |
| `hand rig: not loaded; the auto-rig stands in` (Meitou) | LEAF uses its automatic rig instead of yours. Check that the `.skeleton` is next to the rig mesh, that the body bones haven't moved, and that every cloth bone comes after its parent |
| `grid has a missing cell` | a name is wrong or a cell is missing |
| `mode differs from the first grid (dropped)` | one grid leads to a body bone and another doesn't. Parent both to the body |
| `layout check FAILED ... MISSING` (RE_Kenshi) | exported without tangents or binormals |
| Nothing moves on your own race (Meitou) | the name of the body's skeleton file must contain `male`, and the body mesh's name must not contain `dog`. Otherwise LEAF takes the race for an animal |
| The item is drawn scrambled | cloth bones on the **worn** mesh. They belong on the rig mesh |

## Limits at a glance

| What | Limit |
|---|---|
| Cloth grid | 2 x 2 to 14 rows x 12 columns, 8 grids per skeleton |
| Chain | 2 to 32 links, 8 chains per skeleton |
| Rig name | 1 to 47 characters |
| Weapon sash skeleton | 3 to 64 bones |
| Body chain prefixes | 8 per rule |
| Kenshi's skin shader | 60 bones per submesh, 3 weights per vertex |
| LEAF on Meitou | 255 bones per character, all worn items together |

By PZA. Part of LEAF's documentation, GPLv3 or later.
