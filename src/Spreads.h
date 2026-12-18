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

// Which pages share the screen. No game code in here (tests/ runs it).
//  - single-page mode: one page at a time
//  - two-page mode: the cover alone, then facing pages in pairs, like a printed book. A wide page (a double-page
//    picture already joined into one file) is always alone. "Shift" moves the pairing on by one page, for volumes
//    where a blank or missing page puts every pair off by one.

#include <cstdint>
#include <vector>

namespace mr
{
	struct Spread
	{
		int first = 0;    // the page read first
		int second = -1;  // the one read after it, on the same screen (-1: alone)
	};

	// a_wide: per page, 1 = wider than tall, 0 = not, -1 = not known yet (counts as not wide)
	inline std::vector<Spread> BuildSpreads(const std::vector<std::int8_t>& a_wide, bool a_twoPage, bool a_shift)
	{
		std::vector<Spread> out;
		const int           n = static_cast<int>(a_wide.size());
		const auto          wide = [&](int i) { return a_wide[static_cast<std::size_t>(i)] == 1; };
		for (int i = 0; i < n;) {
			const bool alone = !a_twoPage || i == 0 || (a_shift && i == 1) || wide(i) || i + 1 >= n || wide(i + 1);
			if (alone) {
				out.push_back({ i, -1 });
				i += 1;
			} else {
				out.push_back({ i, i + 1 });
				i += 2;
			}
		}
		return out;
	}

	// The spread that shows a_page (0 if there are none)
	inline int SpreadOf(const std::vector<Spread>& a_spreads, int a_page)
	{
		for (int s = 0; s < static_cast<int>(a_spreads.size()); ++s) {
			if (a_spreads[s].first == a_page || a_spreads[s].second == a_page) {
				return s;
			}
		}
		return 0;
	}
}
