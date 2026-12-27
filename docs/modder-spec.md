# LEAF spec: `leaf.json` version 1

Every key LEAF reads, what it does, and in which game. Rigging a mesh by hand (bone names, parenting, the two meshes) is in
[rigging.md](rigging.md). To choose a route first, start at [modders.md](modders.md).

Checked against the released code: **LEAF 1.0.0-beta.8.2** (RE_Kenshi) and **LEAF on Meitou 0.6.25**, December 2026. The format is a
draft until LEAF 1.0. Changes before then are listed in the release notes.

## The file

Put `leaf.json` in your mod's folder, next to your `.mod`. Both games read the same file.

```json
{
  "leaf": 1,
  "mod": "My Cape Mod",
  "credits": [ { "name": "Your name", "role": "mesh and rig" } ],
  "items": [
    { "mesh": "my_cape_worn_m.mesh", "rig_mesh": "my_cape_m.mesh", "stiffness": 0.3 },
    { "mesh": "my_long_cloak_m.mesh", "autocloth": "force", "feel": "cloth", "cloak": true },
    { "mesh": "my_tight_vest.mesh", "autocloth": false }
  ]
}
```

Write **strict JSON**: UTF-8, double quotes, no comments, no trailing commas, no key twice. LEAF on Meitou forgives comments and trailing
commas, but RE_Kenshi rejects the whole file. For a comment, use a key that starts with an underscore: `"_comment": "..."`.

| Key | Type | Meaning |
|---|---|---|
| `leaf` | whole number, **needed** | the version of the format: `1` |
| `mod` | text | a name for your mod |
| `credits` | list | up to 32 names, or `{ "name": ..., "role": ... }`. Kept with the file. The LEAF window doesn't show them yet |
| `items` | list | up to 512 rules, below |

## What works where

| Key | RE_Kenshi | Meitou |
|---|---|---|
| `mesh` | yes | yes |
| `item` (match by string id) | **not yet:** a rule with `item` never matches | yes, but it doesn't tune a hand rig |
| `rig_mesh`, tuning numbers, `rigs`, `spread` | yes | yes |
| `autocloth`, `feel`, `cloak`, `pin`, `wrap`, `use` | yes | yes |
| `chains` (tails on a body mesh) | ignored | yes |
| `flight`, `trail`, `air`, `regions`, `attach_rig` | no | yes |

If your mod is for both games, match by `mesh`.

**Read but not used yet, in either game:** `attach`, `pins`, `layer`, `"colliders": true / false`, and every `preset` other than `tail` and
`cable` on body chains. Nothing acts on them. Don't add `attach` to an item you want to move: on RE_Kenshi, a rule with `attach` and no
`use` also switches auto-cloth off for that item.

## Item rules

| Key | Value | Default | Meaning |
|---|---|---|---|
| `mesh` | text | | the worn mesh's file name. Folder and case are ignored |
| `item` | text | | the item's string id. See the table above |
| `rig_mesh` | text | | your hand rig, drawn instead of `mesh`. See [rigging.md](rigging.md) |
| `autocloth` | `true`, `false`, `"force"` | | `false` keeps the item still. `"force"` lets it move even if it is heavy armour, metal plate, or mostly tight to the body |
| `feel` | `"cloth"`, `"light"`, `"medium"`, `"heavy"` | from the armour class | how it moves. `"cloth"` is the liveliest |
| `cloak` | `true`, `false` | `false` | drapes the whole garment as one sheet from the shoulders. For cloaks that tear at the waist, and for short capes that end near the hips |
| `pin` | `"auto"`, `"top"`, `"rigid"` | off | tells the automatic rig where the cloth is attached. See below |
| `wrap` | `true`, `false` | `false` | one seamless ring of cloth, for skirts and ponchos that go all the way round. It applies when the cloth covers at least 330 degrees |
| `use` | `"none"`, `"autocloth"`, `"bones"`, `"attach"`, `"default"` | `"default"` | `"none"` switches LEAF off for the item. You rarely need the others: `"bones"` only goes with `rig_mesh`, and without one the item stays still |
| `rigs` | object | | tuning per grid: `{ "<grid name>": { ... }, "*": { ... } }`, up to 16 |
| `spread`, `flight` | object | | hand rigs that open at a run or in flight, below |
| `trail` | 0 to 1 | 0 | Meitou, hand rigs: strips stream behind a runner |
| `air` | 0.1 to 20 | 1 | Meitou, hand rigs: how much air the default cape solver gives this item |
| `regions` | list | | Meitou, backpacks: parts that hang or wave, below |
| `chains` | list | | Meitou: chains on a body mesh, below |
| `attach_rig` | text | | Meitou: a sash on a weapon, below |

A rule needs `mesh` or `item`. With both, both must match.

### Automatic cloth: which rule for which problem

LEAF rigs loose clothing by itself, and it is on by default. An item moves when at least 10 % of its vertices stand away from the body.
Heavy and medium armour and metal plate stay still, but their cords, rags and straps swing.

