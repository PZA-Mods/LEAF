# Building LEAF from source

Author: PZA. LEAF (Loose Ends Attachment Framework) is an RE_Kenshi plugin for Kenshi x64 (the 1.0.65-compatible
executable RE_Kenshi runs). This file is for people who want to build `LEAF.dll` themselves; players only need the
release zip.

## 0. What you need

| Thing | Why | Where |
|---|---|---|
| **Visual Studio 2022** (Community is fine), workload *Desktop development with C++* | MSBuild drives the build | microsoft.com |
| **Visual C++ 2010 x64 compilers (toolset v100)** | Kenshi and KenshiLib are built with VS2010; Kenshi's `std::string` and containers use the VS2010 layout, so LEAF **must** be built with v100 | VS2010 Professional/Ultimate, or the Windows SDK 7.1 x64 compilers. Walkthrough: https://github.com/weisspure/re_kenshi-working-solution |
| **Git for Windows with Git LFS** | KenshiLib_Examples_deps keeps its libraries in LFS | https://gitforwindows.org/ |
| **RE_Kenshi** | loads the plugin | https://github.com/BFrizzleFoShizzle/RE_Kenshi/releases |

VS2010 **RTM** is enough to build. Release builds should be made with **SP1** (a pending 1.0 item).

> **Toolset rule.** With any toolset other than v100 the project still compiles, but `ChainRig.cpp` becomes a stub
> that only logs "chain DISABLED": calling Kenshi's functions with a mismatched `std::string` layout would crash.
> `tools/make_release.py` refuses a stub DLL.

## 1. Get KenshiLib (headers, libraries and Boost)

LEAF builds against **KenshiLib_Examples_deps** (KenshiLib headers, `KenshiLib.lib`, `OgreMain_x64.lib`,
`MyGUIEngine_x64.lib` and Boost 1.60). Use git, not GitHub's "Download ZIP" (that gives 1 KB LFS placeholders).

```
cd <work folder>
git lfs install
git clone https://github.com/BFrizzleFoShizzle/KenshiLib_Examples_deps.git
git clone https://github.com/PZA-Mods/LEAF.git
```

Run `KenshiLib_Examples_deps\Setup.bat` once (administrator prompt). It unpacks `boost_1_60_0\boost.zip` (headers +
`stage\lib`, including the static **`libboost_system-vc100-mt-1_60.lib`** LEAF links) and sets `KENSHILIB_DIR`,
`KENSHILIB_DEPS_DIR`, `BOOST_INCLUDE_PATH`, `BOOST_ROOT`. Restart Visual Studio / your shell afterwards.

The project finds the dependencies through those variables, or else through a `KenshiLib_Examples_deps` folder **next
to** the LEAF folder:
```
<work folder>\
├── KenshiLib_Examples_deps\   (KenshiLib\Include, KenshiLib\Libraries, boost_1_60_0\boost, boost_1_60_0\stage\lib)
└── LEAF\                      (LEAF.sln, LEAF.vcxproj, LEAF.rc, src\ ...)
```
Quick check: `KenshiLib\Libraries\KenshiLib.lib` must be far larger than 1 KB (otherwise `git lfs pull`).
To point at other folders, pass `/p:KenshiLibDir=...\KenshiLib\ /p:KenshiBoostDir=...\boost_1_60_0\` (trailing backslash).

## 2. Build (command line, the reference way)

The project's default toolset is v143 so Visual Studio opens it without a retarget prompt; **release builds always
override it to v100**:

```
"C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" LEAF.sln ^
    /t:Rebuild /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v100
