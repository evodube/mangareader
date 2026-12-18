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

// Names: how a book in the game and a file on disk are matched up. No game code in here (tests/ runs it).

#include <optional>
#include <string>
#include <string_view>

namespace mr::names
{
	struct BookName
	{
		std::string series;  // "Frieren Beyond Journey's End"
		int         volume = 0;
		int         volumeTo = 0;  // a book with two volumes in it: "Vol. 1-2" is 1 to 2 (0: just one)
		std::string label;         // the volume as the book writes it: "01", "1-2"
	};

	// A book's name in the game: "Frieren Beyond Journey's End Vol. 01". Also "Volume 1", "Vol 1", "v01", and with an
	// item sorter's tag in front ("[Book] ...", "(Misc) ...", "{Manga} ..."). Nothing if there's no volume number.
	std::optional<BookName> ParseBookName(std::string_view a_name);

	// The same series however it's written: lower case, letters and digits only.
	// "Frieren: Beyond Journey's End" == "FrierenBeyondJourneysEnd" == "frieren beyond journeys end"
	std::string Key(std::string_view a_series);

	// Which volume a file or folder holds, from its name: "Vol 01.cbz", "Frieren v3.cbz", "Volume 12", "07.cbz".
	// a_series (optional) is taken out of the name first, so a series with a number in it ("Overlord 2") doesn't count.
	std::optional<int> VolumeFromFileName(std::string_view a_stem, std::string_view a_series = {});

	// Page order: "page2.jpg" before "page10.jpg", case doesn't matter
	bool NaturalLess(std::string_view a_lhs, std::string_view a_rhs);

	// Is this a picture the reader shows (jpg, jpeg, png, webp, gif, bmp, tif, tiff)?
	bool IsPicture(std::string_view a_path);

	// Files that come along in archives but aren't pages: Mac OS folders, hidden files, thumbs.db...
	bool IsJunk(std::string_view a_path);
}
