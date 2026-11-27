// LeafWindow.h - LEAF's own settings window (MyGUI), with the animated Beep preview. Author: PZA. Licence: GPLv3 or later.
#pragma once

namespace leaf
{
    bool Window_Toggle();      // Shift+O (HotkeyModifier + HotkeyReload): open (re-reading LEAF.ini) or close; false if the window can't be used
    // true while a Kenshi text box (any MyGUI widget) has the keyboard, so hotkeys must not fire while typing; name = that widget
    bool Window_KeyboardBusy(char* name, int nameLen);
    void Window_Tick();        // every frame: animate the preview while the window is open
    void Window_Hide();        // while a save loads
    void Window_Refresh();     // after LEAF.ini changed (hotkeys): update the buttons
}
