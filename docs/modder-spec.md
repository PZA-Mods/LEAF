# LEAF modder spec (draft, leaf.json version 1)

**Status: DRAFT for LEAF 1.0.** Nothing here is final until LEAF 1.0 ships. Author: PZA. Licence: this text is part of
LEAF (GPLv3 or later).

LEAF (Loose Ends Attachment Framework) is an RE_Kenshi plugin that simulates capes, cloth, chains, beads and tassels on
Kenshi characters. A content mod makes something move with LEAF in one of three ways, from least to most work:

1. **Nothing at all (auto-cloth, opt-in beta in 1.0).** If the player turns auto-cloth on, LEAF rigs loose garments
   by itself at run time. You can opt your items out (see `autocloth` below).
2. **Bone names (the LEAF Rig Convention).** Give your mesh's skeleton bones named by the convention. No code, no JSON.
3. **`leaf.json`.** A small file in your mod folder that picks the rig source per item, tunes it, defines simple
   chains on body bones, and holds your credits.

The code that implements this spec: `src/RigConvention.h` (bone names), `src/LeafJson.h` (leaf.json and the
precedence rule). Both are pure C++ (offline tests and fuzzers live in the development repository).

---

## 1. The LEAF Rig Convention (bone names)

LEAF looks at the bone names of every worn item's skeleton. Two patterns:

| Pattern | What it is |
|---|---|
| `LEAF_cloth_<name>_r<row>_c<col>` | one cell of a cloth grid (cape, skirt, banner). Row 0 is pinned. |
| `LEAF_cloth_<name>_root` | optional: the grid's root bone (row 0 may hang from it). |
| `LEAF_chain_<name>_<NN>` | one link of a chain (tassel, strap, braid, ponytail). Link `01` is pinned. |

Rules:

- **`<name>`**: 1 to 47 characters from `A-Z a-z 0-9 _ -`. It may contain underscores (`coat_g0` is fine): LEAF reads
  the row, column and link numbers from the END of the bone name. Names are case-sensitive.
- **Numbers**: 1 to 3 decimal digits; leading zeros are allowed (`r01_c02` = `r1_c2`). Rows and columns count from 0,
  chain links from 01.
- **Cloth grids**: every cell `r0..R-1 x c0..C-1` must exist exactly once. At least 2 x 2, at most **14 rows x 12
  columns**. A missing cell rejects the whole grid (LEAF logs which grid and why).
- **Chains**: links `01..N` without gaps or repeats, 2 to **32** links.
- **Per skeleton**: up to 8 cloth grids and 8 chains. Bones starting with `LEAF_cloth_` / `LEAF_chain_` that don't
  parse are counted and logged as malformed; they never become rig bones.