| Problem | Rule |
|---|---|
| Heavy or medium armour should move | `"autocloth": "force", "feel": "cloth"` |
| A long cloak tears at the waist | `"autocloth": "force", "cloak": true` |
| A short cape doesn't move | `"autocloth": "force", "cloak": true` |
| The cloth comes loose in the wrong place | `"autocloth": "force", "pin": "auto"`, then try `"top"` |
| Cloth hangs from a metal part | `"autocloth": "force", "pin": "rigid"` |
| A skirt has a seam that opens | add `"wrap": true` |
| It should not move at all | `"autocloth": false` |

`pin` measures along the cloth from where it is attached:

- `"auto"`: from where the cloth touches the body, and from stiff parts it is joined to.
- `"top"`: from the top edge of each piece.
- `"rigid"`: only from stiff parts it is joined to.

Two things no rule changes: the player can switch auto-cloth off, and on RE_Kenshi an item that sits almost completely on one bone, such as a
backpack, isn't turned into cloth.

## Tuning numbers

For hand rigs. (`chains` and `attach_rig` have their own keys, below. The automatic rig uses `feel`.)

| Key | Range | On a hand rig |
|---|---|---|
| `stiffness` | 0 to 1 | resists bending and pulls back to the modelled shape. Never looser than the player's settings |
| `looseness` | 0 to 1 | flutter. 0.5 changes nothing |
| `max_swing` | 0 to 180 | the twist limit in degrees. It can only be made tighter |
| `gravity` | 0 to 4 | multiplies the weight |
| `wind_drag` | 0 to 4 | multiplies air and wind |

For one grid, LEAF takes the item's own numbers, then `rigs."*"`, then `rigs."<grid name>"`. The later one wins. Numbers outside the range are
moved to the nearest end.

## Spread: grids that open at a run

For wings, tails and capes that fold at rest and open with speed. Hand rigs only.

```json
{
  "mesh": "my_wings_worn_m.mesh",
  "rig_mesh": "my_wings_m.mesh",
  "spread": {
    "from_speed": 3.5, "full_speed": 6.0, "ease": 0.4, "hold": 0.5,
    "rigs": { "wingL": [0.86, 0.42, -0.30], "wingR": [-0.86, 0.42, -0.30] }
  }
}
```

| Key | Default | Meaning |
|---|---|---|
| `rigs` | needed | for each grid, the direction it points when open: +x is the wearer's left, +y up, +z the front |
| `from_speed` | 3.5 | metres per second at which it starts to open |
| `full_speed` | 6.0 | metres per second at which it is fully open |
| `ease` | 0.4 | seconds to open or fold |
| `hold` | 0.5 | how firmly it holds the open pose, 0 to 1 |

- Each grid turns about its pinned row 0, until the line from row 0 to the last row points in that direction.
- Characters walk at about 2 to 4 m/s and run at 10 to 12 m/s.
- A grid you don't list never opens.
- A direction more than 170 degrees from the folded grid is refused. Pick one nearer to how it hangs.
- A mistake in the block is logged, and the grids hang as modelled. The rest of the item still works.

## Flight: poses for a flying wearer (Meitou)

For hand rigs that have a `spread`, together with PZA's WASD & Controller Support.

```json
"flight": {
  "ease": 0.3,
  "hover":  { "flap_hz": 4.0, "flap_deg": 25 },
  "cruise": { "flap_hz": 2.0, "flap_deg": 8, "fade_from": 10, "fade_to": 20,
              "rigs": { "wingL": [0.62, 0.30, -0.72], "wingR": [-0.62, 0.30, -0.72] } },
  "dive":   { "rigs": { "wingL": [0.30, 0.15, -0.94], "wingR": [-0.30, 0.15, -0.94] } }
}
```

| Pose | What the grids do |
|---|---|
| `hover` | open as in `spread`, and beat |
| `cruise` | point in the cruise direction. The beat fades out between `fade_from` and `fade_to` m/s |
| gliding | the cruise pose without a beat |
| `dive` | point in the dive direction, without a beat |

- The numbers above are the defaults. The directions are yours to set.
- Without a cruise direction a grid keeps the open pose. Without a dive direction it uses the cruise pose.
- A beat goes up to 6 per second and 45 degrees each way.
- `flight` without a `spread` is ignored, with a line in the log.

## Backpack regions (Meitou)

A pack is stiff, but a lamp or a banner on it can move. Mark each part with a box in the pack mesh's own bind space:

```json
{ "mesh": "my_pack.mesh", "regions": [
  { "type": "pendulum", "box": [-3.2, 8.0, -4.5, -1.8, 11.0, -3.0] },
  { "type": "sheet", "box": [1.0, 9.0, -6.0, 4.0, 16.0, -4.0] }
] }
```

`box` is one corner and the opposite one: `[x0, y0, z0, x1, y1, z1]`. A `pendulum` swings as one piece, and a `sheet` waves like cloth. Up to 8
per item.

## Weapon sashes (Meitou)

The rule goes on the **weapon's** mesh. How to build the sash mesh is in [rigging.md](rigging.md), section 7.

