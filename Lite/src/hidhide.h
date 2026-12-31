// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// Hides the controller in use from other programs with the HidHide driver, when that is installed, and shows it
// again. Only what this program itself added to HidHide's lists is ever taken out of them. What it adds is written
// to the settings file first, so that the next start can undo it when this one did not come to its end.
// Everything here is called from the window's thread only.
#pragma once
#include <windows.h>

enum class HideState : unsigned char {
	Off,            // Nothing is hidden: switched off, or no controller is in use yet.
	NotInstalled,
	Hidden,
	Busy,           // HidHide's own window is open, which keeps everyone else out.
	Inverse,        // Its application list is turned around, and names the programs that may not see.
	OthersListed,   // It is switched off with other devices on its list, which switching it on would hide.
	NotFound,       // Which device the controller is could not be told for certain, or it is a virtual one.
	Failed,
};

// Undoes what an earlier run left behind. False when that could not be done yet.
bool hidhide_recover(const wchar_t* iniPath) noexcept;

// Hides the controller at this XInput place. Called again for another one, it hides that too.
HideState hidhide_hide(int slot) noexcept;

// Shows everything this program hid.
bool hidhide_show() noexcept;