- **Parenting** (checked by LEAF, each failure logged with the rig's name):
  - a cloth cell may hang from the cell **directly above it** (same column, row - 1), from the grid's `_root`, or from
    any bone outside the grid (a body bone, or another rig's bone: a tassel on a cape hem is fine);
  - a row-0 cell may NOT hang from any cell of its own grid; the root may not hang from its own cells;
  - a chain link may hang from the **link before it** or from a bone outside the chain; link 01 may not hang from
    its own chain;
  - no parent loops, no out-of-range parents.
  Both "flat" rigs (every bone hangs from one body bone or the root) and "chained" rigs (each bone hangs from the one
  above, as Blender makes them) work; LEAF logs which style it found.
- **The anchor**: the bone row 0 / link 01 hangs from. It is where the rig is pinned to the body.

### Kenshi limits you must respect

- **60 bones per submesh** (Kenshi's skin shader, `data\materials\deferred\skin.hlsl`, `#define BONES 60`). Body bones
  your garment already uses count too. A 7 x 6 grid = 42 cloth bones, leaving 18 for the body: plan for it, or split
  the garment into submeshes.
- **3 bone weights per vertex** are read by the GPU. Weight to at most 3 bones (Kenshi IO keeps the 3 heaviest).
- **Vertex layout**: export WITH tangents AND binormals (Kenshi IO: `export_tangents`, `export_binormals`), like
  vanilla meshes. A mesh without binormals draws in some sessions and not in others; LEAF refuses such a mesh and logs
  it (its load-time vertex-layout check).
- Bind pose: model space, +Z is the wearer's front. Kenshi's model scale is about 10 units per metre.
- **Kenshi makes every worn mesh share the body's skeleton without checking it matches.** A worn mesh weighted to
  extra (cloth) bones draws scrambled, in the world and in the portraits. So the item you WEAR must be skinned to the
  body skeleton only; put the cloth bones on a separate rig mesh and name it with `rig_mesh` (below).

### Worn mesh and cloth rig (`rig_mesh`)

Ship two meshes per body: the **worn** mesh (body bones only, linked to Kenshi's `male_skeleton.skeleton` /
`female_skeleton.skeleton`; this is what the item record points at) and the **rig** mesh (the same garment with your
Rig Convention bones, its own `.skeleton` = the body skeleton with the cloth bones appended). The rule
`{ "mesh": "my_cape_worn.mesh", "rig_mesh": "my_cape.mesh" }` makes LEAF hide the worn mesh and hang the rig on the
wearer while LEAF draws it; when LEAF doesn't (far away, LEAF removed, a fault), the worn mesh shows, so the item
never vanishes. Portraits always show the worn mesh. The rig takes the worn item's materials (texture, dye) when both
meshes have the same submeshes in the same order. PZA's `worn_from_rig` tool makes the worn mesh from the rig (each
cloth weight moves to the body bone that cloth hangs from).

---

## 2. leaf.json

Put `leaf.json` in your mod's folder (next to your `.mod`). It is UTF-8 **strict JSON**: no comments, no trailing
commas, double quotes only, no duplicate keys. To write a comment, use a key starting with `_` (`"_comment": "..."`):
LEAF ignores those silently. Any other unknown key is a **warning** in the log (so a typo is easy to find), never an
error.

### Full example

```json
{
  "leaf": 1,
  "mod": "My Cape Mod",
  "credits": [ { "name": "Your name", "role": "mesh and rig" }, "A friend" ],
  "items": [
    {
      "mesh": "my_cape.mesh",
      "use": "bones",
      "preset": "cape",
      "layer": "outermost",
      "stiffness": 0.4,
      "looseness": 0.6,
      "wind_drag": 1.0,
      "max_swing": 75,
      "gravity": 1.0,
      "colliders": true,
      "pins": { "rows": [0], "cells": [[1, 0], [1, 5]] },
      "rigs": { "*": { "wind_drag": 1.2 }, "hood": { "stiffness": 0.8 } }
    },
    {
      "item": "12345-my_cape_mod.mod",
      "mesh": "my_belt.mesh",
      "attach": [
        { "type": "chain", "name": "tassel", "bone": "Bip01 Pelvis", "offset": [1.0, -0.5, 1.2],
          "links": 6, "length": 3.0, "piece": "my_bead.mesh", "preset": "bead_strand", "wind_drag": 0.05 }
      ]
    },
    { "mesh": "my_tight_vest.mesh", "autocloth": false }
  ]
}
```

A complete example mod folder (no game files): `examples/leaf-example-cape/`.

### Top level

| Key | Type | Required | Meaning |
|---|---|---|---|
| `leaf` | whole number | **yes** | schema version. This LEAF reads `1`. A file without it, or with a newer number, is ignored (logged). |
| `mod` | string | no | display name for the log and the LEAF window. |
| `credits` | array | no | strings, or `{ "name": ..., "role": ... }`. Up to 32. Shown by LEAF; please credit everyone whose work you used. |
| `items` | array | no | item rules, below. Up to 512. |

### Item rules

Each rule matches worn items by **`mesh`** (the mesh file name; folder and case are ignored) and/or **`item`** (the
item's string id). A rule needs at least one of them; with both, both must match.

| Key | Type | Default | Meaning |
|---|---|---|---|
| `mesh` | string | | mesh file name, e.g. `my_cape.mesh` |
| `item` | string | | item string id |
| `rig_mesh` | string | | the cloth rig LEAF draws **instead of** the worn `mesh` (file name). Needs `mesh`; goes with `use` `"bones"` or no `use`. See "Worn mesh and cloth rig" below. |
| `use` | `"default"`, `"bones"`, `"attach"`, `"autocloth"`, `"none"` | `"default"` | which rig source to use (see Precedence). `none` switches LEAF off for this item. |
| `autocloth` | true / false / `"force"` | not set | `false` opts the item out of auto-cloth. `"force"` whitelists it: auto-cloth past the armour-class rule (heavy armour and metal plate are otherwise kept still) and past the 10% looseness check. The player's `LEAF.ini` switch still decides whether auto-cloth runs at all, and a rigid accessory (a backpack) stays rigid. `"force"` next to `"use": "none"`, `"bones"` or `"attach"` is an error. |
| `feel` | `"cloth"`, `"light"`, `"medium"`, `"heavy"` | not set | how the garment moves under auto-cloth, instead of the feel its armour class gives it. `"cloth"` and `"light"` also count it as cloth or leather, so the armour-class rule no longer holds it still. Unknown values are a warning and are ignored. |
| `cloak` | true / false | false | drape the whole garment as one cloak sheet, pinned at the shoulders, with a cape-like hem flutter, instead of cutting it into panels below the pelvis. For long cloaks that otherwise tear at the waist. Goes with auto-cloth (usually `"autocloth": "force"`). |
| `attach` | array | | chains LEAF builds itself on a body bone (below). |
| `rigs` | object | | per-rig tuning: `{ "<rig name>": { tuning }, "*": { tuning } }`. Up to 16. |
| tuning keys | | | any key of the Tuning table, for every rig of the item. |

Tuning for one rig = the item's tuning keys, then `rigs."*"`, then `rigs."<name>"` (later wins). Keys you don't set
keep LEAF's own defaults (and the player's Liveliness setting still applies on top).

### Tuning

| Key | Type | Range | Meaning |
|---|---|---|---|
| `preset` | string | `default`, `cape`, `heavy_cloak`, `light_cloth`, `bead_strand`, `hair` | a tuned starting point. Unknown names are a warning. |
| `stiffness` | number | 0..1 | how strongly the cloth / chain keeps its shape. |
| `looseness` | number | 0..1 | how far it may move away from its rest shape. |
| `wind_drag` | number | 0..4 | how much the wind and the wearer's speed push it (beads ~0.05, cloth ~1). |
| `max_swing` | number | 0..180 | largest swing angle in degrees. |
| `gravity` | number | 0..4 | gravity multiplier. |
| `colliders` | true / false | | collide with the wearer's body (on by default). |
| `layer` | string | `skin`, `belt`, `over`, `outermost` | which worn layer it sits over (collides with everything below). |
| `pins` | object | | which bones stay fixed to the body: `{ "rows": [0, 1], "cells": [[row, col], ...], "links": [1] }`. Replaces the default pins (row 0 / link 1). Up to 64 per list. Rows 0..13, columns 0..11, links 1..32. |

Numbers outside their range are **clamped** with a warning. A value of the wrong type (a string where a number goes, an
unknown `layer`) **drops that one item** with an error naming the line; the other items still load.

### Attachments (`attach`, version 1: chains only)

A chain LEAF builds itself: no extra bones in your mesh. Up to 8 per item.

| Key | Type | Required | Meaning |
|---|---|---|---|
| `type` | `"chain"` | no | the only type in version 1 (cloth comes from bones or auto-cloth). |
| `name` | string | yes | rig name (same characters as a Rig Convention name); unique within the item. |
| `bone` | string | yes | the body bone it hangs from, e.g. `"Bip01 Pelvis"`. |
| `offset` | [x, y, z] | no | hang point in that bone's space, model units (about 10 per metre), each -100..100. |
| `links` | whole number | yes | 2..32. |
| `length` | number | yes | total length, model units, 0.01..100. |
| `piece` | string | no | mesh file drawn for each link (a bead, a ring). |
| tuning keys | | no | as above. |

### Matching and several mods

- All `leaf.json` files are read in **load order**. For a worn item, the **last** mod in the load order with a matching
  rule wins (like Kenshi's own "last mod wins").
- Inside one file the most specific rule wins: `mesh` + `item` > `item` > `mesh`; then the first one. Two rules with
  the same match are a warning.

---

## 3. Precedence: which rig an item uses

For every worn item LEAF picks ONE source, in this order, and logs the choice:

1. **FCS item record** (stretch goal; not in 1.0's first builds): LEAF fields on the item record itself.
2. **leaf.json**, if a rule matches:
   - `"use": "none"`: nothing (LEAF leaves the item alone);
   - `"use": "attach"`, or `"use"` not set and the rule has `attach`: the JSON chains;
   - `"use": "bones"`: the Rig Convention bones; if the skeleton has no valid rig, nothing (never falls through);
   - `"use": "autocloth"`: auto-cloth, if the player has it on and the garment suits it; otherwise nothing.
   - `"autocloth": "force"`: auto-cloth if the player has it on, even for heavy armour, metal plate or a garment
     that hugs the body (the whitelist).
3. **Rig Convention bones** on the mesh's skeleton (tuned by a matching rule, if any).
4. **Auto-cloth**, only if the player turned it on in `LEAF.ini` and the garment suits it. `"autocloth": false` in a
   matching rule wins over this step. A mod can ask for auto-cloth, and whitelist a garment past LEAF's own suitability
   rules with `"force"`, but never past the player's switch.
5. **None.**

The log line looks like this (in `RE_Kenshi_log.txt`, prefix `[LEAF]`):

```
rig source for 'My Cape' (my_cape.mesh): Rig Convention bones - leaf.json says "use": "bones"; bone rigs 1, leaf.json rule from mods/MyCapeMod/leaf.json, auto-cloth off
```

---

### LEAF's built-in list

LEAF ships its own `leaf.json` (in `mods\LEAF\`, and in LEAF on Meitou's folder). It whitelists or opts out garments whose
own mods have no `leaf.json`, for example a Workshop cloak LEAF's class rule would otherwise hold still. It is read
FIRST, so every other mod's `leaf.json` ranks above it: a garment's own author always has the last word. Today it holds
the Warlord Cloak (Proving Grounds): `"autocloth": "force"`.

## 4. What LEAF logs (so you can debug your mod)

- Each `leaf.json` it reads: accepted or rejected, with **file, line and column** for syntax errors
  (`line 12, column 5: trailing comma before '}'`), every warning (unknown keys, clamped numbers, ignored folders in
  `mesh`) and every dropped item with the reason.
- Per worn item: the precedence line above.
- Per skeleton: each rig found (name, rows x columns or links, parenting style, anchor bone) and each rig rejected with
  its reason (`cloth 'cape': grid has a missing cell`, `chain 'tassel': a link hangs from a link of its chain other than
  the one before it`), plus the number of malformed `LEAF_` bone names.
- Meshes refused by the vertex-layout check, with the missing shader input.

## 5. Limits (hard caps, so a broken file can't hurt the game)

| What | Limit |
|---|---|
| leaf.json size | 256 KB |
| nesting depth | 24 |
| string length (keys too) | 1024 bytes |
| entries per array / object | 1024 |
| values per file | 32768 |
| number literal | 40 characters, must fit a double |
| items / credits / attachments / rig tunings / pins | 512 / 32 / 8 per item / 16 per item / 64 per list |
| cloth grid | 14 rows x 12 columns, 8 grids per skeleton |
| chain | 32 links, 8 chains per skeleton |
| Kenshi | 60 bones per submesh, 3 weights per vertex |

## 6. Versioning

`"leaf": 1` is this document. New optional keys may be added to version 1 (older LEAFs warn about them and carry on).
A change that would make an old file mean something different gets a new version number; LEAF keeps reading version 1.