```json
{ "mesh": "my_polearm.mesh", "attach_rig": "my_polearm_sash.mesh", "hang": 0.6, "max_swing": 60, "material": "10-MyMod.mod" }
```

| Key | Value | Default | Meaning |
|---|---|---|---|
| `attach_rig` | text | | the sash mesh, a `.mesh` file name |
| `hang` | 0 to 1 | 0.6 | 0 keeps the modelled line along the weapon, 1 hangs straight down |
| `max_swing` | 1 to 175 | | the largest swing in degrees |
| `stiffness` | 0 to 1 | | how strongly it returns |
| `damping` | 0.05 to 2 | 0.12 for a cord | how fast it settles |
| `at` | `[x, y, z]` | `[0, 0, 0]` | moves the knot, each within 50 units |
| `material` | text | | the string id of the material record with its texture |
| `wind` | 0 to 4 | 0 | how much the wind moves it |
| `follow` | `"weapon"`, `"sheath"` | `"weapon"` | `"sheath"` keeps it on the scabbard when the blade is drawn |
| `collide_body` | `true`, `false` | `true` | `false` for a small tassel that lies against the hip |
| `radius` | 0 to 5 | 0 | how thick the sash is when it touches things |
| `colliders` | list | | up to 16 bars it can't enter: `{ "a": [x, y, z], "b": [x, y, z], "r": 0.5 }`, in the weapon's space |
| `auto_collider` | `true`, `false` | `false` | makes one bar from the weapon's own shape |
| `collide_links` | `true`, `false` | on with `radius` or a collider | checks every link against the bars |
| `keep_side` | `true`, `false` | `false` | cords only: stays on the side of the colliders it was modelled on |
| `cap_axis` | `"hang"`, `"posed"` | `"hang"` | what `max_swing` is measured from: the hanging line or the modelled one |
| `settle` | 0 to 2 | 0 | seconds to settle after it changes place |
| `links` | object | | other values for some links, by bone name or the start of one |
| `back`, `drawn` | object | | other values while the weapon is on the back, or in the hand |

- A cord reads `hang`, `damping`, `wind`, `radius`, `colliders` and `keep_side`. The rest is for hanging chains.
- `attach_rig` doesn't go with `rig_mesh`, `chains`, `use` or `"autocloth": "force"`.
- RE_Kenshi's Workshop version doesn't know these rules and logs warnings about them. The weapon looks normal there.

## Chains on a body mesh (Meitou)

For tails, braids and cables that are part of a race's or creature's body. The bone names are in [rigging.md](rigging.md), section 8.

```json
{ "mesh": "my_race_body.mesh", "chains": ["Sway_Tail"], "preset": "tail", "max_swing": 60 }
```

- `mesh` is the **body** mesh. `chains` lists 1 to 8 bone-name beginnings.
- `preset`: `tail` is heavy and slow, `cable` is light and quick. `max_swing` is 1 to 90 here. The other tuning numbers do nothing.
- It doesn't go with `rig_mesh`, `attach`, `use` or `"autocloth": "force"`.

## Which rule wins

- LEAF reads every enabled mod's `leaf.json` in **load order**. The **last** mod with a rule for the item wins.
- Inside one file, `mesh` + `item` beats `item`, and `item` beats `mesh`. After that, the first rule wins.
- LEAF's own list ([`dist/leaf.json`](../dist/leaf.json)) is read first, so **your file always beats it**. It mostly keeps plate armour still
  that the automatic rig would bend.

For one worn item, LEAF then goes through this list and stops at the first that fits:

1. `"use": "none"`: LEAF leaves it alone.
2. `rig_mesh`: your hand rig.
3. `"autocloth": false`: it stays still.
4. The automatic rig, if the player has it on and the item is loose enough.
5. Otherwise it stays still.

## What the log tells you

- **RE_Kenshi** (`RE_Kenshi_log.txt`, lines with `[LEAF]`): each `leaf.json` it read, with line and column for a syntax error. Unknown
  keys and numbers out of range are warnings. A value of the wrong type drops that one item.
- **Meitou** (`log.txt`, lines with `pza.leaf`): each `leaf.json` with its number of rules, and the reason when it drops a rule. It says nothing
  about an unknown key, so check your spelling.
- Messages about hand rigs are explained in [rigging.md](rigging.md), section 10.

## Limits

RE_Kenshi checks these. Stay inside them for both games.

| What | Limit |
|---|---|
| File size | 256 KB |
| Nesting | 24 levels |
| Text length | 1024 bytes |
| Items / credits / `rigs` / `regions` / `chains` | 512 / 32 / 16 / 8 / 8 |
| Sash `colliders` / `links` | 16 / 64 |
| Grids, chains, bones, weights | see [rigging.md](rigging.md) |

## Versions

`"leaf": 1` is this document. Version 1 can get new optional keys: an older LEAF ignores them and carries on. A change that gives an old
file a different meaning will get a new number, and LEAF will keep reading version 1.

By PZA. Part of LEAF's documentation, GPLv3 or later.
