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

// The player's manga files: Data\MangaReader\<Series>\<volume>.cbz (or a folder of pictures per volume), and where
// they stopped reading each one. No game code in here (tests/ runs it).

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace mr
{
	struct Volume
	{
		std::string           series;     // the folder's name, as the player wrote it
		std::string           seriesKey;  // names::Key(series)
		int                   number = 0;
		std::filesystem::path path;       // the .cbz / folder
		std::string           id;         // "Series/Vol 01.cbz": the key for the progress file
	};

	struct Library
	{
		std::vector<Volume>      volumes;   // sorted by series, then number
		std::vector<std::string> problems;  // for the log: files that were skipped, and why

		// Data\MangaReader (a_root): every series folder in it
		static Library Scan(const std::filesystem::path& a_root);

		[[nodiscard]] const Volume* Find(std::string_view a_series, int a_number) const;
		[[nodiscard]] const Volume* FindById(std::string_view a_id) const;
	};

	// Where each volume was left: one line per volume, "page/pages[/done]<TAB>id". Pages count from 0.
	class Progress
	{
	public:
		void Load(const std::filesystem::path& a_file);
		bool Save(const std::filesystem::path& a_file) const;

		[[nodiscard]] int  Get(const std::string& a_id) const;  // 0 if never opened
		void               Set(const std::string& a_id, int a_page, int a_pageCount, bool a_finished);
		[[nodiscard]] bool Finished(const std::string& a_id) const;  // the last page has been on screen
		[[nodiscard]] int  PageCount(const std::string& a_id) const;  // 0 if never opened

	private:
		struct Entry
		{
			int  page = 0;
			int  count = 0;
			bool finished = false;
		};
		std::map<std::string, Entry, std::less<>> _entries;
	};
}
