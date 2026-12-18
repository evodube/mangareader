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

// A translation file: one flat JSON object, "key": "text". No game code in here (tests/ runs it).

#include <map>
#include <string>
#include <string_view>

namespace mr::lang
{
	using Lines = std::map<std::string, std::string, std::less<>>;

	// UTF-8 or Notepad's "Unicode" (UTF-16 LE). False and a_error ("line 12: ...") if the file has a typo; the lines
	// before it still count.
	bool Parse(std::string_view a_bytes, Lines& a_out, std::string& a_error);
}
