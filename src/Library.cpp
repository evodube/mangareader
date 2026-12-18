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

#include "Library.h"

#include "Names.h"

#include <algorithm>
#include <fstream>
#include <sstream>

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

		std::string LowerExt(const fs::path& a_path)
		{
			std::string e = Utf8(a_path.extension());
			for (auto& c : e) {
				if (c >= 'A' && c <= 'Z') {
					c = static_cast<char>(c - 'A' + 'a');
				}
			}
			return e;
		}

		bool FolderHasPictures(const fs::path& a_dir)
		{
			std::error_code ec;
			for (fs::recursive_directory_iterator it(a_dir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
				if (ec) {
					return false;
				}
				if (it->is_regular_file(ec) && names::IsPicture(Utf8(it->path().filename())) && !names::IsJunk(Utf8(it->path().filename()))) {
					return true;
				}
			}
			return false;
		}
	}

	Library Library::Scan(const fs::path& a_root)
	{
		Library         lib;
		std::error_code ec;
		if (!fs::is_directory(a_root, ec)) {
			lib.problems.push_back("the folder " + Utf8(a_root) + " doesn't exist");
			return lib;
		}
		for (fs::directory_iterator s(a_root, fs::directory_options::skip_permission_denied, ec), send; s != send; s.increment(ec)) {
			if (ec) {
				break;
			}
			if (!s->is_directory(ec)) {
				const auto ext = LowerExt(s->path());
				if (ext == ".cbz" || ext == ".zip" || ext == ".cbr" || ext == ".rar") {
					lib.problems.push_back(Utf8(s->path().filename()) + ": put it in a folder named after its series (Data\\MangaReader\\<Series>\\)");
				}
				continue;
			}
			const std::string series = Utf8(s->path().filename());
			const std::string key = names::Key(series);
			if (key.empty()) {
				continue;
			}
			std::vector<fs::path> entries;
			for (fs::directory_iterator v(s->path(), fs::directory_options::skip_permission_denied, ec), vend; v != vend; v.increment(ec)) {
				if (ec) {
					break;
				}
				entries.push_back(v->path());
			}
			std::ranges::sort(entries, [](const fs::path& a, const fs::path& b) { return names::NaturalLess(Utf8(a.filename()), Utf8(b.filename())); });
			bool loosePictures = false;
			for (const auto& p : entries) {
				const std::string file = Utf8(p.filename());
				if (names::IsJunk(file)) {
					continue;
				}
				const bool dir = fs::is_directory(p, ec);
				const auto ext = LowerExt(p);
				if (!dir) {
					if (ext == ".cbr" || ext == ".rar" || ext == ".cb7" || ext == ".7z") {
						lib.problems.push_back(series + "/" + file + ": only CBZ (zip) is supported - repack it as .cbz");
						continue;
					}
					if (names::IsPicture(file)) {
						loosePictures = true;
						continue;
					}
					if (ext != ".cbz" && ext != ".zip") {
						continue;
					}
				} else if (!FolderHasPictures(p)) {
					continue;
				}
				const std::string stem = dir ? file : Utf8(p.stem());
				const auto        number = names::VolumeFromFileName(stem, series);
				if (!number) {
					lib.problems.push_back(series + "/" + file + ": no volume number in the name (e.g. \"Vol 01.cbz\")");
					continue;
				}
				const auto clash = std::ranges::find_if(lib.volumes, [&](const Volume& o) { return o.seriesKey == key && o.number == *number; });
				if (clash != lib.volumes.end()) {
					lib.problems.push_back(series + "/" + file + ": volume " + std::to_string(*number) + " is already " + Utf8(clash->path.filename()));
					continue;
				}
				lib.volumes.push_back({ series, key, *number, p, series + "/" + file });
			}
			if (loosePictures) {
				lib.problems.push_back(series + ": pictures straight in the series folder are skipped - put each volume in a .cbz or its own folder");
			}
		}
		std::ranges::sort(lib.volumes, [](const Volume& a, const Volume& b) {
			if (a.seriesKey != b.seriesKey) {
				return names::NaturalLess(a.series, b.series);
			}
			return a.number < b.number;
		});
		return lib;
	}

	const Volume* Library::Find(std::string_view a_series, int a_number) const
	{
		const std::string key = names::Key(a_series);
		for (const auto& v : volumes) {
			if (v.seriesKey == key && v.number == a_number) {
				return &v;
			}
		}
		return nullptr;
	}

	const Volume* Library::FindById(std::string_view a_id) const
	{
		for (const auto& v : volumes) {
			if (v.id == a_id) {
				return &v;
			}
		}
		return nullptr;
	}

	// ==================================================================== Progress
	void Progress::Load(const fs::path& a_file)
	{
		_entries.clear();
		std::ifstream in(a_file, std::ios::binary);
		std::string   line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			const auto tab = line.find('\t');
			if (tab == std::string::npos || line.starts_with('#')) {
				continue;
			}
			// "page/count[/done]<TAB>id"
			const std::string nums = line.substr(0, tab);
			Entry             e;
			try {
				const auto slash = nums.find('/');
				e.page = std::stoi(nums.substr(0, slash));
				if (slash != std::string::npos) {
					const auto slash2 = nums.find('/', slash + 1);
					e.count = std::stoi(nums.substr(slash + 1, slash2 == std::string::npos ? std::string::npos : slash2 - slash - 1));
					e.finished = slash2 != std::string::npos && nums.substr(slash2 + 1) == "done";
				}
			} catch (...) {
				continue;
			}
			_entries[line.substr(tab + 1)] = e;
		}
	}

	bool Progress::Save(const fs::path& a_file) const
	{
		std::error_code ec;
		fs::create_directories(a_file.parent_path(), ec);
		const auto    tmp = fs::path(a_file).concat(L".tmp");
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) {
				return false;
			}
			out << "# Manga Reader: where you stopped reading each volume (page/pages, then the file). Safe to delete.\n";
			for (const auto& [id, e] : _entries) {
				out << e.page << '/' << e.count << (e.finished ? "/done" : "") << '\t' << id << '\n';
			}
			if (!out) {
				return false;
			}
		}
		fs::rename(tmp, a_file, ec);
		return !ec;
	}

	int Progress::Get(const std::string& a_id) const
	{
		const auto it = _entries.find(a_id);
		return it == _entries.end() ? 0 : it->second.page;
	}

	int Progress::PageCount(const std::string& a_id) const
	{
		const auto it = _entries.find(a_id);
		return it == _entries.end() ? 0 : it->second.count;
	}

	void Progress::Set(const std::string& a_id, int a_page, int a_pageCount, bool a_finished)
	{
		_entries[a_id] = { (std::max)(0, a_page), (std::max)(0, a_pageCount), a_finished };
	}

	bool Progress::Finished(const std::string& a_id) const
	{
		const auto it = _entries.find(a_id);
		return it != _entries.end() && it->second.finished;
	}
}