```
Output: `build\LEAF.dll` (plus `.pdb`, `.lib`, `.exp`, which are never shipped).

Check the build:
- `powershell (Get-Item build\LEAF.dll).VersionInfo | Format-List CompanyName,ProductName,ProductVersion` must show
  `PZA`, `LEAF - Loose Ends Attachment Framework` and the version in `LEAF.rc`.
- `RE_Kenshi_log.txt` after a game start: `[LEAF] v... loading` and no "chain DISABLED".

### Settings that must stay as they are
- **Release|x64 only.** KenshiLib's Debug configuration is broken.
- **WholeProgramOptimization ON** (`/GL` + `/LTCG`). Without it `KenshiLib::GetRealAddress` resolves member-function
  addresses to a local thunk and asserts "address appears to be in your own module".
- **`BOOST_ALL_NO_LIB`** with `libboost_system-vc100-mt-1_60.lib` named explicitly (v100 only): Kenshi ships no boost DLLs.
- `src\compat_shim.h` is force-included: it restores `std::tr1` names that Kenshi's VS2010-era Ogre headers use.
- `LEAF.rc` is the version resource. Bump `LEAF_VER_MAJOR/MINOR/PATCH` and `LEAF_VER_STR` together for every release.
  It is plain ASCII on purpose (the VS2010 resource compiler reads the ANSI code page).

### Optional: the MCM settings page (not in public builds)
LEAF's settings live in `LEAF.ini` and the in-game LEAF window (Shift+O). An optional ModConfigMenu page exists for
local builds only:
- copy `ModConfigMenu.h` from MCM's `sdk` folder (Steam Workshop 3813761584) into `src\` (it is in `.gitignore`: never
  commit it, its licence doesn't allow redistribution here);
- build with `/p:LEAFMcm=1`. Without the header or the property, the page is compiled out (`LEAF_WITH_MCM`).
Release builds are made **without** it (`tools/make_release.py` checks the DLL).

## 3. Tests before a build is shipped
- Fuzzers: `tests\fuzz\build_fuzz.bat [gridcloth|chainsim|meshfile|clothnet|...]` (run them after touching a solver,
  parser or ini reader); mutation check `python tests\fuzz\mutate.py`.
- Unit tests: `tests\build_test_*.bat` (auto-rig, grid cloth, leaf.json, mesh sweep, mesh writer, safety, strings,
  vertex cloth, vertex route, wind).
- LEAF Sandbox (offline, the real body, skeleton and animations from your install): `sandbox\build.bat`, then
  `sandbox\out\LEAFSandbox.exe --selftest` or `--test <ini>` (see `sandbox\README.md`).
- Vertex-layout guard (F77): `tests\layout\layout_check.exe <program file> <program> <hlsl> <meshes>`.

Some machines set `NoDefaultCurrentDirectoryInExePath`: call batch files and executables by full path or with `.\`.

## 4. Install (for testing your own build)
```
<Kenshi>\mods\LEAF\
├── LEAF.dll          (build\LEAF.dll)
├── RE_Kenshi.json    ({"Plugins": ["LEAF.dll"]})
├── LEAF.mod          (empty data mod, author PZA, so the launcher lists LEAF)
├── LEAF_fonts.xml    (assets\gui)
├── gui\              (dist\gui: the LEAF window's preview sheets)
└── lang\             (dist\lang: ru.txt, zh.txt, ja.txt; English is built in)
```
**Languages:** LEAF follows Kenshi's own language (`settings.cfg`, `language=`), or `Language=auto|en|ru|zh|ja` in
`LEAF.ini`. Russian, Chinese and Japanese show only while Kenshi itself runs in that language (Kenshi loads the fonts
with those letters only then). The files are machine-drafted; `tests\build_test_strings.bat` checks them (loader test +
every glyph and widget width against Kenshi's own fonts).

Enable **LEAF** in the launcher, above the content mods that use it. LEAF writes `LEAF.ini` with its defaults at the
first start. Kenshi must be fully restarted to load a new DLL.

To make a release zip instead: `python tools\make_release.py --dry-run`, then without `--dry-run`.

## 5. Troubleshooting

| Symptom | Fix |
|---|---|
| `C1083 cannot open include file 'Debug.h'` or `'boost/...'` | Run `Setup.bat`, restart the shell, or pass `/p:KenshiLibDir=` / `/p:KenshiBoostDir=`. |
| `LNK1107 invalid or corrupt file KenshiLib.lib` | Git LFS placeholder: `git lfs pull` in `KenshiLib_Examples_deps`. |
| `LNK1104 ... libboost_system-vc100-mt-1_60.lib` | `boost_1_60_0\stage\lib` is missing: run `Setup.bat` again. |
| `MSB8020 the build tools for v100 cannot be found` | Install the VS2010 x64 compilers (section 0). |
| Log says "chain DISABLED" | You built with another toolset: rebuild with `/p:PlatformToolset=v100`. |
| Assert "address appears to be in your own module" | WholeProgramOptimization was turned off. |
| No `[LEAF]` lines in `RE_Kenshi_log.txt` | RE_Kenshi missing, LEAF not enabled, or the DLL name doesn't match `RE_Kenshi.json`. |

## Licence
GPLv3 or later (`LICENSE`) with an attribution term (`LICENSE-ADDITIONAL-TERMS.md`); third-party notices in `NOTICE.md`.
If you distribute a build, distribute (or point to) the matching source too.
