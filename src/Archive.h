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

// A volume's pages on disk: a .cbz / .zip file, or a folder of pictures. No game code in here (tests/ runs it).
// Not thread-safe: one Archive is used by one thread at a time.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace mr
{
	class Archive
	{
	public:
		virtual ~Archive() = default;

		// The pages in reading order. Null (and a_error) if it can't be opened or holds no pictures.
		static std::unique_ptr<Archive> Open(const std::filesystem::path& a_path, std::string& a_error);

		[[nodiscard]] std::size_t        PageCount() const { return _pages.size(); }
		[[nodiscard]] const std::string& PageName(std::size_t a_index) const { return _pages[a_index].name; }

		// The page's file, as stored (a JPEG, PNG, WEBP...). False if it can't be read.
		virtual bool Read(std::size_t a_index, std::vector<std::uint8_t>& a_out) = 0;

	protected:
		struct Page
		{
			std::string           name;   // inside the archive / folder, for sorting and the log
			std::uint32_t         index = 0;  // zip: entry number
			std::filesystem::path file;   // folder: the file
		};
		std::vector<Page> _pages;

		void SortPages();
	};
}
