# PZA's LEAF: Loose Ends Attachment Framework

| Version | Game | Status |
|---|---|---|
| **1.0.0-beta.4** | Kenshi with **RE_Kenshi** 0.3.5+ | beta for testers |

**Players:** get it from the Steam Workshop: https://steamcommunity.com/sharedfiles/filedetails/?id=3846717847
(one download for both games: this plugin for RE_Kenshi, and LEAF on Meitou for Meitou).

LEAF makes the loose ends of Kenshi move. Coats, capes, cloaks and ponchos swing and drape as cloth, backpacks sway from their
straps, tassels, rags and the tails of a hachigane or bandana flutter, and everything leans into the game's wind and sand storms.
On anyone, with nothing to set up. It changes no item stats.

LEAF runs its own lightweight solver on the game's main thread. It never touches Kenshi's PhysX scene.

## Hotkeys

| Key | What it does |
|---|---|
| **Shift+O** | Opens or closes the LEAF window |
| **F7** | Kenshi's "hide interface" hides the LEAF window too |

Shift + a letter only, clear of Direct Control's keys. Nothing fires while you type in a text box.

## What's in the window
- **Main:** Liveliness (Calm to Dramatic), Wind (Off to High), Storm wind.
- **Coats:** auto-cloth on / off (on from the first start), "by armour" (heavy armour and metal plate stay rigid while their
  cords, rags and straps still swing), three ready-made feels.
- **Packs:** backpacks swing and bounce as one piece, three feels.
- **Cape:** feels and tuning for items made for LEAF.
- Every page has a **?** help page.

## For modders
LEAF is meant to be a framework you can build on, so your custom gear moves well with it. **Start here: [docs/modders.md](docs/modders.md)**
(which route fits your item, the smallest `leaf.json`, how to check it worked, what works in which game).

- [docs/asset-rubric.md](docs/asset-rubric.md): how to build a garment LEAF's auto-cloth rigs well (scorecard, Meshy / Blender workflow,
  budgets); also as a printable [PDF](docs/LEAF-Asset-Rubric.pdf).
- [docs/modder-spec.md](docs/modder-spec.md): the full reference: the Rig Convention bone names, every `leaf.json` key, which rig
  wins, what LEAF logs, the limits.
- [examples/leaf-example-cape](examples/leaf-example-cape/README.md): a hand-rigged cape mod template, step by step in Blender.

Custom assets from other mods haven't been tested widely yet. If something looks off (clipping, stiff, floating, too floppy),
open an issue with a short clip and the mod's name. Some items rig well automatically, some need a hand-rig, and I'm glad to help.

## What's planned
- **LEAF 1.0:** this beta, polished from your reports, plus a frozen `leaf.json` v1 spec so modders have a stable target.
- **leaf_check** (right after 1.0): a modder tool that checks your mod folder, shows how LEAF will treat each item, and can
  **bake** an auto-rig into an editable hand-rig you can tweak in Blender.
- **Flags and banners:** cloth that waves on poles, backs and buildings.
- **LEAF Hair:** long hair, ponytails and beards that move, with their own rules (head collider, keeps its styled shape).
- **An API for other mods:** let other plugins and Meitou mods drive or query LEAF's cloth.
- **Optional FCS records:** set an item's cloth feel right in FCS (never required; `leaf.json` stays the main route).

## Building
See [BUILD.md](BUILD.md) (Visual Studio 2022 with the VS2010 v100 toolset, KenshiLib, RE_Kenshi).

## Languages
English, Russian, Simplified Chinese and Japanese (`dist/lang`), following the game's language. Machine-drafted; corrections
are welcome and credited.

## Licence
By PZA. Free software under the GNU GPL version 3 or later ([LICENSE](LICENSE), additional terms in
[LICENSE-ADDITIONAL-TERMS.md](LICENSE-ADDITIONAL-TERMS.md), third-party notes in [NOTICE.md](NOTICE.md)).
