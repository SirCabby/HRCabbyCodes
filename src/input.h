#pragma once

#include <windows.h>

// The input guard. The game's menus take the mouse's motion and buttons from the
// window's messages and where the pointer is from GetCursorPos; the camera turns
// by Raw Input; some keys are read with GetAsyncKeyState/GetKeyState. While the
// panel is using the mouse (the pointer is over it, or one of its dialogs is
// open) or the keyboard (a text field has focus), the window procedure
// (overlay.cpp) keeps those messages from the game; the exe's GetCursorPos
// import, hooked here, tells the game the pointer is still where it last saw it,
// so its menus do not follow the pointer across the panel; and the exe's two
// key-state imports read the mouse buttons as up while the panel has the mouse,
// and every key while a text field has focus - except Escape, which always
// reaches the pause menu.
//
// And the game does not take the pointer from a hand that is moving it to the
// panel: a SetCursorPos of the game's while the panel is up at the pause menu is
// answered as done and not made when the mouse has moved within the last moment.
// The others are the game's: with a gamepad it puts the pointer on whatever its
// menu has selected. In play every move stays the game's.
namespace hrcc::input {

void install();    // from DllMain: the exe's GetAsyncKeyState/GetKeyState/GetCursorPos/SetCursorPos imports
void uninstall();

// For the window procedure: the pointer has been seen at this place of the
// screen (WM_MOUSEMOVE) - by the mouse, unless the game has just put it there.
void pointer_seen(int x, int y);

// The game's moves of the pointer since the last call, and how many of them were
// left undone (for the log's pointer lines).
void take_moves(long* moved, long* held);

// For the window procedure: a WM_INPUT message's device (RIM_TYPEMOUSE,
// RIM_TYPEKEYBOARD, ...), or -1.
int raw_input_type(LPARAM lp);

}  // namespace hrcc::input
