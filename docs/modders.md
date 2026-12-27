# Making your mod work with LEAF

LEAF already moves loose clothing by itself, in both games, with nothing to set up. As a mod maker you can make your items move better,
keep them still, or rig them by hand. Both games read the same `leaf.json` from your mod's folder.

Checked against **LEAF 1.0.0-beta.8.2** (RE_Kenshi) and **LEAF on Meitou 0.6.25**, December 2026.

## The guides

| Guide | What's in it |
|---|---|
| **[rigging.md](rigging.md)** | rigging by hand: the two meshes, bone names, parenting, weights, weapon sashes, tails, and what to do when nothing moves |
| [modder-spec.md](modder-spec.md) | every `leaf.json` key, its limits, and which game reads it |
| [asset-rubric.md](asset-rubric.md) | how to build a garment so the automatic rig does it well, with a scorecard |
| [The example cape](../examples/leaf-example-cape/README.md) | a template for a hand-rigged cape |
| [LEAF on Meitou for mod makers](https://github.com/PZA-Mods/LEAFMeitou/blob/main/MODDERS.md) | what only Meitou has: weapon sashes, flags, and the API for code mods |

## Pick your route, least work first

| You want | Do this |
|---|---|
| A garment that moves, with no extra files | build it so LEAF reads it well: [asset-rubric.md](asset-rubric.md) |
| Heavy or medium armour that moves | `"autocloth": "force"`, and a `"feel"` |
| A long cloak that tears at the waist, or a short cape that stays still | `"autocloth": "force", "cloak": true` |
| Cloth that comes loose in the wrong place | `"autocloth": "force", "pin": "auto"` |
| An item that stays still | `"autocloth": false` (not for hats on RE_Kenshi) |
| Full control over a cape, poncho, skirt or wings | a hand rig: [rigging.md](rigging.md) |
| A sash or tassel on a weapon (Meitou) | [rigging.md](rigging.md), section 7 |
| A tail or braid on your own race (Meitou) | [rigging.md](rigging.md), section 8 |

Try the automatic rig first. A hand rig is for shapes it gets wrong: layered capes, wings, ponchos that must hang exactly one way.

## The smallest `leaf.json`

Put a file named `leaf.json` in your mod's folder, next to your `.mod`:

```json
{
  "leaf": 1,
  "mod": "My Cloak Mod",
  "items": [
    { "mesh": "my_cloak_m.mesh", "autocloth": "force", "feel": "cloth", "cloak": true },
    { "mesh": "my_cloak_f.mesh", "autocloth": "force", "feel": "cloth", "cloak": true }
  ]
}
```

- **Match items by mesh file name.** Matching by string id (`item`) works on Meitou only for now.
- **Write one line per mesh**, male and female.
- **Your file always beats LEAF's own list** ([`dist/leaf.json`](../dist/leaf.json)).

## Check that it worked

1. Close the game completely and start it again. LEAF reads `leaf.json` at the start.
2. Put the item on. If you changed something on an item you are already wearing, take it off and put it on again. On Meitou, use
   your own character at normal game speed: at first LEAF leaves other people still, and stops above 1.5x.
3. Read the log:
   - **RE_Kenshi:** `RE_Kenshi_log.txt` in Kenshi's folder, lines with `[LEAF]`.
   - **Meitou:** `log.txt` in `%LOCALAPPDATA%\Meitou\versions\<your version>`, lines with `pza.leaf`.

What the lines mean: [rigging.md](rigging.md), section 10.

## Your mod and LEAF

- List LEAF as a dependency on your Workshop page. Without LEAF your items still show, they just don't move.
- Your meshes, textures and `leaf.json` keep whatever licence you choose. LEAF's GPL covers LEAF itself.
- Never ship Kenshi's own files, such as body meshes and skeletons. Link to the game's skeleton by name.
- The format is a draft until LEAF 1.0. Changes before then are listed in the release notes.

A garment that won't rig, or a question? Open an issue here with a short clip and your mod's name.

By PZA. Part of LEAF's documentation, GPLv3 or later.
