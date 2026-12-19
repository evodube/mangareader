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

// Every text the player sees, in their language: Data\F4SE\Plugins\MangaReader\Lang\<language>.json (English built
// in, from Strings.inc). See TRANSLATING.txt next to en.json.

namespace mr::lang
{
	// After the game's data has loaded (sLanguage). a_forced: MangaReader.ini's sLanguage, empty = the game's.
	void Load(const std::string& a_forced);

	[[nodiscard]] const char* T(std::string_view a_key);  // stays valid for the session

	// Every line in the loaded language, run together (for working out which letters the fonts need)
	[[nodiscard]] std::string AllText();

	using Arg = std::pair<std::string_view, std::string>;
	[[nodiscard]] std::string F(std::string_view a_key, std::initializer_list<Arg> a_args);
}

namespace mr
{
	using lang::F;
	using lang::T;
}
