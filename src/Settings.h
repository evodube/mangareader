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

// Every setting: Data\F4SE\Plugins\MangaReader.ini, and a Manga Reader page in F4SE Menu Framework (if installed).
// Read and changed on the render thread only (the menu framework draws its page there too); the few values other
// threads need are copied into atomics.

namespace Settings
{
	struct Window
	{
		int sizePct = 80;  // how much of the screen's height the window takes (40-100)
		int textPct = 80;  // text and buttons (50-150)
		int posX = 50;     // where its middle sits, 0 = far left, 100 = far right
		int posY = 50;
		int dimPct = 60;   // how dark the game gets behind it
	};

	struct Data
	{
		Window reader{ 100, 50, 50, 50, 50 };  // the reader: the whole height, small text, half dim
		Window library;                        // the library: 80% of the height, text as designed
		int    accent = 0;  // 0 green, 1 amber, 2 cyan, 3 pink

		bool twoPages = true;
		bool rightToLeft = true;
		bool hideControls = false;  // the reader's bars hidden: only the manga and the eye that brings them back
		bool resetZoomOnTurn = true;

		bool showUnfound = true;     // the library shows a started series' volumes you haven't found yet (faded)
		bool readUncarried = false;  // ...and lets you read them

		int         libraryVk = 0x24;  // Home
		bool        openFromPipBoy = true;
		bool        allowInCombat = false;
		bool        controller = true;
		float       mouseSpeed = 1.0f;
		std::string language;

		// [Debug]
		bool hookPresent = true;
		bool blockInput = true;
		bool logInput = false;
		bool lowLevelHooks = true;
	};

	void  Load();  // plugin load
	Data& Get();
	void  Changed();  // save soon (the INI is written on a thread of our own)
	int   Version();  // goes up with every change: the reader redoes its fonts and keys when it sees a new one

	const char* IniPath();

	// The page in F4SE Menu Framework (no-op without it). After the game's data has loaded.
	void RegisterMenu();

	// The accent colour, 0xAABBGGRR as ImGui packs it
	std::uint32_t AccentColour(std::uint8_t a_alpha = 255);
}
