# NOTICE

**LEAF – Loose Ends Attachment Framework**
Copyright (C) 2026 PZA

LEAF is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version (see `LICENSE`), with an attribution term under section 7(b) (see `LICENSE-ADDITIONAL-TERMS.md`;
draft until the 1.0 release).

Exception: the modder template in `examples/leaf-example-cape/` (`README.md`, `leaf.json`) is released under
CC0 1.0, so modders can copy it into their own mods freely.

LEAF is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public
License for more details.

## Built on (linked or compiled in)
- **KenshiLib** and **RE_Kenshi** (BFrizzleFoShizzle and contributors): GPLv3 or later.
  LEAF links against KenshiLib, so it is GPLv3 or later as well. KenshiLib's binaries are not in this repository;
  builders get them from KenshiLib_Examples_deps (see `BUILD.md`).
- **Boost 1.60** (`libboost_system`, linked statically; headers via KenshiLib_Examples_deps): Boost Software
  License 1.0, https://www.boost.org/LICENSE_1_0.txt.
- **OGRE** headers and import library (as shipped with KenshiLib, matching Kenshi's own OgreMain): MIT licence,
  Copyright (c) Torus Knot Software Ltd.
- **MyGUI** headers and import library (as shipped with KenshiLib, matching Kenshi's own MyGUIEngine): MIT licence,
  Copyright (C) the MyGUI team.
- **ModConfigMenu (MCM)** (Steam Workshop 3813761584): LEAF can expose a settings page through MCM's SDK header
  `ModConfigMenu.h`. That header is **not included** in this repository, and release builds are made without it
  (the page is off by default); builders who want it copy it from MCM's `sdk` folder (see `BUILD.md`).

## Used to make assets or tools, not shipped in LEAF.dll
- **Kenshi_IO_Continued** (Kindrad, GPL-3.0; with the OGRE command-line tools OgreXMLConverter 1.10): the Blender
  add-on used to export LEAF's own test meshes. Not included.
- The file formats LEAF reads and writes (`src/MeshFile.h`, `SkeletonFile.h`, `MeshWriter.h`, `SkeletonWriter.h`)
  follow OGRE's documented binary `.mesh` / `.skeleton` layouts; the code is LEAF's own.

## Translations
- `dist/lang/ru.txt`, `zh.txt`, `ja.txt` (Russian, Simplified Chinese, Japanese): machine-drafted for PZA, not yet
  checked by native speakers. Corrections are welcome; translators will be credited here. The text is drawn with
  Kenshi's own fonts for each language (none are included).

## Referenced, not included
- The Scythe Physics Editor `.phs` loader (PAL mirror, BSD-style licence) was read to document
  the file format. None of its code is included.
- The NVIDIA PhysX 2.8.4 SDK headers were read for reference only. They are not included or
  redistributed.

## Mods LEAF was tested with
LEAF reads worn garments' meshes on the player's machine at run time (auto-cloth). No other mod's files are
copied into LEAF or this repository. Garments from other authors seen in LEAF's test renders (for example the
Barbarian's cloak and sack, Steam Workshop 3778343242) remain their authors' work.

Kenshi is © Lo-Fi Games. LEAF is an unofficial fan-made plugin, not affiliated with or endorsed by Lo-Fi Games.
