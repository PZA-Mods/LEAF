// LeafWindow.cpp - LEAF's own settings window (MyGUI), with the animated Beep preview. Author: PZA. Licence: GPLv3 or later.
//
// Opened and closed with Shift+O by default (HotkeyModifier + HotkeyReload; it re-reads LEAF.ini when it opens). Every change is written to
// LEAF.ini first and then reloaded through LoadSettings, the same live path the hotkeys use, so the ini
// stays the one source of truth.
//
// Safety (adversarial review, 2026-10-30):
// - Only MyGUI calls the KenshiMinimap plugin already makes on this Kenshi build: Gui::createWidgetT,
//   Widget::createWidgetT, ImageBox::setImageTexture/setImageCoord, static click delegates, UString from
//   const char*, Gui::getInstancePtr. Plus Widget::setVisible, Window/TextBox::setCaption,
//   Button::setStateSelected and Gui::findWidgetT, all called NON-virtually (qualified), so a vtable
//   layout difference in KenshiLib's headers can't send a call to the wrong function (lesson of F32).
// - LEAF and Kenshi's MyGUIEngine both use MSVCR100.dll, so delegates allocated here are freed safely there.
// - Every MyGUI call runs under SEH. A fault logs, disables the window for the session, and
//   the hotkey falls back to a plain LEAF.ini reload.
// - Before each use the window is looked up by name; if Kenshi destroyed it, it is rebuilt.
#include <Windows.h>
#include <stdio.h>
#include <math.h>
#include <string>
#include <Debug.h>
#include "Settings.h"
#include "Strings.h"
#include "LeafWindow.h"
#include "ChainRig.h"   // Cloth_MovingNow (the Coats / Packs pages)
#include "PzaHelp.h"   // the "?" help page (user 2026-11-04)

#if defined(_MSC_VER) && (_MSC_VER == 1600)
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_ImageBox.h>
#include <mygui/MyGUI_InputManager.h>
#include <mygui/MyGUI_EditBox.h>
#include <mygui/MyGUI_ResourceManager.h>
#include <kenshi/Globals.h>
#include <kenshi/gui/ForgottenGUI.h>

namespace leaf
{
    namespace
    {
        const int FRAMES = 24, LEVELS = 5;                       // sprite sheet: 24 frames at 20 fps (penusbmic timing) x 5 Liveliness rows
        // Kenshi draws its GUI at fixed pixel sizes, so at 4K everything is half size. The window scales its layout with the
        // screen height (1080p = 1), and at 4K-class heights uses a 4x sheet (DXT1 DDS, ~21 MB) so Beep stays pixel-sharp:
        // MyGUI filters textures, so stretching the 2x sheet would blur it.
        const char* const SHEET_2X = "leaf_beep_sheet.png";       // 220 x 392 per frame; mods\LEAF\gui\, found by bare name
        const char* const SHEET_4X = "leaf_beep_sheet_4x.dds";    // 440 x 784 per frame
        int s_fw = 220, s_fh = 392;
        const char* s_sheet = SHEET_2X;
        float s_scale = 1.0f;
        const char* const WIN_NAME = "LEAF_SettingsWindow";

        MyGUI::Window*   s_win = NULL;
        MyGUI::ImageBox* s_img = NULL;
        MyGUI::TextBox*  s_liveText = NULL;
        MyGUI::TextBox*  s_windText = NULL;
        MyGUI::Button*   s_live[5] = { 0 };
        MyGUI::Button*   s_wind[4] = { 0 };
        MyGUI::Button*   s_beads = NULL;
        MyGUI::Button*   s_storm = NULL;   // Storm wind on / off (StormBoost, 2026-11-08)
        MyGUI::Button*   s_copies = NULL;
        MyGUI::Button*   s_method = NULL;
        MyGUI::Button*   s_reload = NULL;
        MyGUI::Button*   s_close = NULL;
        pzahelp::Panel   s_help;            // the help page (PzaHelp.h)
        MyGUI::Button*   s_helpBtn = NULL;
        MyGUI::Button*   s_minBtn = NULL;   // UI pass round 2 (user 2026-11-01: "our menus still don't minimize")
        MyGUI::Button*   s_mini = NULL;     // the tiny form: one small "LEAF" button, root level, no frame
        // ---- Cape tab (user 2026-11-02: "bring back the customizability the MCM menu gave us ... sliders ... using our learned
        // design approach"). Progressive disclosure: two tabs, Main as before, Cape = named feels + one slider per value.
        // Sliders are built from the proven calls only (no MyGUI ScrollBar/Slider: not in the KenshiMinimap-proven set): a
        // Kenshi_Button1 track, a selected-state child as the fill (setSize), click/drag polled like the tiny button, mouse
        // wheel = fine steps, a reset button per row. Values go to LEAF.ini on release and reload live (LoadSettings).
        MyGUI::Button*   s_tabMain = NULL;
        MyGUI::Button*   s_tabCape = NULL;
        int              s_page = 0;        // 0 Main, 1 Cape (LEAF.ini WindowPage)
        const int NMAIN = 18;
        MyGUI::Widget*   s_mainW[NMAIN] = { 0 };
        int              s_nMain = 0;
        // labels and tips: StringList.h (translated, lang\<code>.txt)
        // page: 1 Cape, 2 Coats (auto-cloth, 2026-11-14), 3 Packs (pack sway, 2026-11-14)
        struct CapeSlider { const char* key; StrId label; float lo, hi, def; const char* fmt; StrId tip; int page; };
        // ranges: inside Settings.cpp's clamps; defaults = the shipped LEAF.ini values (cape A; Coats = the user's sandbox
        // Dustcoat, AutoClothTuning.h; Packs = PackSway.h's Standard)
        const CapeSlider kSliders[] = {
            { "CapeBend",    S_SL_BEND,      0.0f, 1.0f,  0.06f, "%.2f", S_SL_BEND_TIP, 1 },
            { "CapeInertia", S_SL_INERTIA,   0.0f, 1.0f,  0.45f, "%.2f", S_SL_INERTIA_TIP, 1 },
            { "CapeShear",   S_SL_SHEAR,    -1.0f, 1.0f,  0.10f, "%.2f", S_SL_SHEAR_TIP, 1 },
            { "CapeDamp",    S_SL_DAMP,      0.0f, 0.3f,  0.10f, "%.2f", S_SL_DAMP_TIP, 1 },
            { "CapeGravity", S_SL_GRAVITY,   0.2f, 2.0f,  0.85f, "%.2f", S_SL_GRAVITY_TIP, 1 },
            { "CapeDrag",    S_SL_DRAG,      0.0f, 0.15f, 0.03f, "%.3f", S_SL_DRAG_TIP, 1 },
            { "CapeWind",    S_SL_WIND,      0.0f, 6.0f,  2.50f, "%.1f", S_SL_WIND_TIP, 1 },
            { "CapeBack",    S_SL_BACK,      0.0f, 4.0f,  1.60f, "%.2f", S_SL_BACK_TIP, 1 },
            { "AutoRigWeight",  S_SL_AR_WEIGHT,  0.3f, 2.0f,  0.90f, "%.2f", S_SL_AR_WEIGHT_TIP, 2 },
            { "AutoRigDrag",    S_SL_AR_DRAG,    0.0f, 0.3f,  0.09f, "%.3f", S_SL_AR_DRAG_TIP, 2 },
            { "AutoRigStretch", S_SL_AR_STRETCH, 1.0f, 1.5f,  1.15f, "%.2f", S_SL_AR_STRETCH_TIP, 2 },
            { "AutoRigHold",    S_SL_AR_HOLD,    0.0f, 0.2f,  0.01f, "%.3f", S_SL_AR_HOLD_TIP, 2 },
            { "AutoRigWind",    S_SL_AR_WIND,    0.0f, 4.0f,  1.00f, "%.1f", S_SL_AR_WIND_TIP, 2 },
            { "AutoRigCell",    S_SL_AR_CELL,    1.0f, 4.0f,  2.00f, "%.1f", S_SL_AR_CELL_TIP, 2 },
            { "PackSwayPct",    S_SL_PK_PCT,     0.0f, 300.0f, 100.0f, "%.0f", S_SL_PK_PCT_TIP, 3 },
            { "PackSwayHz",     S_SL_PK_HZ,      0.5f, 6.0f,  2.20f, "%.1f", S_SL_PK_HZ_TIP, 3 },
            { "PackSwayDamp",   S_SL_PK_DAMP,    0.05f, 1.5f, 0.35f, "%.2f", S_SL_PK_DAMP_TIP, 3 },
            { "PackSwayMaxDeg", S_SL_PK_DEG,     0.0f, 30.0f, 12.0f, "%.0f", S_SL_PK_DEG_TIP, 3 },
            { "PackSwayBob",    S_SL_PK_BOB,     0.0f, 1.0f,  0.25f, "%.2f", S_SL_PK_BOB_TIP, 3 } };
        const int NSL = sizeof(kSliders) / sizeof(kSliders[0]);
        enum { NSLMAX = 24 };
        MyGUI::TextBox*  s_slText[NSLMAX] = { 0 };
        MyGUI::Button*   s_slTrack[NSLMAX] = { 0 };
        MyGUI::Button*   s_slFill[NSLMAX] = { 0 };
        MyGUI::Button*   s_slReset[NSLMAX] = { 0 };
        float            s_slVal[NSLMAX] = { 0 };
        // ---- Coats (page 2) and Packs (page 3): a state line, On / Off, three named feels, the sliders, "Moving now"
        struct NamedFeel { const char* logName; StrId name; StrId tip; const char* keys[5]; float vals[5]; };
        const NamedFeel kCoatFeels[3] = {
            { "Dustcoat",    S_CFEEL_DUST,  S_TIP_CFEEL_DUST,  { "AutoRigWeight", "AutoRigDrag", "AutoRigStretch", "AutoRigHold", 0 }, { 0.90f, 0.09f, 1.15f, 0.01f, 0 } },
            { "Heavy wool",  S_CFEEL_WOOL,  S_TIP_CFEEL_WOOL,  { "AutoRigWeight", "AutoRigDrag", "AutoRigStretch", "AutoRigHold", 0 }, { 1.10f, 0.07f, 1.08f, 0.03f, 0 } },
            { "Light linen", S_CFEEL_LINEN, S_TIP_CFEEL_LINEN, { "AutoRigWeight", "AutoRigDrag", "AutoRigStretch", "AutoRigHold", 0 }, { 0.80f, 0.13f, 1.18f, 0.00f, 0 } } };
        const NamedFeel kPackFeels[3] = {
            { "Light satchel", S_PFEEL_LIGHT, S_TIP_PFEEL_LIGHT, { "PackSwayHz", "PackSwayDamp", "PackSwayPct", "PackSwayMaxDeg", "PackSwayBob" }, { 2.8f, 0.30f, 110.0f, 14.0f, 0.20f } },
            { "Standard",      S_PFEEL_STD,   S_TIP_PFEEL_STD,   { "PackSwayHz", "PackSwayDamp", "PackSwayPct", "PackSwayMaxDeg", "PackSwayBob" }, { 2.2f, 0.35f, 100.0f, 12.0f, 0.25f } },
            { "Heavy load",    S_PFEEL_HEAVY, S_TIP_PFEEL_HEAVY, { "PackSwayHz", "PackSwayDamp", "PackSwayPct", "PackSwayMaxDeg", "PackSwayBob" }, { 1.5f, 0.50f, 90.0f, 9.0f, 0.30f } } };
        // chest spring presets (Packs tab, 2026-11-15): direct buttons, never a cycling one (PZA window rule)
        // 2026-11-16 (W4's sweep + sandbox tests\chest_resonance.ini): the old presets sat on a running body's bob rhythm with
        // little damping, resonated and spent ~half the time pressed into their soft limit ("rigid", "weird motion"). Every
        // preset is now damped >= 0.28; no limit is hit at a 10 m/s run.
        // 2026-11-16 evening ("Loose+", user: loose "a little too calm at a run"; W4's leafcore sweep): loose damping
        // 0.28 -> 0.23 and maxUp 0.60 -> 0.70: run bounce +19 %, peak 60-66 % of the limit at bob 2.3-3.0 Hz, 0 % of steps
        // at the limit; walk +9 %. Fallback if the walk should stay calmer: damping 0.24 (+16 % run, +7 % walk).
        struct ChestFeel { const char* logName; StrId name; StrId tip; float hz, damp, up, side; };
        const ChestFeel kChestFeels[3] = {
            { "Chest firm",   S_CHEST_FIRM,   S_TIP_CHEST_FIRM,   4.5f, 0.40f, 0.35f, 0.20f },
            { "Chest soft",   S_CHEST_SOFT,   S_TIP_CHEST_SOFT,   3.4f, 0.32f, 0.50f, 0.25f },
            { "Chest bouncy", S_CHEST_BOUNCY, S_TIP_CHEST_BOUNCY, 2.4f, 0.23f, 0.70f, 0.30f } };
        MyGUI::Button*   s_chest[3] = { 0 };
        MyGUI::Button*   s_chestArmour = NULL;   // "Chest: by armour" (ChestByArmour, lit = on; PARA 2026-12-10)
        MyGUI::Button*   s_chestOff = NULL;      // "Chest: off" (PARA 2026-12-10: no way to turn it off in the window); lit while ChestSpring=0
        MyGUI::Button*   s_tabCoats = NULL;
        MyGUI::Button*   s_tabPacks = NULL;
        MyGUI::TextBox*  s_pgText[4] = { 0 };     // [2] Coats, [3] Packs
        MyGUI::Button*   s_pgOn[4] = { 0 };
        MyGUI::Button*   s_pgOff[4] = { 0 };
        MyGUI::Button*   s_pgFeel[4][3] = { { 0 } };
        MyGUI::TextBox*  s_mvTitle[4] = { 0 };
        MyGUI::TextBox*  s_mvText[4] = { 0 };
        MyGUI::Button*   s_armour = NULL;         // Coats: AutoClothClass on / off
        MyGUI::Button*   s_swing = NULL;          // Coats: AutoRigHoldMode free (1) / firm (0)
        MyGUI::Button*   s_overPacks = NULL;      // Coats: ClothOverPacks on / off (lit = on, 2026-11-17)
        MyGUI::Button*   s_overWeapons = NULL;    // Coats: ClothOverWeapons on / off
        unsigned long long s_mvNext = 0;
        int              s_slTrackW = 0, s_slTrackH = 0;
        // the named feels (sandbox cape sweep 2026-11-02; user clips: A = the "rubber mat", sticks on a weapon collider (F85))
        struct CapeFeel { const char* logName; StrId name; float shear, damp, bend, inertia; StrId tip; };   // logName: English, for the log
        const CapeFeel kFeels[4] = {
            { "H Normal",       S_FEEL_H, 0.10f, 0.10f, 0.06f, 0.45f, S_FEEL_H_TIP },
            { "E Soft drape",   S_FEEL_E, 0.10f, 0.12f, 0.10f, 0.45f, S_FEEL_E_TIP },
            { "F Lively",       S_FEEL_F, 0.10f, 0.05f, 0.04f, 0.45f, S_FEEL_F_TIP },
            { "G Light",        S_FEEL_G, 0.05f, 0.10f, 0.04f, 0.30f, S_FEEL_G_TIP } };
        MyGUI::Button*   s_feel[4] = { 0 };
        MyGUI::Button*   s_weapons = NULL;
        MyGUI::Button*   s_pack = NULL;      // CapePack (2026-11-10)
        MyGUI::TextBox*  s_capeText = NULL;
        // your own cape presets (user, 2026-11-02 night: "SAVE your custom settings to different presets of your own"):
        // three slots in LEAF.ini sections [CapePreset1..3] (all 8 slider keys + Name=, rename by hand). Save arms, a slot
        // click then stores; a slot click otherwise loads. A slot is lit when the current cape matches it.
        enum { NPRE = 3 };
        MyGUI::Button*   s_preSave = NULL;
        MyGUI::Button*   s_pre[NPRE] = { 0 };
        bool             s_preArmed = false;
        int              s_drag = -1;       // slider being dragged
        int              s_dragAbsX = 0;    // the track's left edge on screen (verified at press), or -1: relative drag
        int              s_dragPressX = 0; float s_dragV0 = 0;
        int              s_slWheel[NSLMAX] = { 0 };
        int              s_absOk = -1;      // -1 unknown, 1 getAbsoluteLeft looked right, 0 it didn't (relative drag only)
        MyGUI::Widget*   s_clicked = NULL;
        // tiny form state (LEAF.ini: Minimized, TinyX, TinyY, TinyAlpha), same rules as PZA Slow Motion's tiny button
        bool  s_minimized = false;
        int   s_tinyX = 0, s_tinyY = 0, s_grabDX = 0, s_grabDY = 0, s_pressX = 0, s_pressY = 0, s_alphaSteps = 0;
        bool  s_dragArmed = false, s_dragMoved = false, s_iniRead = false;
        float s_tinyAlpha = 1.0f;
        unsigned long long s_dragEndT = 0, s_lastBuildTry = 0;
        const float TINY_ALPHA_MIN = 0.35f;
        // hover tooltips: polled each frame (InputManager::getMouseFocusWidget + getParent, both exported), shown on
        // Kenshi's ToolTip layer after a short delay; no new delegate types needed
        MyGUI::Widget*   s_tip = NULL;
        MyGUI::TextBox*  s_tipText = NULL;
        MyGUI::Widget*   s_hover = NULL;
        unsigned long long s_hoverSince = 0;
        bool             s_tipShown = false;
        long             s_screenW = 1920, s_screenH = 1080;
        bool s_broken = false, s_open = false, s_haveSheet = false;
        // UI pass (PZA UI rules, 2026-11-01): F7 hide, keyboard hand-back, remembered position (WindowX / WindowY in LEAF.ini)
        bool s_kenshiUi = true;          // Kenshi's interface shown (F7 flips it)
        // F91 (2026-11-03): ForgottenGUI::visible read 'hidden' for minutes while Kenshi's interface was on screen, so every
        // hotkey opened an invisible window. A window the user just asked for is shown whatever the flag says; F7 hides it
        // again only when the flag CHANGES while it is open (s_uiForce is cleared on every change).
        bool s_uiForce = false;
        inline bool UiOn() { return s_kenshiUi || s_uiForce; }
        int  s_posOk = -1;               // -1 unknown, 1 the inline position read matched a known value, 0 it didn't (no saving)
        int  s_winX = 0, s_winY = 0;     // where we put the window
        int  s_lastCell = -1;
        unsigned long long s_lastCheck = 0;

