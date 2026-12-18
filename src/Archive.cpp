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

#include "Archive.h"

#include "Names.h"

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace mr
{
	namespace fs = std::filesystem;

	namespace
	{
		std::string Utf8(const fs::path& a_path)
		{
			const auto u8 = a_path.u8string();
			return std::string(u8.begin(), u8.end());
		}

		std::FILE* OpenRead(const fs::path& a_path)
		{
#ifdef _WIN32
			return ::_wfopen(a_path.c_str(), L"rb");  // Japanese (or any) letters in the path
#else
			return std::fopen(a_path.c_str(), "rb");
#endif
		}

		// ---------------------------------------------------------------- .cbz / .zip
		class ZipArchive final : public Archive
		{
		public:
			~ZipArchive() override
			{
				if (_open) {
					mz_zip_reader_end(&_zip);
				}
				if (_file) {
					std::fclose(_file);
				}
			}

			bool Init(const fs::path& a_path, std::string& a_error)
			{
				std::error_code ec;
				const auto      size = fs::file_size(a_path, ec);
				if (ec) {
					a_error = "can't read the file size";
					return false;
				}
				_file = OpenRead(a_path);
				if (!_file) {
					a_error = "can't open the file";
					return false;
				}
				mz_zip_zero_struct(&_zip);
				if (!mz_zip_reader_init_cfile(&_zip, _file, size, 0)) {
					a_error = std::string("not a zip file (") + mz_zip_get_error_string(mz_zip_get_last_error(&_zip)) + ") - CBR (RAR) isn't supported, only CBZ";
					return false;
				}
				_open = true;
				const mz_uint count = mz_zip_reader_get_num_files(&_zip);
				for (mz_uint i = 0; i < count; ++i) {
					if (mz_zip_reader_is_file_a_directory(&_zip, i)) {
						continue;
					}
					char name[1024]{};
					mz_zip_reader_get_filename(&_zip, i, name, sizeof name);
					if (names::IsJunk(name) || !names::IsPicture(name)) {
						continue;
					}
					mz_zip_archive_file_stat st{};
					if (!mz_zip_reader_file_stat(&_zip, i, &st) || st.m_uncomp_size == 0 || st.m_uncomp_size > 256ull * 1024 * 1024) {
						continue;
					}
					_pages.push_back({ name, i, {} });
				}
				SortPages();
				if (_pages.empty()) {
					a_error = "no pictures inside (JPG, PNG, WEBP, GIF, BMP or TIFF)";
					return false;
				}
				return true;
			}

			bool Read(std::size_t a_index, std::vector<std::uint8_t>& a_out) override
			{
				if (!_open || a_index >= _pages.size()) {
					return false;
				}
				mz_zip_archive_file_stat st{};
				if (!mz_zip_reader_file_stat(&_zip, _pages[a_index].index, &st)) {
					return false;
				}
				a_out.resize(static_cast<std::size_t>(st.m_uncomp_size));
				return mz_zip_reader_extract_to_mem(&_zip, _pages[a_index].index, a_out.data(), a_out.size(), 0) != 0;
			}

		private:
			mz_zip_archive _zip{};
			std::FILE*     _file = nullptr;
			bool           _open = false;
		};

		// ---------------------------------------------------------------- a folder of pictures
		class FolderArchive final : public Archive
		{
		public:
			bool Init(const fs::path& a_path, std::string& a_error)
			{
				std::error_code ec;
				for (fs::recursive_directory_iterator it(a_path, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
					if (ec) {
						break;
					}
					if (!it->is_regular_file(ec)) {
						continue;
					}
					const auto rel = Utf8(fs::relative(it->path(), a_path, ec));
					if (names::IsJunk(rel) || !names::IsPicture(rel)) {
						continue;
					}
					_pages.push_back({ rel, 0, it->path() });
				}
				SortPages();
				if (_pages.empty()) {
					a_error = "no pictures in the folder (JPG, PNG, WEBP, GIF, BMP or TIFF)";
					return false;
				}
				return true;
			}

			bool Read(std::size_t a_index, std::vector<std::uint8_t>& a_out) override
			{
				if (a_index >= _pages.size()) {
					return false;
				}
				std::ifstream in(_pages[a_index].file, std::ios::binary | std::ios::ate);
				if (!in) {
					return false;
				}
				const auto size = static_cast<std::size_t>(in.tellg());
				if (size == 0 || size > 256ull * 1024 * 1024) {
					return false;
				}
				a_out.resize(size);
				in.seekg(0);
				return static_cast<bool>(in.read(reinterpret_cast<char*>(a_out.data()), static_cast<std::streamsize>(size)));
			}
		};
	}

	void Archive::SortPages()
	{
		std::ranges::sort(_pages, [](const Page& a, const Page& b) { return names::NaturalLess(a.name, b.name); });
	}

	std::unique_ptr<Archive> Archive::Open(const fs::path& a_path, std::string& a_error)
	{
		std::error_code ec;
		if (fs::is_directory(a_path, ec)) {
			auto a = std::make_unique<FolderArchive>();
			if (!a->Init(a_path, a_error)) {
				return nullptr;
			}
			return a;
		}
		auto a = std::make_unique<ZipArchive>();
		if (!a->Init(a_path, a_error)) {
			return nullptr;
		}
		return a;
	}
}
