# Making your mod work with LEAF

LEAF works for players with nothing set up: it rigs loose garments by itself at run time (auto-cloth). As a mod maker you can
make your items move better, keep them still, or rig them by hand. Both games read the same `leaf.json` from your mod folder.

| Feature | LEAF for RE_Kenshi | LEAF on Meitou |
|---|---|---|
| Auto-cloth, and `autocloth` / `feel` / `cloak` in `leaf.json` | yes | yes |
| Hand-rigged cloth (Rig Convention bones, `rig_mesh`) | yes | being ported: the automatic rig stands in for now |
| `attach` chains (beads, tassels on a body bone) | yes | not yet |

## Pick your route (least work first)

| You want | Do this | Read |
|---|---|---|
| Your garment to move well with no extra files | Build it so auto-cloth reads it well: Kenshi's body weights, a gap between cloth and legs, fringe as separate pieces, under 15,000 vertices | [asset-rubric.md](asset-rubric.md) (scorecard, Meshy / Blender workflow) |
| An item LEAF holds still (heavy or medium armour) to move | `leaf.json`: `"autocloth": "force"`, and `"feel"` (`cloth`, `light`, `medium`, `heavy`) for how it moves | [modder-spec.md](modder-spec.md), "Item rules" |
| A long cloak that tears at the waist to drape as one piece | `leaf.json`: `"cloak": true` (with `"autocloth": "force"` if it is armour) | [modder-spec.md](modder-spec.md), "Item rules" |
| An item to stay still | `leaf.json`: `"autocloth": false`, or `"use": "none"` to switch LEAF off for it | [modder-spec.md](modder-spec.md) |
| Full control: a cape or cloth you rig yourself | Bones named by the Rig Convention (`LEAF_cloth_<name>_r<row>_c<col>`, `LEAF_chain_<name>_NN`) in your mesh's skeleton | [modder-spec.md](modder-spec.md), section 1; [the example cape](../examples/leaf-example-cape/README.md) |
| Beads, tassels or a pendant on a body bone without modelling bones | `leaf.json` `"attach"`: a chain of pieces LEAF builds itself | [modder-spec.md](modder-spec.md), "Attachments" |

## The smallest leaf.json

Put a file named `leaf.json` in your mod's folder, next to your `.mod`:

```json
{
  "leaf": 1,
  "mod": "My Cloak Mod",
  "credits": [ { "name": "Your name", "role": "mesh" } ],
  "items": [
    { "mesh": "my_cloak_m.mesh", "autocloth": "force", "feel": "cloth", "cloak": true },
    { "mesh": "my_cloak_f.mesh", "autocloth": "force", "feel": "cloth", "cloak": true }
  ]
}
```

Match items by mesh file name (`mesh`, folder and case ignored) and/or the item's string id (`item`). Your own `leaf.json` always wins
over LEAF's built-in list ([`dist/leaf.json`](../dist/leaf.json)).

## Check it worked

- **RE_Kenshi:** `RE_Kenshi_log.txt` in Kenshi's folder. LEAF's lines start with `[LEAF]`: it logs every `leaf.json` it reads, each
  warning (an unknown key, a bad value) with its line, and for each worn item which rig it chose and why.
- **Meitou:** `log.txt` in your Meitou folder; LEAF's lines start with `pza.leaf`.
- What each log line means: [modder-spec.md](modder-spec.md), "What LEAF logs".

## Your mod and LEAF

- List LEAF as a dependency on your Workshop page. Without LEAF your items still show; they just hang as rigged.
- Your mesh, textures and `leaf.json` stay yours under whatever licence you choose. LEAF's GPL covers LEAF itself.
- Never ship Kenshi's own files (body meshes, skeletons): link to the game's skeleton by name.
- The spec is a draft until LEAF 1.0, when `leaf.json` version 1 is frozen. Anything that changes before then is listed in the
  release notes.

Questions, a garment that won't rig, or a test run through our auto-cloth sweep: open an issue on this repository with a short clip
and your mod's name. Some items rig well automatically, some need a hand-rig, and we're glad to help with either.