        void Log(const char* m)
        {
            char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "[LEAF] window: %s", m);
            DebugLog(b);
        }

        bool Guard(void (*fn)(), const char* what)
        {
            __try { fn(); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                s_broken = true;
                char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "FAULT in %s - window disabled for this session (its hotkey reloads LEAF.ini instead)", what);
                Log(b);
                return false;
            }
        }

        void SetCaption(MyGUI::TextBox* w, const char* text)
        {
            if (w) w->MyGUI::TextBox::setCaption(MyGUI::UString(text));
        }

        void OnClickInner();
        void SavePosInner();
        void OnClick(MyGUI::Widget* sender)
        {
            s_clicked = sender;
            Guard(&OnClickInner, "click");
        }

        float IniFloat(const char* key, float def)
        {
            char v[32] = { 0 }, d[32]; _snprintf_s(d, sizeof(d), _TRUNCATE, "%g", def);
            GetPrivateProfileStringA("LEAF", key, d, v, sizeof(v), IniPath());
            return (float)atof(v);
        }
        void IniWriteFloat(const char* key, float v, const char* fmt)
        {
            char b[32]; _snprintf_s(b, sizeof(b), _TRUNCATE, fmt, v);
            WritePrivateProfileStringA("LEAF", key, b, IniPath());
        }
        void ReadTinyIni()
        {
            if (s_iniRead) return;
            s_iniRead = true;
            s_minimized = IniFloat("Minimized", 0) != 0;
            s_tinyAlpha = IniFloat("TinyAlpha", 1.0f);
            if (!(s_tinyAlpha >= TINY_ALPHA_MIN)) s_tinyAlpha = TINY_ALPHA_MIN; if (s_tinyAlpha > 1.0f) s_tinyAlpha = 1.0f;
        }
        // press on the tiny button arms a drag; the frame polls the mouse while the left button is held (OnMiniDrag)
        void OnMiniPressed(MyGUI::Widget*, int left, int top, MyGUI::MouseButton id)
        {
            if (id != MyGUI::MouseButton::Left) return;
            s_dragArmed = true; s_dragMoved = false;
            s_pressX = left; s_pressY = top; s_grabDX = left - s_tinyX; s_grabDY = top - s_tinyY;
        }
        void OnMiniWheel(MyGUI::Widget*, int rel) { s_alphaSteps += rel > 0 ? 1 : (rel < 0 ? -1 : 0); }

        // Title bar (UI rules 11, user 2026-11-01): a DOUBLE click on the window title minimizes. Our own timing over the plain
        // click event of the exported Window::getCaptionWidget (two clicks within 400 ms, the mouse moved less than 6 px:
        // a drag of the window never counts).
        unsigned long long s_titleT = 0; int s_titleX = -10000, s_titleY = -10000;
        bool TitleDoubleClick()
        {
            const MyGUI::IntPoint& m = MyGUI::InputManager::getInstance().getMousePosition();
            const unsigned long long now = GetTickCount64();
            const bool dbl = now - s_titleT < 400 && abs(m.left - s_titleX) < 6 && abs(m.top - s_titleY) < 6;
            s_titleT = dbl ? 0 : now; s_titleX = m.left; s_titleY = m.top;
            return dbl;
        }
        void OnTitleClickInner() { if (TitleDoubleClick() && s_minBtn) { s_clicked = s_minBtn; OnClickInner(); } }
        void OnTitleClick(MyGUI::Widget*) { Guard(&OnTitleClickInner, "title click"); }

        // Hidden: double-click Beep in the preview and he says something for 1.5 s (user, 2026-11-02). Same double-click timing
        // as the title; the bubble is a child of the window (drawn over the preview) and never takes the mouse.
        MyGUI::Widget*  s_bubble = NULL;
        MyGUI::TextBox* s_bubbleText = NULL;
        unsigned long long s_bubbleUntil = 0, s_beepT = 0; int s_beepX = -10000, s_beepY = -10000, s_beepN = 0;
        void OnBeepClickInner()
        {
            const MyGUI::IntPoint& m = MyGUI::InputManager::getInstance().getMousePosition();
            const unsigned long long now = GetTickCount64();
            const bool dbl = now - s_beepT < 400 && abs(m.left - s_beepX) < 6 && abs(m.top - s_beepY) < 6;
            s_beepT = dbl ? 0 : now; s_beepX = m.left; s_beepY = m.top;
            if (!dbl || !s_bubble) return;
            static const StrId lines[6] = { S_BEEP_1, S_BEEP_2, S_BEEP_3, S_BEEP_4, S_BEEP_5, S_BEEP_6 };
            SetCaption(s_bubbleText, T(lines[s_beepN < 3 ? 0 : (s_beepN * 7) % 6]));   // the first few are always "Beep!"
            ++s_beepN;
            s_bubble->MyGUI::Widget::setVisible(true);
            s_bubbleUntil = now + 1500;
            if (s_beepN <= 5) { char b[80]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Beep says hello (double-click %d)", s_beepN); Log(b); }
        }
        void OnBeepClick(MyGUI::Widget*) { Guard(&OnBeepClickInner, "beep click"); }

        // The window's font (user, 2026-11-02 night: "the font used for loading screens"): Kenshi's own rubber-stamp face
        // (MailartRubberstamp, the loading screen's "LOADING"), defined at window sizes in LEAF_fonts.xml next to the DLL
        // (exported ResourceManager::load; the .ttf is Kenshi's, found by name). Tooltips keep Kenshi's normal font.
        // LEAF.ini WindowFont=standard (default since 2026-11-03: the user went back to Kenshi's font) | stamp.
        // If the file or font is missing, the window keeps Kenshi's font.
        bool s_stamp = false;
        void LoadFontsInner()
        {
            char v[32] = { 0 };
            GetPrivateProfileStringA("LEAF", "WindowFont", "standard", v, sizeof(v), IniPath());
            if (_stricmp(v, "stamp") != 0) { Log("window font: Kenshi's standard (WindowFont)"); return; }
            // the stamp face carries ASCII only: Russian / Chinese / Japanese keep Kenshi's font (which that language's
            // locale\<lang>\gui\fonts\kenshi_fonts.xml loads with those letters)
            if (!Strings_Latin()) { Log("window font: stamp skipped - it has no letters for this language, Kenshi's font kept"); return; }
            MyGUI::ResourceManager& rm = MyGUI::ResourceManager::getInstance();
            if (!rm.isExist("LEAF_Stamp")) rm.load("LEAF_fonts.xml");
            s_stamp = rm.isExist("LEAF_Stamp") && rm.isExist("LEAF_Stamp_Title");
            Log(s_stamp ? "window font: stamp (LEAF_fonts.xml loaded)" : "window font: LEAF_fonts.xml NOT found or not loaded - Kenshi's font kept");
        }
        bool TryFonts()   // its own guard: a font fault must not switch the whole window off (Guard does)
        {
            __try { LoadFontsInner(); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        void Stamp(MyGUI::TextBox* t, bool title)
        {
            if (s_stamp && t) t->MyGUI::TextBox::setFontName(title ? "LEAF_Stamp_Title" : "LEAF_Stamp");
        }

        void PreSection(int k, char* out, int n) { _snprintf_s(out, n, _TRUNCATE, "CapePreset%d", k + 1); }
        bool PreSaved(int k)
        {
            char sec[24], v[32]; PreSection(k, sec, sizeof(sec));
            GetPrivateProfileStringA(sec, "CapeBend", "", v, sizeof(v), IniPath());
            return v[0] != 0;
        }
        void PreName(int k, char* out, int n)
        {
            char sec[24], v[40]; PreSection(k, sec, sizeof(sec));
            GetPrivateProfileStringA(sec, "Name", "", v, sizeof(v), IniPath());
            if (v[0]) _snprintf_s(out, n, _TRUNCATE, "%s", v);
            else { char num[8]; _snprintf_s(num, sizeof(num), _TRUNCATE, "%d", k + 1); TF(out, n, PreSaved(k) ? S_PRESET_SLOT : S_PRESET_EMPTY, num); }
        }

        MyGUI::Button* Btn(int x, int y, int w, int h, const char* text)
        {
            MyGUI::Button* b = s_win->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(x, y, w, h), MyGUI::Align::Default);
            SetCaption(b, text);
            Stamp(b, false);
            b->eventMouseButtonClick += MyGUI::newDelegate(&OnClick);
            return b;
        }
        MyGUI::TextBox* Text(int x, int y, int w, int h)
        {
            MyGUI::TextBox* t = s_win->createWidget<MyGUI::TextBox>("Kenshi_TextboxStandardText", MyGUI::IntCoord(x, y, w, h), MyGUI::Align::Default);
            Stamp(t, false);
            return t;
        }

        void OnSliderPressed(MyGUI::Widget*, int left, int top, MyGUI::MouseButton id);
        void OnSliderWheel(MyGUI::Widget*, int rel);
        float SliderNorm(int i, float v) { const CapeSlider& c = kSliders[i]; float t = (v - c.lo) / (c.hi - c.lo); return t < 0 ? 0 : (t > 1 ? 1 : t); }
        float SliderValue(int i, float t)
        {   // round to the slider's display precision so the ini holds clean numbers
            const CapeSlider& c = kSliders[i]; if (t < 0) t = 0; if (t > 1) t = 1;
            float v = c.lo + (c.hi - c.lo) * t;
            const float q = (c.hi - c.lo) <= 0.3f ? 0.005f : ((c.hi - c.lo) >= 5.0f ? 0.1f : 0.01f);
            return floorf(v / q + 0.5f) * q;
        }
        float CurrentValue(int i)
        {
            const Settings& g = g_settings; const char* k = kSliders[i].key;
            if (!strcmp(k, "CapeBend")) return g.capeBend;       if (!strcmp(k, "CapeInertia")) return g.capeInertia;
            if (!strcmp(k, "CapeShear")) return g.capeShear;     if (!strcmp(k, "CapeDamp")) return g.capeDamp;
            if (!strcmp(k, "CapeGravity")) return g.capeGravity; if (!strcmp(k, "CapeDrag")) return g.capeDrag;
            if (!strcmp(k, "CapeWind")) return g.capeWind;       if (!strcmp(k, "CapeBack")) return g.capeBack;
            if (!strcmp(k, "AutoRigWeight")) return g.autoRigWeight; if (!strcmp(k, "AutoRigDrag")) return g.autoRigDrag;
            if (!strcmp(k, "AutoRigStretch")) return g.autoRigStretch; if (!strcmp(k, "AutoRigHold")) return g.autoRigHold;
            if (!strcmp(k, "AutoRigWind")) return g.autoRigWind;   if (!strcmp(k, "AutoRigCell")) return g.autoRigCell;
            if (!strcmp(k, "PackSwayPct")) return g.packSwayPct;   if (!strcmp(k, "PackSwayHz")) return g.packSwayHz;
            if (!strcmp(k, "PackSwayDamp")) return g.packSwayDamp; if (!strcmp(k, "PackSwayMaxDeg")) return g.packSwayMaxDeg;
            if (!strcmp(k, "PackSwayBob")) return g.packSwayBob;
            return kSliders[i].def;
        }
        void ShowSlider(int i, float v)   // caption + fill, no ini write
        {
            s_slVal[i] = v;
            char b[256];   // bytes, not letters: a Russian label is ~2 bytes a letter, CJK 3 (_TRUNCATE could split one; 256 never does)
            if (!strcmp(kSliders[i].key, "CapeShear") && v < 0.0f) _snprintf_s(b, sizeof(b), _TRUNCATE, "%s  %s", T(kSliders[i].label), T(S_SL_OLD));
            else { char f[16]; _snprintf_s(f, sizeof(f), _TRUNCATE, kSliders[i].fmt, v); _snprintf_s(b, sizeof(b), _TRUNCATE, "%s  %s", T(kSliders[i].label), f); }
            SetCaption(s_slText[i], b);
            const int fw = (int)(SliderNorm(i, v) * s_slTrackW + 0.5f);
            s_slFill[i]->MyGUI::Widget::setVisible(fw >= 2);
            if (fw >= 2) s_slFill[i]->setSize(fw, s_slTrackH);
        }
        void CommitSlider(int i, float v, const char* how)
        {
            ShowSlider(i, v);
            IniWriteFloat(kSliders[i].key, v, kSliders[i].fmt);
            if (kSliders[i].page == 1) WritePrivateProfileStringA("LEAF", "Liveliness", "3", IniPath());   // cape values are the Normal baseline (Liveliness scales around it)
            LoadSettings();
            static int n = 0;
            if (++n <= 60) { char b[200]; char f[16]; _snprintf_s(f, sizeof(f), _TRUNCATE, kSliders[i].fmt, v);
                             _snprintf_s(b, sizeof(b), _TRUNCATE, "cape slider %s = %s (%s, generation %u)", kSliders[i].key, f, how, g_settings.generation); Log(b); }
        }

        // the game window's client height (Kenshi's own top-level window in this process)
        BOOL CALLBACK FindGameWindow(HWND w, LPARAM lp)
        {
            DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
            if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
            RECT rc; if (GetClientRect(w, &rc) && rc.bottom > *(LONG*)lp) { *(LONG*)lp = rc.bottom; s_screenW = rc.right; s_screenH = rc.bottom; }
            return TRUE;
        }
        float UiScale()
        {
            LONG h = 0; EnumWindows(&FindGameWindow, (LPARAM)&h);
            float s = h > 0 ? (float)h / 1080.0f : 1.0f;
            s = floorf(s * 4.0f + 0.5f) / 4.0f;                // quarter steps: 1440p -> 1.25, 4K -> 2
            if (s < 1.0f) s = 1.0f;
            if (s > 3.0f) s = 3.0f;
            char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "game window height %ld -> layout scale %.2f", (long)h, s);
            Log(b);
            return s;
        }
        int P(float v) { return (int)(v * s_scale + 0.5f); }

        bool SheetOnDisk(const char* sheet)
        {
            HMODULE self = NULL;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&SheetOnDisk, &self);
            char p[MAX_PATH] = { 0 };
            GetModuleFileNameA(self, p, MAX_PATH);
            char* s = strrchr(p, '\\'); if (s) s[1] = 0;
            strcat_s(p, sizeof(p), "gui\\"); strcat_s(p, sizeof(p), sheet);
            const bool ok = GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
            char b[400]; _snprintf_s(b, sizeof(b), _TRUNCATE, "preview sheet %s: %s", ok ? "found" : "MISSING (the preview stays blank)", p);
            Log(b);
            return ok;
        }

        void Build()
        {
            MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
            if (!gui) { Log("MyGUI not ready yet"); return; }
            s_stamp = false;
            if (!TryFonts()) { s_stamp = false; Log("window font: FAULTED while loading - Kenshi's font kept"); }
            s_scale = UiScale();
            s_sheet = SHEET_2X; s_fw = 220; s_fh = 392;
            if (s_scale >= 1.75f && SheetOnDisk(SHEET_4X)) { s_sheet = SHEET_4X; s_fw = 440; s_fh = 784; }
            s_haveSheet = (s_sheet == SHEET_4X) || SheetOnDisk(SHEET_2X);
            const int pad = P(14), inner = P(440), x0 = pad + s_fw + pad;   // 440 since 2026-11-14: four tabs (check_lang: "> Coats" is 76 px)   // preview on the left, controls on the right
            const int bh = P(30), gap = P(6), th = P(24);
            // tall enough for the preview AND the Cape page (feels, 8 sliders, weapons, the preset row) plus the title bar
            const int capeBottom = P(6) + th + gap + th + gap / 2 + 2 * (bh + gap) + 8 * (P(22) + gap) + 2 * (bh + gap);
            // the Coats page: state, On/Off/armour, feels, 6 sliders, swing row, "Moving now" (8 lines)
            const int coatsBottom = P(6) + th + gap + th + gap / 2 + 2 * (bh + gap) + 6 * (P(22) + gap) + (bh + gap) + (bh + gap) + th + P(190);   // + one row (2026-12-10: Chest: off); +40 (2026-11-15, user: "make the menu bigger": the Packs tab gained the chest row)
            const int pagesBottom = coatsBottom > capeBottom ? coatsBottom : capeBottom;
            const int winW = x0 + inner + pad + P(16), winH = (s_fh + P(60) > pagesBottom + P(46)) ? s_fh + P(60) : pagesBottom + P(46);
            {   // remembered position (fractions of the screen), clamped on screen; default top-left as before
                char v[32] = { 0 };
                GetPrivateProfileStringA("LEAF", "WindowX", "-1", v, sizeof(v), IniPath()); const float fx = (float)atof(v);
                GetPrivateProfileStringA("LEAF", "WindowY", "-1", v, sizeof(v), IniPath()); const float fy = (float)atof(v);
                s_winX = fx >= 0 && fx <= 1 ? (int)(fx * s_screenW) : P(60);
                s_winY = fy >= 0 && fy <= 1 ? (int)(fy * s_screenH) : P(90);
                if (s_winX > s_screenW - winW) s_winX = s_screenW - winW; if (s_winY > s_screenH - winH) s_winY = s_screenH - winH;
                if (s_winX < 0) s_winX = 0; if (s_winY < 0) s_winY = 0;
            }
            s_win = gui->createWidget<MyGUI::Window>("Kenshi_WindowC", MyGUI::IntCoord(s_winX, s_winY, winW, winH),
                                                     MyGUI::Align::Default, "Window", WIN_NAME);
            {   // the position getter is an inline member read (header layout): trust it only if it returns where we just put it
                const MyGUI::IntPoint got = s_win->getPosition();
                s_posOk = (got.left == s_winX && got.top == s_winY) ? 1 : 0;
                char pb[200]; _snprintf_s(pb, sizeof(pb), _TRUNCATE, "position read check: put %d,%d, read %d,%d -> %s", s_winX, s_winY, got.left, got.top,
                                          s_posOk ? "position will be remembered" : "MISMATCH, position not saved");
                Log(pb);
            }
            s_win->MyGUI::Window::setCaption(MyGUI::UString(T(S_WIN_TITLE)));   // UString(const char*) decodes UTF-8
            Stamp(s_win->getCaptionWidget(), true);
            { MyGUI::TextBox* cap = s_win->getCaptionWidget(); if (cap) cap->eventMouseButtonClick += MyGUI::newDelegate(&OnTitleClick); }
            s_img = s_win->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord(pad, P(6), s_fw, s_fh), MyGUI::Align::Default);
            if (s_haveSheet)
            {
                s_img->setImageTexture(s_sheet);
                s_img->setImageCoord(MyGUI::IntCoord(0, 0, s_fw, s_fh));
            }
            s_img->eventMouseButtonClick += MyGUI::newDelegate(&OnBeepClick);
            {   // Beep's speech bubble, beside his head (upper middle of the preview); hidden until a double-click
                const int bw = P(110), bh2 = P(34);
                s_bubble = s_win->createWidget<MyGUI::Widget>("Kenshi_GenericTextBoxSkin",
                    MyGUI::IntCoord(pad + s_fw * 55 / 100, P(6) + s_fh * 8 / 100, bw, bh2), MyGUI::Align::Default);
                s_bubbleText = s_bubble->createWidget<MyGUI::TextBox>("Kenshi_TextboxStandardText", MyGUI::IntCoord(P(10), P(4), bw - P(20), bh2 - P(8)), MyGUI::Align::Default);
                Stamp(s_bubbleText, false);
                s_bubble->setNeedMouseFocus(false); s_bubbleText->setNeedMouseFocus(false);
                s_bubble->MyGUI::Widget::setVisible(false);
            }
            // Kenshi's button font doesn't scale, so the buttons get room: Liveliness 3 + 2, Wind 2 + 2, short labels
            int y = P(6);
            const int w3 = (inner - 2 * gap) / 3, w2 = (inner - gap) / 2;
            {   // tabs (Main | Cape | Coats | Packs) + help + minimize, top-right like PZA Slow Motion
                const int tw = (inner - 2 * P(34) - 5 * gap) / 4;   // room for "?" and "-" (88 px at 1080p)
                s_tabMain = Btn(x0, y, tw, th, T(S_TAB_MAIN));
                s_tabCape = Btn(x0 + (tw + gap), y, tw, th, T(S_TAB_CAPE));
                s_tabCoats = Btn(x0 + 2 * (tw + gap), y, tw, th, T(S_TAB_COATS));
                s_tabPacks = Btn(x0 + 3 * (tw + gap), y, tw, th, T(S_TAB_PACKS));
            }
            s_helpBtn = Btn(x0 + inner - 2 * P(34) - gap, y, P(34), th, "?");
            s_minBtn = Btn(x0 + inner - P(34), y, P(34), th, "-");
            y += th + gap;
            const int yTop = y;
            s_nMain = 0;
            #define PZA_MAIN(w) (s_nMain < NMAIN ? (s_mainW[s_nMain++] = (w)) : (w))
            s_liveText = Text(x0, y, inner, th); PZA_MAIN(s_liveText);
            y += th + gap / 2;
            for (int i = 0; i < 3; ++i) PZA_MAIN(s_live[i] = Btn(x0 + i * (w3 + gap), y, w3, bh, T((StrId)(S_LIVE_1 + i))));
            y += bh + gap;
            for (int i = 3; i < 5; ++i) PZA_MAIN(s_live[i] = Btn(x0 + (i - 3) * (w2 + gap), y, w2, bh, T((StrId)(S_LIVE_1 + i))));
            y += bh + 2 * gap;
            s_windText = Text(x0, y, inner, th); PZA_MAIN(s_windText); y += th + gap / 2;
            for (int i = 0; i < 4; ++i) PZA_MAIN(s_wind[i] = Btn(x0 + (i % 2) * (w2 + gap), y + (i / 2) * (bh + gap), w2, bh, T((StrId)(S_WIND_0 + i))));
            y += 2 * (bh + gap);
            s_storm = Btn(x0, y, inner, bh, ""); PZA_MAIN(s_storm); y += bh + 2 * gap;   // under the wind presets: it belongs to the wind
            s_beads  = Btn(x0, y, inner, bh, ""); PZA_MAIN(s_beads); y += bh + gap;
            s_copies = Btn(x0, y, inner, bh, ""); PZA_MAIN(s_copies); y += bh + 2 * gap;
            // (no Copy method button since 2026-12-10, the user: method 1 was settled long ago; a player picked 0 from the window and lost
            // pack sway. ClothCopyMethod stays an ini key for us; Settings.cpp forces 1.)
            #undef PZA_MAIN
            s_reload = Btn(x0, y, w2, bh, T(S_RELOAD));
            s_close  = Btn(x0 + w2 + gap, y, w2, bh, T(S_CLOSE));
            {   // falsifier for "the Storm wind row still fits" (2026-11-08): the Reload / Close row must end inside the window
                char fb[120]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "main page: Reload row bottom %d px, window height %d px%s", y + bh, winH,
                                          y + bh + P(30) > winH ? " - MAY BE CUT OFF" : "");
                Log(fb);
            }
            {   // ---- the Cape page (hidden until its tab is picked)
                int cy = yTop;
                s_capeText = Text(x0, cy, inner, th); cy += th + gap / 2;
                for (int i = 0; i < 4; ++i) s_feel[i] = Btn(x0 + (i % 2) * (w2 + gap), cy + (i / 2) * (bh + gap), w2, bh, T(kFeels[i].name));
                cy += 2 * (bh + gap);
                const int rh = P(22), labW = P(160), rW = P(26);
                s_slTrackW = inner - labW - rW - 2 * gap; s_slTrackH = rh;
                for (int i = 0; i < NSL && i < NSLMAX; ++i)
                {
                    if (kSliders[i].page != 1) continue;
                    s_slText[i] = Text(x0, cy, labW, rh);
                    s_slTrack[i] = s_win->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(x0 + labW + gap, cy, s_slTrackW, rh), MyGUI::Align::Default);
                    SetCaption(s_slTrack[i], "");
                    s_slTrack[i]->eventMouseButtonPressed += MyGUI::newDelegate(&OnSliderPressed);
                    s_slTrack[i]->eventMouseWheel += MyGUI::newDelegate(&OnSliderWheel);
                    s_slFill[i] = s_slTrack[i]->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(0, 0, s_slTrackW / 2, rh), MyGUI::Align::Default);
                    SetCaption(s_slFill[i], "");
                    s_slFill[i]->setNeedMouseFocus(false);
                    s_slFill[i]->setStateSelected(true);
                    s_slReset[i] = Btn(x0 + inner - rW, cy, rW, rh, T(S_SL_RESET));
                    cy += rh + gap;
                }
                s_weapons = Btn(x0, cy, w2, bh, "");
                s_pack = Btn(x0 + w2 + gap, cy, w2, bh, "");
                cy += bh + gap;
                {   // [Save] [Mine 1] [Mine 2] [Mine 3]
                    const int sw = (inner - 3 * gap) / 4;
                    s_preSave = Btn(x0, cy, sw, bh, T(S_PRESET_SAVE));
                    for (int k = 0; k < NPRE; ++k) s_pre[k] = Btn(x0 + (k + 1) * (sw + gap), cy, sw, bh, "");
                }
                {   // falsifier for "the row fits": the window's client area must reach below it
                    char fb[120]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "cape page: preset row bottom %d px, window height %d px%s", cy + bh, winH,
                                              cy + bh + P(30) > winH ? " - MAY BE CUT OFF" : ""); Log(fb);
                }
            }
            {   // ---- the Coats (2) and Packs (3) pages (2026-11-14; mock-up https://claude.ai/artifact/Ds9swboKdPmpo61DiHjbmc)
                const int rh = P(22), labW = P(160), rW = P(26);
                for (int p = 2; p <= 3; ++p)
                {
                    int cy = yTop;
                    s_pgText[p] = Text(x0, cy, inner, th); cy += th + gap / 2;
                    s_pgOn[p] = Btn(x0, cy, w3, bh, T(S_BTN_ON));
                    s_pgOff[p] = Btn(x0 + w3 + gap, cy, w3, bh, T(S_BTN_OFF));
                    if (p == 2) s_armour = Btn(x0 + 2 * (w3 + gap), cy, w3, bh, "");
                    cy += bh + gap;
                    const NamedFeel* nf = p == 2 ? kCoatFeels : kPackFeels;
                    for (int k = 0; k < 3; ++k) s_pgFeel[p][k] = Btn(x0 + k * (w3 + gap), cy, w3, bh, T(nf[k].name));
                    cy += bh + gap;
                    for (int i = 0; i < NSL && i < NSLMAX; ++i)
                    {
                        if (kSliders[i].page != p) continue;
                        s_slText[i] = Text(x0, cy, labW, rh);
                        s_slTrack[i] = s_win->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(x0 + labW + gap, cy, s_slTrackW, rh), MyGUI::Align::Default);
                        SetCaption(s_slTrack[i], "");
                        s_slTrack[i]->eventMouseButtonPressed += MyGUI::newDelegate(&OnSliderPressed);
                        s_slTrack[i]->eventMouseWheel += MyGUI::newDelegate(&OnSliderWheel);
                        s_slFill[i] = s_slTrack[i]->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(0, 0, s_slTrackW / 2, rh), MyGUI::Align::Default);
                        SetCaption(s_slFill[i], "");
                        s_slFill[i]->setNeedMouseFocus(false);
                        s_slFill[i]->setStateSelected(true);
                        s_slReset[i] = Btn(x0 + inner - rW, cy, rW, rh, T(S_SL_RESET));
                        cy += rh + gap;
                    }
                    if (p == 2) { s_swing = Btn(x0, cy, w2, bh, ""); cy += bh + gap; }
                    if (p == 2) { s_overPacks = Btn(x0, cy, w2, bh, T(S_OVER_PACKS)); s_overWeapons = Btn(x0 + w2 + gap, cy, w2, bh, T(S_OVER_WEAPONS)); cy += bh + gap; }
                    if (p == 3) { for (int k = 0; k < 3; ++k) s_chest[k] = Btn(x0 + k * (w3 + gap), cy, w3, bh, T(kChestFeels[k].name)); cy += bh + gap; }
                    if (p == 3) { s_chestOff = Btn(x0, cy, w2, bh, T(S_CHEST_OFF)); s_chestArmour = Btn(x0 + w2 + gap, cy, w2, bh, T(S_CHEST_ARMOUR)); cy += bh + gap; }
                    s_mvTitle[p] = Text(x0, cy, inner, th); SetCaption(s_mvTitle[p], T(S_MOVING)); cy += th;
                    const int mvH = winH - P(46) - cy;
                    s_mvText[p] = Text(x0, cy, inner, mvH > P(40) ? mvH : P(40));
                    s_mvText[p]->setNeedMouseFocus(false);
                    char fb[160]; _snprintf_s(fb, sizeof(fb), _TRUNCATE, "%s page: moving-now box %d px tall (from %d), window height %d px%s", p == 2 ? "coats" : "packs",
                                              mvH, cy, winH, mvH < P(60) ? " - SMALL" : "");
                    Log(fb);
                }
            }
            {   // the tiny form: root level on the Window layer; remembered spot (fractions of the screen), default top-left
                ReadTinyIni();
                const int mw = P(90);
                const float fx = IniFloat("TinyX", -1), fy = IniFloat("TinyY", -1);
                s_tinyX = fx >= 0 && fx <= 1 ? (int)(fx * s_screenW) : P(24);
                s_tinyY = fy >= 0 && fy <= 1 ? (int)(fy * s_screenH) : P(60);
                if (s_tinyX > s_screenW - mw) s_tinyX = s_screenW - mw; if (s_tinyY > s_screenH - bh) s_tinyY = s_screenH - bh;
                if (s_tinyX < 0) s_tinyX = 0; if (s_tinyY < 0) s_tinyY = 0;
                s_mini = gui->createWidget<MyGUI::Button>("Kenshi_Button1", MyGUI::IntCoord(s_tinyX, s_tinyY, mw, bh), MyGUI::Align::Default, "Window", "LEAF_Mini");
                SetCaption(s_mini, "LEAF");
                s_mini->eventMouseButtonClick += MyGUI::newDelegate(&OnClick);
                s_mini->eventMouseButtonPressed += MyGUI::newDelegate(&OnMiniPressed);
                s_mini->eventMouseWheel += MyGUI::newDelegate(&OnMiniWheel);
                s_mini->MyGUI::Widget::setAlpha(s_tinyAlpha);
                s_mini->MyGUI::Widget::setVisible(false);
            }
            {   // the help page: over the preview and the controls, below the tab row; created last so it draws on top
                const int bottom = pagesBottom > P(6) + s_fh ? pagesBottom : P(6) + s_fh;
                pzahelp::Create(s_help, s_win, pad, yTop, x0 + inner - pad, bottom - yTop, bh, P(10), T(S_HELP_BACK), T(S_HELP_MORE), &OnClick);
            }
            { const int wp = (int)IniFloat("WindowPage", 0); s_page = (wp >= 0 && wp <= 3) ? wp : 0; }
            s_win->MyGUI::Widget::setVisible(false);
            // the tooltip panel: Kenshi's framed text-box skin on the ToolTip layer; fonts don't scale, so pixel sizes are fixed
            s_tip = gui->createWidget<MyGUI::Widget>("Kenshi_GenericTextBoxSkin", MyGUI::IntCoord(0, 0, 440, 80),
                                                      MyGUI::Align::Default, "ToolTip", "LEAF_ToolTip");
            s_tipText = s_tip->createWidget<MyGUI::TextBox>("Kenshi_TextboxStandardText", MyGUI::IntCoord(12, 8, 416, 64), MyGUI::Align::Default);
            s_tip->setNeedMouseFocus(false); s_tipText->setNeedMouseFocus(false);   // never steals the hover
            s_tip->MyGUI::Widget::setVisible(false);
            char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "built (Kenshi_WindowC, layer Window, scale %.2f, preview %s %dx%d)", s_scale, s_sheet, s_fw, s_fh);
            Log(b);
        }

        const char* TipFor(MyGUI::Widget* w)
        {
            // the texts: StringList.h (translated). w can't be NULL here (TipTick walks real widgets), so a NULL
            // pointer in an unbuilt slot never matches
            for (int i = 0; i < 5; ++i) if (w == s_live[i]) return T((StrId)(S_TIP_LIVE_1 + i));
            for (int i = 0; i < 4; ++i) if (w == s_wind[i]) return T((StrId)(S_TIP_WIND_0 + i));
            if (w == s_beads)  return T(S_TIP_BEADS);
            if (w == s_storm)  return T(S_TIP_STORM);
            if (w == s_copies) return T(S_TIP_COPIES);
            if (w == s_reload) return T(S_TIP_RELOAD);
            if (w == s_minBtn) return T(S_TIP_MINIMIZE);
            if (w == s_helpBtn) return T(S_TIP_HELP);
            if (w == s_mini)   return T(S_TIP_MINI);
            if (w == s_close)  return T(S_TIP_CLOSE);
            if (w == s_tabMain) return T(S_TIP_TAB_MAIN);
            if (w == s_tabCape) return T(S_TIP_TAB_CAPE);
            if (w == s_tabCoats) return T(S_TIP_TAB_COATS);
            if (w == s_tabPacks) return T(S_TIP_TAB_PACKS);
            if (w == s_pgOn[2]) return T(S_TIP_COATS_ON);
            if (w == s_pgOff[2]) return T(S_TIP_COATS_OFF);
            if (w == s_pgOn[3]) return T(S_TIP_PACKS_ON);
            if (w == s_pgOff[3]) return T(S_TIP_PACKS_OFF);
            if (w == s_armour) return T(S_TIP_ARMOUR);
            if (w == s_swing) return T(S_TIP_SWING);
            if (w == s_overPacks) return T(S_TIP_OVER_PACKS);
            if (w == s_overWeapons) return T(S_TIP_OVER_WEAPONS);
            for (int k = 0; k < 3; ++k) { if (w == s_pgFeel[2][k]) return T(kCoatFeels[k].tip); if (w == s_pgFeel[3][k]) return T(kPackFeels[k].tip); if (w == s_chest[k]) return T(kChestFeels[k].tip); }
            if (w == s_chestOff) return T(S_TIP_CHEST_OFF);
            if (w == s_chestArmour) return T(S_TIP_CHEST_ARMOUR);
            for (int i = 0; i < 4; ++i) if (w == s_feel[i]) return T(kFeels[i].tip);
            for (int i = 0; i < NSL && i < NSLMAX; ++i)
            {
                if (w == s_slTrack[i] || w == s_slText[i]) return T(kSliders[i].tip);
                if (w == s_slReset[i]) return T(S_TIP_RESET);
            }
            if (w == s_preSave) return T(S_TIP_PRESET_SAVE);
            for (int k = 0; k < NPRE; ++k) if (w == s_pre[k]) return T(S_TIP_PRESET_SLOT);
            if (w == s_weapons) return T(S_TIP_WEAPONS);
            if (w == s_pack) return T(S_TIP_PACK);
            return NULL;
        }

        void HideTip()
        {
            if (s_tip && s_tipShown) s_tip->MyGUI::Widget::setVisible(false);
            s_tipShown = false;
        }

        void TipTick()
        {
            if (!s_tip) return;
            MyGUI::Widget* f = MyGUI::InputManager::getInstance().getMouseFocusWidget();
            const char* tip = NULL; MyGUI::Widget* hit = NULL;
            for (int depth = 0; f && depth < 6 && !tip; ++depth, f = f->getParent())
                if ((tip = TipFor(f)) != NULL) hit = f;
            const unsigned long long now = GetTickCount64();
            if (hit != s_hover) { s_hover = hit; s_hoverSince = now; HideTip(); return; }
            if (!hit || s_tipShown || now - s_hoverSince < 450) return;
            int lines = 1; for (const char* c = tip; *c; ++c) if (*c == '\n') ++lines;
            // size the box from the text MyGUI really laid out (exported TextBox::getTextSize): fonts differ with
            // resolution and Kenshi's font-size option, so the fixed 440 x 22-per-line box cut text off at 4K (user, 2026-11-02)
            s_tipText->setSize(4000, 1000);
            SetCaption(s_tipText, tip);
            const MyGUI::IntSize ts = s_tipText->MyGUI::TextBox::getTextSize();
            int w = 440, h = 22 * lines + 18;   // fallback: the old estimate
            if (ts.width > 0 && ts.height > 0) { w = ts.width + 28; h = ts.height + 20; }
            if (w < 160) w = 160;
            if (w > s_screenW - 8) w = s_screenW - 8;
            {
                static int n_log = 0;
                if (n_log < 3) { ++n_log; char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "tooltip measured %dx%d for %d lines -> box %dx%d", ts.width, ts.height, lines, w, h); Log(b); }
            }
            const MyGUI::IntPoint& m = MyGUI::InputManager::getInstance().getMousePosition();
            int x = m.left + 18, y = m.top + 24;
            if (x + w > s_screenW) x = s_screenW - w - 4;
            if (y + h > s_screenH) y = m.top - h - 8;
            s_tipText->setSize(w - 24, h - 12);
            s_tip->setSize(w, h);
            s_tip->setPosition(x, y);
            s_tip->MyGUI::Widget::setVisible(true);
            s_tipShown = true;
        }

        void RefreshInner()
        {
            if (!s_win) return;
            const Settings& s = g_settings;
            char b[512];   // translated text: sized in bytes for UTF-8 (CJK 3 bytes a character)
            if (s.liveliness >= 1 && s.liveliness <= 5) TF(b, sizeof(b), S_LIVE_LABEL, T((StrId)(S_LIVE_1 + s.liveliness - 1)));
            else _snprintf_s(b, sizeof(b), _TRUNCATE, "%s", T(S_LIVE_CUSTOM_LABEL));
            SetCaption(s_liveText, b);
            TF(b, sizeof(b), S_WIND_LABEL, T((StrId)(S_WIND_0 + (s.windPreset >= 0 && s.windPreset <= 3 ? s.windPreset : 2))));
            SetCaption(s_windText, b);
            for (int i = 0; i < 5; ++i) s_live[i]->setStateSelected(s.liveliness == i + 1);
            for (int i = 0; i < 4; ++i) s_wind[i]->setStateSelected(s.windPreset == i);
            SetCaption(s_beads, T(s.enabled ? S_BEADS_ON : S_BEADS_OFF));
            SetCaption(s_storm, T(s.stormBoost ? S_STORM_ON : S_STORM_OFF));
            SetCaption(s_copies, T(s.clothCopy ? S_COPIES_ON : S_COPIES_OFF));
            s_lastCell = -1;
            // pages
            const bool cape = s_page == 1, mainPg = s_page == 0;
            for (int i = 0; i < s_nMain; ++i) if (s_mainW[i]) s_mainW[i]->MyGUI::Widget::setVisible(mainPg);
            if (s_reload) s_reload->MyGUI::Widget::setVisible(mainPg);
            if (s_close) s_close->MyGUI::Widget::setVisible(mainPg);
            for (int p = 2; p <= 3; ++p)
            {   // Coats / Packs
                const bool on = s_page == p;
                if (s_pgText[p]) s_pgText[p]->MyGUI::Widget::setVisible(on);
                if (s_pgOn[p]) s_pgOn[p]->MyGUI::Widget::setVisible(on);
                if (s_pgOff[p]) s_pgOff[p]->MyGUI::Widget::setVisible(on);
                for (int k = 0; k < 3; ++k) if (s_pgFeel[p][k]) s_pgFeel[p][k]->MyGUI::Widget::setVisible(on);
                if (s_mvTitle[p]) s_mvTitle[p]->MyGUI::Widget::setVisible(on);
                if (s_mvText[p]) s_mvText[p]->MyGUI::Widget::setVisible(on);
                const bool enabled = p == 2 ? (s.clothCopy && s.autoClothRoute) : (s.packSway && s.clothCopy);
                if (s_pgOn[p]) s_pgOn[p]->setStateSelected(enabled);
                if (s_pgOff[p]) s_pgOff[p]->setStateSelected(!enabled);
                const NamedFeel* nf = p == 2 ? kCoatFeels : kPackFeels;
                int lit = -1;
                for (int k = 0; k < 3; ++k)
                {
                    bool m = true;
                    for (int q = 0; q < 5 && nf[k].keys[q]; ++q)
                    {
                        int si = -1; for (int i = 0; i < NSL; ++i) if (!strcmp(kSliders[i].key, nf[k].keys[q])) si = i;
                        if (si < 0 || fabsf(CurrentValue(si) - nf[k].vals[q]) > (kSliders[si].hi - kSliders[si].lo) * 0.004f + 1e-4f) m = false;
                    }
                    if (s_pgFeel[p][k]) s_pgFeel[p][k]->setStateSelected(m);
                    if (m) lit = k;
                }
                if (s_pgText[p])
                {
                    char lb[300];
                    TF(lb, sizeof(lb), p == 2 ? S_COATS_LABEL : S_PACKS_LABEL, T(enabled ? S_STATE_ON : S_STATE_OFF), lit >= 0 ? T(nf[lit].name) : T(S_FEEL_OWN_SHORT));
                    SetCaption(s_pgText[p], lb);
                }
            }
            if (s_armour) { s_armour->MyGUI::Widget::setVisible(s_page == 2); SetCaption(s_armour, T(s.autoClothClass ? S_ARMOUR_ON : S_ARMOUR_OFF)); s_armour->setStateSelected(s.autoClothClass); }
            if (s_swing) { s_swing->MyGUI::Widget::setVisible(s_page == 2); SetCaption(s_swing, T(s.autoRigHoldMode == 1 ? S_SWING_FREE : S_SWING_FIRM)); }
            if (s_overPacks) { s_overPacks->MyGUI::Widget::setVisible(s_page == 2); s_overPacks->setStateSelected(s.clothOverPacks); }
            if (s_overWeapons) { s_overWeapons->MyGUI::Widget::setVisible(s_page == 2); s_overWeapons->setStateSelected(s.clothOverWeapons); }
            for (int k = 0; k < 3; ++k)
                if (s_chest[k])
                {   // lit when the live settings are this preset (and the spring is on)
                    const ChestFeel& f = kChestFeels[k];
                    const bool m = s.chestSpring && fabsf(s.chestHz - f.hz) < 0.01f && fabsf(s.chestDamp - f.damp) < 0.005f && fabsf(s.chestMaxUp - f.up) < 0.005f && fabsf(s.chestMaxSide - f.side) < 0.005f;
                    s_chest[k]->MyGUI::Widget::setVisible(s_page == 3);
                    s_chest[k]->setStateSelected(m);
                }
            if (s_chestOff) { s_chestOff->MyGUI::Widget::setVisible(s_page == 3); s_chestOff->setStateSelected(!s.chestSpring); }
            if (s_chestArmour) { s_chestArmour->MyGUI::Widget::setVisible(s_page == 3); s_chestArmour->setStateSelected(s.chestByArmour); }
            s_mvNext = 0;   // the "Moving now" list refreshes at once
            if (s_capeText) s_capeText->MyGUI::Widget::setVisible(cape);
            for (int i = 0; i < 4; ++i) if (s_feel[i]) s_feel[i]->MyGUI::Widget::setVisible(cape);
            for (int i = 0; i < NSL && i < NSLMAX; ++i)
            {
                if (!s_slTrack[i]) continue;
                const bool vis = kSliders[i].page == s_page;
                s_slText[i]->MyGUI::Widget::setVisible(vis); s_slTrack[i]->MyGUI::Widget::setVisible(vis); s_slReset[i]->MyGUI::Widget::setVisible(vis);
                if (s_drag != i) ShowSlider(i, CurrentValue(i));
            }
            if (s_preSave) { s_preSave->MyGUI::Widget::setVisible(cape); s_preSave->setStateSelected(s_preArmed); SetCaption(s_preSave, T(s_preArmed ? S_PRESET_SAVE_TO : S_PRESET_SAVE)); }
            for (int k = 0; k < NPRE; ++k)
            {
                if (!s_pre[k]) continue;
                s_pre[k]->MyGUI::Widget::setVisible(cape);
                char nm[128]; PreName(k, nm, sizeof(nm)); SetCaption(s_pre[k], nm);
                bool match = PreSaved(k);
                if (match)
                {
                    char sec[24], v[32]; PreSection(k, sec, sizeof(sec));
                    for (int i = 0; i < NSL && i < NSLMAX && match; ++i)
                    {
                        if (kSliders[i].page != 1) continue;   // presets hold the Cape page only
                        GetPrivateProfileStringA(sec, kSliders[i].key, "", v, sizeof(v), IniPath());
                        if (v[0] && fabsf((float)atof(v) - CurrentValue(i)) > 0.006f) match = false;
                    }
                }
                s_pre[k]->setStateSelected(match && !s_preArmed);
            }
            if (s_weapons) { s_weapons->MyGUI::Widget::setVisible(cape); SetCaption(s_weapons, T(s.capeWeapons ? S_WEAPONS_ON : S_WEAPONS_OFF)); }
            if (s_pack) { s_pack->MyGUI::Widget::setVisible(cape); SetCaption(s_pack, T(s.capePack ? S_PACK_ON : S_PACK_OFF)); }
            {   // the selected tab carries a "> " marker as well as the selected skin (UI rule 15)
                char tb[160];
                MyGUI::Button* tabs[4] = { s_tabMain, s_tabCape, s_tabCoats, s_tabPacks };
                const StrId names[4] = { S_TAB_MAIN, S_TAB_CAPE, S_TAB_COATS, S_TAB_PACKS };
                for (int k = 0; k < 4; ++k)
                    if (tabs[k]) { tabs[k]->setStateSelected(s_page == k); _snprintf_s(tb, sizeof(tb), _TRUNCATE, "%s%s", s_page == k ? "> " : "", T(names[k])); SetCaption(tabs[k], tb); }
            }
            int feel = -1;
            for (int i = 0; i < 4; ++i)
            {
                const CapeFeel& f = kFeels[i];
                const bool on = fabsf(s.capeShear - f.shear) < 0.006f && fabsf(s.capeDamp - f.damp) < 0.006f && fabsf(s.capeBend - f.bend) < 0.006f && fabsf(s.capeInertia - f.inertia) < 0.006f;
                if (s_feel[i]) s_feel[i]->setStateSelected(on);
                if (on) feel = i;
            }
            if (s_capeText)
            {
                char cb[400];
                SetCaption(s_capeText, TF(cb, sizeof(cb), S_CAPE_FEEL, feel >= 0 ? T(kFeels[feel].name) : T(S_CAPE_FEEL_OWN)));
            }
            pzahelp::Rehide(s_help);   // a refresh while the help page is open must not show controls through it
        }

        void ShowInner();
        void SetMinimized(bool on)
        {
            s_minimized = on;
            if (s_mini) s_mini->MyGUI::Widget::setVisible(on && UiOn());
            WritePrivateProfileStringA("LEAF", "Minimized", on ? "1" : "0", IniPath());
        }
        void RestoreMiniInner() { SetMinimized(false); ShowInner(); Log("hotkey while minimized: full window restored (user 2026-11-04)"); }
        void OnClickInner()
        {
            MyGUI::Widget* w = s_clicked;
            const char* what = NULL;
            for (int i = 0; i < 5; ++i) if (w == s_live[i]) { SetIniInt("Liveliness", i + 1); what = "liveliness"; }
            for (int i = 0; i < 4; ++i) if (w == s_wind[i]) { SetIniInt("Wind", i); what = "wind"; }
            if (w == s_beads)  { SetIniInt("Enabled", g_settings.enabled ? 0 : 1); what = "beads"; }
            if (w == s_storm)  { SetIniInt("StormBoost", g_settings.stormBoost ? 0 : 1); what = "storm wind"; }
            if (w == s_copies) { SetIniInt("ClothCopy", g_settings.clothCopy ? 0 : 1); what = "cloth copies"; }
            if (w == s_reload) what = "reload";
            if (w == s_helpBtn || (w && w == s_help.back))
            {   // "?" opens the help page, "?" again or Back closes it
                if (s_help.open || w == s_help.back) { pzahelp::Close(s_help); Log("help closed"); }
                else
                {
                    char mf[96]; _snprintf_s(mf, sizeof(mf), _TRUNCATE, "%s (%%d/%%d)", T(S_HELP_MORE));
                    std::string ht = std::string(T(S_HELP_INTRO)) + "\n\n" + T(S_HELP_MAIN) + "\n\n" + T(S_HELP_CAPE) + "\n\n" + T(S_HELP_COATS) + "\n\n" + T(S_HELP_PACKS) + "\n\n" + T(S_HELP_ITEMS) + "\n\n" + T(S_HELP_TIPS);
                    pzahelp::Open(s_help, ht.c_str(), mf);
                    char hb[160]; _snprintf_s(hb, sizeof(hb), _TRUNCATE, "help opened: %d lines on %d page(s)%s", s_help.lines, (int)s_help.pages.size(),
                                              s_help.estimated ? " (text width ESTIMATED: the measure call returned nothing)" : "");
                    Log(hb);
                }
                HideTip();
                return;
            }
            if (w && w == s_help.more)
            {
                char mf[96]; _snprintf_s(mf, sizeof(mf), _TRUNCATE, "%s (%%d/%%d)", T(S_HELP_MORE));
                pzahelp::More(s_help, mf);
                return;
            }
            if (w && (w == s_tabMain || w == s_tabCape || w == s_tabCoats || w == s_tabPacks))
            {
                pzahelp::Close(s_help);
                s_page = w == s_tabCape ? 1 : (w == s_tabCoats ? 2 : (w == s_tabPacks ? 3 : 0));
                char pv[4]; _snprintf_s(pv, sizeof(pv), _TRUNCATE, "%d", s_page);
                WritePrivateProfileStringA("LEAF", "WindowPage", pv, IniPath());
                RefreshInner(); HideTip();
                static const char* const pn[4] = { "page: Main", "page: Cape", "page: Coats", "page: Packs" };
                Log(pn[s_page]);
                return;
            }
            // ---- Coats / Packs
            if (w && w == s_pgOn[2]) { SetIniInt("ClothCopy", 1); WritePrivateProfileStringA("LEAF", "AutoClothRoute", "bones", IniPath()); what = "auto-cloth on"; }
            if (w && w == s_pgOff[2]) { WritePrivateProfileStringA("LEAF", "AutoClothRoute", "off", IniPath()); what = "auto-cloth off"; }
            if (w && w == s_pgOn[3]) { SetIniInt("PackSway", 1); SetIniInt("ClothCopy", 1); what = "pack sway on"; }
            if (w && w == s_pgOff[3]) { SetIniInt("PackSway", 0); what = "pack sway off"; }
            if (w && w == s_armour) { SetIniInt("AutoClothClass", g_settings.autoClothClass ? 0 : 1); what = "auto-cloth by armour class"; }
            if (w && w == s_swing) { SetIniInt("AutoRigHoldMode", g_settings.autoRigHoldMode == 1 ? 0 : 1); what = "auto-cloth swing (hold rule)"; }
            if (w && w == s_overPacks) { SetIniInt("ClothOverPacks", g_settings.clothOverPacks ? 0 : 1); what = "cloth over packs"; }
            if (w && w == s_overWeapons) { SetIniInt("ClothOverWeapons", g_settings.clothOverWeapons ? 0 : 1); what = "cloth over weapons"; }
            if (w && w == s_chestOff) { SetIniInt("ChestSpring", 0); what = "chest spring off"; }
            if (w && w == s_chestArmour) { SetIniInt("ChestByArmour", g_settings.chestByArmour ? 0 : 1); what = "chest spring by armour"; }
            for (int k = 0; k < 3; ++k)
                if (w && w == s_chest[k])
                {
                    const ChestFeel& f = kChestFeels[k];
                    SetIniInt("ChestSpring", 1);
                    IniWriteFloat("ChestSpringHz", f.hz, "%.2f"); IniWriteFloat("ChestSpringDamp", f.damp, "%.2f");
                    IniWriteFloat("ChestSpringMaxUp", f.up, "%.2f"); IniWriteFloat("ChestSpringMaxSide", f.side, "%.2f");
                    IniWriteFloat("ChestSpringMaxIn", 0.15f, "%.2f");   // every preset (the old fixed 4 mm made inward motion stop dead)
                    what = f.logName;
                }
            for (int p = 2; p <= 3; ++p)
                for (int k = 0; k < 3; ++k)
                    if (w && w == s_pgFeel[p][k])
                    {
                        const NamedFeel& f = (p == 2 ? kCoatFeels : kPackFeels)[k];
                        for (int q = 0; q < 5 && f.keys[q]; ++q)
                        {
                            int si = -1; for (int i = 0; i < NSL; ++i) if (!strcmp(kSliders[i].key, f.keys[q])) si = i;
                            IniWriteFloat(f.keys[q], f.vals[q], si >= 0 ? kSliders[si].fmt : "%.3f");
                        }
                        what = f.logName;
                    }
            for (int i = 0; i < 4; ++i) if (w == s_feel[i])
            {
                const CapeFeel& f = kFeels[i];
                IniWriteFloat("CapeShear", f.shear, "%.2f"); IniWriteFloat("CapeDamp", f.damp, "%.2f");
                IniWriteFloat("CapeBend", f.bend, "%.2f");   IniWriteFloat("CapeInertia", f.inertia, "%.2f");
                what = kFeels[i].logName;
            }
            for (int i = 0; i < NSL && i < NSLMAX; ++i) if (w == s_slReset[i]) { CommitSlider(i, kSliders[i].def, "reset"); RefreshInner(); return; }
            if (w == s_weapons) { SetIniInt("CapeWeapons", g_settings.capeWeapons ? 0 : 1); what = "cape weapons"; }
            if (w == s_pack) { SetIniInt("CapePack", g_settings.capePack ? 0 : 1); what = "cape backpack"; }
            if (w == s_preSave)
            {
                s_preArmed = !s_preArmed;
                if (s_capeText && s_preArmed) SetCaption(s_capeText, T(S_CAPE_PICK_SLOT));
                RefreshInner(); if (s_preArmed && s_capeText) SetCaption(s_capeText, T(S_CAPE_PICK_SLOT));
                Log(s_preArmed ? "presets: save armed" : "presets: save cancelled");
                return;
            }
            for (int k = 0; k < NPRE; ++k) if (w == s_pre[k])
            {
                char sec[24], v[32]; PreSection(k, sec, sizeof(sec));
                if (s_preArmed)
                {
                    for (int i = 0; i < NSL && i < NSLMAX; ++i)
                    {
                        if (kSliders[i].page != 1) continue;
                        _snprintf_s(v, sizeof(v), _TRUNCATE, kSliders[i].fmt, CurrentValue(i));
                        WritePrivateProfileStringA(sec, kSliders[i].key, v, IniPath());
                    }
                    s_preArmed = false;
                    char b[96]; _snprintf_s(b, sizeof(b), _TRUNCATE, "presets: saved the current cape into %s", sec); Log(b);
                    RefreshInner();
                    return;
                }
                if (!PreSaved(k))
                {
                    if (s_capeText) SetCaption(s_capeText, T(S_CAPE_EMPTY_SLOT));
                    Log("presets: empty slot clicked");
                    return;
                }
                for (int i = 0; i < NSL && i < NSLMAX; ++i)
                {
                    if (kSliders[i].page != 1) continue;
                    GetPrivateProfileStringA(sec, kSliders[i].key, "", v, sizeof(v), IniPath());
                    if (v[0]) IniWriteFloat(kSliders[i].key, (float)atof(v), kSliders[i].fmt);
                }
                WritePrivateProfileStringA("LEAF", "Liveliness", "3", IniPath());   // like the sliders: the Normal baseline
                what = "your preset";
                char b[96]; _snprintf_s(b, sizeof(b), _TRUNCATE, "presets: loaded %s", sec); Log(b);
            }
            if (w == s_mini)
            {   // a click that ends a drag is not a click
                if (s_dragMoved || GetTickCount64() - s_dragEndT < 250) { s_dragMoved = false; return; }
                SetMinimized(false);
                ShowInner();
                Log("restored from the small LEAF button");
                return;
            }
            if (w == s_minBtn)
            {
                SavePosInner();
                s_win->MyGUI::Widget::setVisible(false); s_open = false; HideTip();
                SetMinimized(true);
                Log("minimized to the small LEAF button (saved)");
                return;
            }
            if (w == s_close)
            {
                SavePosInner();
                s_win->MyGUI::Widget::setVisible(false); s_open = false; HideTip();
                SetMinimized(false);
                Log("closed");
                return;
            }
            if (!what) return;
            LoadSettings();
            RefreshInner();
            char b[200];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "%s -> liveliness %s, wind %s, beads %s, copies %s, method %d (generation %u)", what,
                        LivelinessName(g_settings.liveliness), WindName(g_settings.windPreset), g_settings.enabled ? "on" : "off",
                        g_settings.clothCopy ? "on" : "off", g_settings.clothCopyMethod, g_settings.generation);
            Log(b);
        }

        void OnSliderPressedInner();
        MyGUI::Widget* s_pressW = NULL; int s_pressLeft = 0;
        void OnSliderPressed(MyGUI::Widget* w, int left, int, MyGUI::MouseButton id)
        {
            if (id != MyGUI::MouseButton::Left) return;
            s_pressW = w; s_pressLeft = left;
            Guard(&OnSliderPressedInner, "slider press");
        }
        void OnSliderPressedInner()
        {
            int i = -1; for (int k = 0; k < NSL && k < NSLMAX; ++k) if (s_pressW == s_slTrack[k]) i = k;
            if (i < 0) return;
            // jump to the click if the track's screen position can be trusted: getAbsoluteLeft is an inline member read
            // (header layout, F32 lesson), so it must put the press inside the track and the track inside the window
            const int absL = s_slTrack[i]->getAbsoluteLeft();
            const bool sane = absL > 0 && s_pressLeft >= absL && s_pressLeft <= absL + s_slTrackW;
            if (s_absOk == -1)
            {
                s_absOk = sane ? 1 : 0;
                char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "slider position check: press x %d, track left %d, width %d -> %s", s_pressLeft, absL, s_slTrackW,
                                          sane ? "click-to-set on" : "MISMATCH, drag-only (relative)");
                Log(b);
            }
            s_drag = i; s_dragPressX = s_pressLeft; s_dragV0 = s_slVal[i];
            s_dragAbsX = (s_absOk == 1 && sane) ? absL : -1;
            if (s_dragAbsX >= 0) ShowSlider(i, SliderValue(i, (float)(s_pressLeft - s_dragAbsX) / (float)s_slTrackW));
        }
        void SliderDragInner()
        {
            const int i = s_drag; if (i < 0) return;
            const MyGUI::IntPoint& m = MyGUI::InputManager::getInstance().getMousePosition();
            const bool held = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            float v = s_dragAbsX >= 0 ? SliderValue(i, (float)(m.left - s_dragAbsX) / (float)s_slTrackW)
                                      : SliderValue(i, SliderNorm(i, s_dragV0) + (float)(m.left - s_dragPressX) / (float)s_slTrackW);
            if (v != s_slVal[i]) ShowSlider(i, v);
            if (held) return;
            s_drag = -1;
            CommitSlider(i, s_slVal[i], s_dragAbsX >= 0 ? "click/drag" : "drag");
            RefreshInner();
        }
        void OnSliderWheel(MyGUI::Widget* w, int rel) { for (int k = 0; k < NSL && k < NSLMAX; ++k) if (w == s_slTrack[k]) s_slWheel[k] += rel > 0 ? 1 : (rel < 0 ? -1 : 0); }
        void SliderWheelInner()
        {
            for (int i = 0; i < NSL && i < NSLMAX; ++i)
            {
                if (!s_slWheel[i]) continue;
                const int st = s_slWheel[i]; s_slWheel[i] = 0;
                CommitSlider(i, SliderValue(i, SliderNorm(i, s_slVal[i]) + 0.02f * st), "wheel");
                RefreshInner();
            }
        }

        // our window still exists? (Kenshi may rebuild its GUI, e.g. on the way back to the main menu)
        void CheckAliveInner()
        {
            MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
            MyGUI::Widget* found = gui ? gui->findWidgetT(WIN_NAME, false) : NULL;
            if (s_win && found != s_win)
            {
                Log("window was destroyed by the game - will rebuild");
                s_win = NULL; s_img = NULL; s_open = false; s_tip = NULL; s_tipText = NULL; s_hover = NULL; s_tipShown = false;
                s_mini = NULL; s_minBtn = NULL; s_helpBtn = NULL; pzahelp::Forget(s_help); s_dragArmed = false; s_bubble = NULL; s_bubbleText = NULL; s_bubbleUntil = 0;
                s_tabMain = s_tabCape = s_tabCoats = s_tabPacks = NULL; s_armour = NULL; s_swing = NULL;
                for (int p = 0; p < 4; ++p) { s_pgText[p] = NULL; s_pgOn[p] = NULL; s_pgOff[p] = NULL; s_mvTitle[p] = NULL; s_mvText[p] = NULL; for (int k = 0; k < 3; ++k) s_pgFeel[p][k] = NULL; } for (int k = 0; k < 3; ++k) s_chest[k] = NULL; s_chestOff = NULL; s_chestArmour = NULL; s_nMain = 0; s_capeText = NULL; s_weapons = NULL; s_pack = NULL; s_overPacks = NULL; s_overWeapons = NULL; s_drag = -1;
                s_preSave = NULL; for (int k = 0; k < NPRE; ++k) s_pre[k] = NULL; s_preArmed = false;
                for (int i = 0; i < NSLMAX; ++i) { s_slText[i] = NULL; s_slTrack[i] = NULL; s_slFill[i] = NULL; s_slReset[i] = NULL; s_slWheel[i] = 0; }
                for (int i = 0; i < 4; ++i) s_feel[i] = NULL;
            }
        }

        void ShowInner()
        {
            LoadSettings();
            RefreshInner();
            pzahelp::Close(s_help);   // the window always opens on its controls
            if (!s_kenshiUi && !s_uiForce)
            {   // rule F91: log every time it fires
                static int n_force = 0;
                if (++n_force <= 20) { char b[140]; _snprintf_s(b, sizeof(b), _TRUNCATE, "opened while Kenshi's interface flag reads hidden (F7 / F91) - shown anyway (count %d)", n_force); Log(b); }
            }
            s_uiForce = true;
            s_win->MyGUI::Widget::setVisible(true);
            if (s_minimized) SetMinimized(false);   // the full window replaces the small button (closing it then closes it)
            if (s_mini) s_mini->MyGUI::Widget::setVisible(false);
            s_open = true;
            Log("opened");
        }
        void SavePosInner()
        {
            if (!s_win || s_posOk != 1) return;
            const MyGUI::IntPoint got = s_win->getPosition();
            if (got.left == s_winX && got.top == s_winY) return;
            s_winX = got.left; s_winY = got.top;
            char v[32];
            _snprintf_s(v, sizeof(v), _TRUNCATE, "%.4f", (float)s_winX / (float)s_screenW); WritePrivateProfileStringA("LEAF", "WindowX", v, IniPath());
            _snprintf_s(v, sizeof(v), _TRUNCATE, "%.4f", (float)s_winY / (float)s_screenH); WritePrivateProfileStringA("LEAF", "WindowY", v, IniPath());
            char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "position saved: %d,%d", s_winX, s_winY); Log(b);
        }
        void HideInner()
        {
            SavePosInner();
            if (s_win) s_win->MyGUI::Widget::setVisible(false);
            HideTip();
            s_open = false;
        }

        void MiniDragInner()
        {
            if (!s_mini) { s_dragArmed = false; return; }
            const MyGUI::IntPoint& m = MyGUI::InputManager::getInstance().getMousePosition();
            const bool held = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (!s_dragMoved && (abs(m.left - s_pressX) > P(4) || abs(m.top - s_pressY) > P(4))) s_dragMoved = true;
            if (s_dragMoved)
            {
                const int mw = P(90), bh = P(30);
                int nx = m.left - s_grabDX, ny = m.top - s_grabDY;
                if (nx < 0) nx = 0; if (ny < 0) ny = 0;
                if (nx > s_screenW - mw) nx = s_screenW - mw; if (ny > s_screenH - bh) ny = s_screenH - bh;
                if (nx != s_tinyX || ny != s_tinyY) { s_tinyX = nx; s_tinyY = ny; s_mini->MyGUI::Widget::setPosition(nx, ny); }
            }
            if (held) return;
            s_dragArmed = false;
            if (!s_dragMoved) return;
            s_dragEndT = GetTickCount64();
            IniWriteFloat("TinyX", (float)s_tinyX / (float)s_screenW, "%.4f");
            IniWriteFloat("TinyY", (float)s_tinyY / (float)s_screenH, "%.4f");
            char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "small LEAF button moved to %d,%d (saved)", s_tinyX, s_tinyY); Log(b);
        }
        void MiniTickInner()
        {
            TipTick();
            if (s_dragArmed) MiniDragInner();
            if (s_alphaSteps != 0 && s_mini)
            {
                const int st = s_alphaSteps; s_alphaSteps = 0;
                float a = s_tinyAlpha + 0.1f * st;
                if (a < TINY_ALPHA_MIN) a = TINY_ALPHA_MIN; if (a > 1.0f) a = 1.0f;
                if (a != s_tinyAlpha)
                {
                    s_tinyAlpha = a; s_mini->MyGUI::Widget::setAlpha(a);
                    IniWriteFloat("TinyAlpha", a, "%.2f");
                    static int n_alpha = 0;
                    if (++n_alpha <= 20) { char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "small LEAF button opacity %.2f (saved, %.2f minimum)", a, TINY_ALPHA_MIN); Log(b); }
                }
            }
        }

        int PreviewRow()
        {
            const Settings& s = g_settings;
            int lv = s.liveliness;
            if (lv == 0)   // custom: judge by the effective wind
            {
                const float w = s.windScale;
                lv = w < 0.5f ? 1 : (w < 0.7f ? 2 : (w < 0.95f ? 3 : (w < 1.3f ? 4 : 5)));
                return lv - 1;
            }
            static const int shift[4] = { -2, -1, 0, 1 };
            lv += shift[s.windPreset];
            if (lv < 1) lv = 1; if (lv > 5) lv = 5;
            return lv - 1;
        }

        void TickInner()
        {
            TipTick();
            if (s_drag >= 0) SliderDragInner();
            SliderWheelInner();
            if ((s_page == 2 || s_page == 3) && s_mvText[s_page] && !s_help.open)
            {   // "Moving now": once a second (ChainRig.cpp Cloth_MovingNow)
                const unsigned long long now = GetTickCount64();
                if (now >= s_mvNext)
                {
                    s_mvNext = now + 1000;
                    static char mv[4096];
                    const int n = Cloth_MovingNow(s_page == 3 ? 1 : 0, mv, sizeof(mv));
                    SetCaption(s_mvText[s_page], mv);
                    static int n_log = 0;
                    if (n_log < 4) { ++n_log; char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "moving now (%s): %d line(s)", s_page == 3 ? "packs" : "coats", n); Log(b); }
                }
            }
            if (s_bubbleUntil && GetTickCount64() > s_bubbleUntil)
            {
                s_bubbleUntil = 0;
                if (s_bubble) s_bubble->MyGUI::Widget::setVisible(false);
            }
            if (!s_img || !s_haveSheet) return;
            int cell;
            if (!g_settings.enabled) cell = 0;                       // LEAF off: Beep stands still
            else cell = PreviewRow() * FRAMES + (int)((GetTickCount64() / 50) % FRAMES);
            if (cell == s_lastCell) return;
            s_lastCell = cell;
            s_img->setImageCoord(MyGUI::IntCoord((cell % FRAMES) * s_fw, (cell / FRAMES) * s_fh, s_fw, s_fh));
        }
    }

    // Keyboard focus check (exported MyGUI calls only: InputManager::getKeyFocusWidget, Widget::getName). With Shift-only
    // hotkeys, a capital letter typed into a rename or save box must not toggle anything (2026-10-31).
    static void KeyFocusInner(MyGUI::Widget** out)
    {
        *out = MyGUI::InputManager::getInstance().getKeyFocusWidget();
    }
    static void NameInner(MyGUI::Widget* w, char* name, int len)
    {
        const std::string& n = w->getName();
        _snprintf_s(name, len, _TRUNCATE, "%s", n.empty() ? "(unnamed)" : n.c_str());
    }
    // 2026-10-31 log: the guard blocked Shift+K once because OUR menu window had the keyboard focus (clicking a window gives it
    // focus). Only a real text box counts as typing: an EditBox, or anything derived from one. MSVC's dynamic_cast compares
    // the type by its decorated name, and MyGUIEngine_x64.dll carries EditBox's type descriptor, so this works across DLLs.
    // 2026-11-01 (PZA Camera log 468-477 s: Shift+K "ignored" five times with the keyboard on the menu's own 'Caption'):
    // a window title is an EditBox in Kenshi's skin, nested BELOW the window (not its direct child), so the old test
    // (read-only, or parent is a Window) missed it and the hand-back never fired. A title = named "Caption" with a
    // Window within 4 levels up. Titles never count as typing.
    static bool IsTitleInner(MyGUI::Widget* w)
    {
        if (!w || w->getName() != "Caption") return false;
        MyGUI::Widget* p = w->getParent();
        for (int d = 0; p && d < 4; ++d, p = p->getParent()) if (dynamic_cast<MyGUI::Window*>(p)) return true;
        return false;
    }
    static bool IsEditInner(MyGUI::Widget* w) { return dynamic_cast<MyGUI::EditBox*>(w) != NULL && !IsTitleInner(w); }
    static bool IsEditBox(MyGUI::Widget* w)
    {
        __try { return IsEditInner(w); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return true; }   // can't tell: behave as before (treat as typing)
    }
    bool Window_KeyboardBusy(char* name, int nameLen)
    {
        MyGUI::Widget* w = NULL;
        __try { KeyFocusInner(&w); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }   // can't tell: don't block the hotkey
        if (!w) return false;
        if (name && nameLen > 0)
        {
            name[0] = 0;
            __try { NameInner(w, name, nameLen); }
            __except (EXCEPTION_EXECUTE_HANDLER) { _snprintf_s(name, nameLen, _TRUNCATE, "?"); }
        }
        const bool edit = IsEditBox(w);
        static int n_notEdit = 0;
        if (!edit && n_notEdit++ < 5)
        { char b[200]; _snprintf_s(b, sizeof(b), _TRUNCATE, "keyboard focus on '%s' (not a text box) - hotkey allowed (shown %d of 5)", name && name[0] ? name : "?", n_notEdit); Log(b); }
        return edit;
    }

    bool Window_Toggle()
    {
        if (s_broken) return false;
        if (!Guard(&CheckAliveInner, "lookup")) return false;
        if (!s_win)
        {
            if (!Guard(&Build, "build") || !s_win) return false;
        }
        // Shift+O: minimized to the small LEAF button -> the full window (user 2026-11-04: closing it from tiny mode was
        // unexpected); the full window -> closed; nothing -> the full window
        if (!s_open && s_minimized) { Guard(&RestoreMiniInner, "restore from small button"); return true; }
        return s_open ? Guard(&HideInner, "hide") : Guard(&ShowInner, "show");
    }

    // keyboard hand-back (F68 / F74): a window title holding the keyboard swallows Space / F7 in Kenshi; give it back
    static void FocusWatchInner(int* released)
    {
        MyGUI::InputManager& im = MyGUI::InputManager::getInstance();
        MyGUI::Widget* w = im.getKeyFocusWidget();
        if (!w || !IsTitleInner(w)) return;
        im.resetKeyFocusWidget();
        *released = 1;
    }
    static void FocusWatch()
    {
        static bool dead = false; static int n_rel = 0;
        if (dead) return;
        int released = 0;
        __try { FocusWatchInner(&released); }
        __except (EXCEPTION_EXECUTE_HANDLER) { dead = true; Log("keyboard hand-back FAULTED - off for this session"); return; }
        if (released && ++n_rel <= 20) { char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "keyboard handed back from a window title - count %d", n_rel); Log(b); }
    }
    static void F7Inner()
    {
        if (s_win) s_win->MyGUI::Widget::setVisible(s_open && UiOn());
        if (s_mini) s_mini->MyGUI::Widget::setVisible(s_minimized && !s_open && UiOn());
        if (!UiOn()) HideTip();
    }

    void Window_Tick()
    {
        if (s_broken) return;
        FocusWatch();
        {   // F7: Kenshi's "hide interface" (ForgottenGUI::visible, F69) hides the window too
            bool kui = true;
            __try { kui = !gui || gui->visible; }
            __except (EXCEPTION_EXECUTE_HANDLER) { kui = true; }
            if (kui != s_kenshiUi)
            {
                s_kenshiUi = kui;
                s_uiForce = false;   // F7 really pressed (or the flag moved): follow Kenshi's interface again
                static int n_vis = 0;
                if (s_win && Guard(&F7Inner, "F7") && s_open && ++n_vis <= 20)
                { char b[120]; _snprintf_s(b, sizeof(b), _TRUNCATE, "Kenshi's interface %s - window %s (count %d)", kui ? "shown" : "hidden (F7)", kui ? "shown" : "hidden", n_vis); Log(b); }
            }
        }
        if (!UiOn()) return;
        const unsigned long long now = GetTickCount64();
        if (!s_open)
        {
            ReadTinyIni();
            if (!s_minimized) return;
            // minimized (also after a restart: Minimized=1 in LEAF.ini): keep the small button alive, then drag / wheel
            if (now - s_lastCheck > 1000)
            {
                s_lastCheck = now;
                if (!Guard(&CheckAliveInner, "lookup")) return;
                if (!s_win && gui && now - s_lastBuildTry > 2000)
                {
                    s_lastBuildTry = now;
                    if (!Guard(&Build, "build") || !s_win) return;
                    Log("small LEAF button restored (Minimized=1 in LEAF.ini)");
                }
                if (s_mini) Guard(&F7Inner, "show small button");
            }
            if (s_mini) Guard(&MiniTickInner, "small button");
            return;
        }
        if (now - s_lastCheck > 1000) { s_lastCheck = now; if (!Guard(&CheckAliveInner, "lookup") || !s_win) return; }
        Guard(&TickInner, "animate");
    }

    void Window_Hide()
    {
        if (s_broken || !s_open) return;
        Guard(&HideInner, "hide");
    }

    void Window_Refresh()
    {
        if (s_broken || !s_win) return;
        Guard(&RefreshInner, "refresh");
    }
}

#else   // other toolsets: no MyGUI (Kenshi's std::string layout is VS2010)
namespace leaf
{
    bool Window_Toggle() { return false; }
    bool Window_KeyboardBusy(char*, int) { return false; }
    void Window_Tick() {}
    void Window_Hide() {}
    void Window_Refresh() {}
}
#endif
