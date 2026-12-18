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

// Pictures to pixels, with Windows' own decoders (WIC): JPEG, PNG, GIF, BMP, TIFF, and WEBP (built into Windows 10
// and 11). Compiled without the precompiled header (it needs the real Windows headers). Call from one thread that has
// called Decode::ThreadInit.

#include <cstdint>
#include <string>
#include <vector>

namespace Decode
{
	struct Image
	{
		int                       w = 0, h = 0;      // the pixels below
		int                       fullW = 0, fullH = 0;  // the picture's own size
		std::vector<std::uint8_t> rgba;              // w * h * 4, straight alpha
	};

	bool ThreadInit();  // COM + the WIC factory for this thread
	void ThreadShutdown();

	// Just the picture's size (reads the header only)
	bool Size(const std::uint8_t* a_data, std::size_t a_size, int& a_w, int& a_h);

	// The picture, made smaller to fit a_maxW x a_maxH (never larger than it is; 0 = no limit) with a good filter.
	// a_crop (optional): just this part of it, as { left, top, right, bottom } from 0 to 1. JPEG, PNG... and DDS
	// (BC1-BC3, Windows' own DDS decoder) all work.
	bool Pixels(const std::uint8_t* a_data, std::size_t a_size, int a_maxW, int a_maxH, Image& a_out, std::string& a_error, const float* a_crop = nullptr);
}
