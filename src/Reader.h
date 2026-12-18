// Manga Reader - read your manga in Fallout 4
// Copyright (C) 2026 evodube
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Additional permissions: the Modding Exception and the GPL-3.0 Linking
// Exception from CommonLibF4 apply (see EXCEPTIONS.txt).
// Source code: https://github.com/evodube/MangaReader

#pragma once

struct IDXGISwapChain;

namespace Reader
{
	struct DebugSwitches
	{
		bool hookPresent = true;    // [Debug] bHookPresent
		bool blockInput = true;     // [Debug] bBlockInput: while reading, the game and other mods get no keys
		bool logInput = false;      // [Debug] bLogInput
		bool lowLevelHooks = true;  // [Debug] bLowLevelHooks: keys/mouse from Windows' low-level hooks (else DirectInput only)
	};

	void                 LoadSettings();  // plugin load
	const DebugSwitches& GetDebugSwitches();
	bool                 InstallInput();   // plugin load: keyboard and mouse
	void                 OnDataLoaded();   // the book listener, translations, the loader thread, the first library scan
	void                 OnGameLoaded();   // a save was loaded / new game
	void                 OnPresent(IDXGISwapChain* a_swapChain);  // render thread, inside Present
	int                  SehFilter(EXCEPTION_POINTERS* a_info, const char* a_where);
}
