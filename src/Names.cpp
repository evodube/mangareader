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

#include "Names.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace mr::names
{
	using namespace std::literals;

	namespace
	{
		bool IsDigit(char c) { return c >= '0' && c <= '9'; }
		bool IsAlnum(char c) { return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
		char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

		std::string LowerCopy(std::string_view a_s)
		{
			std::string out(a_s);
			for (auto& c : out) {
				c = Lower(c);
			}
			return out;
		}

		std::string_view Trim(std::string_view a_s)
		{
			while (!a_s.empty() && (a_s.front() == ' ' || a_s.front() == '\t' || a_s.front() == '-' || a_s.front() == '_')) {
				a_s.remove_prefix(1);
			}
			while (!a_s.empty() && (a_s.back() == ' ' || a_s.back() == '\t' || a_s.back() == '-' || a_s.back() == '_' || a_s.back() == ',' || a_s.back() == ':')) {
				a_s.remove_suffix(1);
			}
			return a_s;
		}

		// "[Book] Name", "(Misc) Name", "{Manga} Name", "|Book| Name": an item sorter's tag in front
		std::string_view StripTag(std::string_view a_s)
		{
			a_s = Trim(a_s);
			for (int guard = 0; guard < 3 && !a_s.empty(); ++guard) {
				char close = 0;
				switch (a_s.front()) {
				case '[': close = ']'; break;
				case '(': close = ')'; break;
				case '{': close = '}'; break;
				case '|': close = '|'; break;
				default: return a_s;
				}
				const auto end = a_s.find(close, 1);
				if (end == std::string_view::npos || end > 24) {
					return a_s;
				}
				a_s = Trim(a_s.substr(end + 1));
			}
			return a_s;
		}

		struct Number
		{
			std::size_t start = 0, end = 0;
			int         value = 0;
		};

		std::vector<Number> Numbers(std::string_view a_s)
		{
			std::vector<Number> out;
			for (std::size_t i = 0; i < a_s.size();) {
				if (!IsDigit(a_s[i])) {
					++i;
					continue;
				}
				Number n{ i, i, 0 };
				long long v = 0;
				while (i < a_s.size() && IsDigit(a_s[i])) {
					v = (std::min)(v * 10 + (a_s[i] - '0'), 1000000000LL);
					++i;
				}
				n.end = i;
				n.value = static_cast<int>(v);
				out.push_back(n);
			}
			return out;
		}

		// "vol", "vol.", "volume", "v" right before position a_at (spaces, dots, dashes, underscores, '#' in between)
		bool VolumeWordBefore(std::string_view a_lower, std::size_t a_at, std::size_t* a_wordStart = nullptr)
		{
			std::size_t i = a_at;
			while (i > 0 && (a_lower[i - 1] == ' ' || a_lower[i - 1] == '.' || a_lower[i - 1] == '_' || a_lower[i - 1] == '-' || a_lower[i - 1] == '#')) {
				--i;
			}
			for (const std::string_view word : { "volume"sv, "vol"sv, "v"sv, "tome"sv, "band"sv }) {
				if (i >= word.size() && a_lower.substr(i - word.size(), word.size()) == word) {
					const std::size_t start = i - word.size();
					if (start == 0 || !IsAlnum(a_lower[start - 1])) {
						if (a_wordStart) {
							*a_wordStart = start;
						}
						return true;
					}
				}
			}
			return false;
		}

	}

	std::optional<BookName> ParseBookName(std::string_view a_name)
	{
		const std::string_view name = Trim(StripTag(a_name));
		const std::string      lower = LowerCopy(name);
		const auto             nums = Numbers(lower);
		// the last number that has a volume word in front of it
		for (auto it = nums.rbegin(); it != nums.rend(); ++it) {
			std::size_t wordStart = 0;
			if (!VolumeWordBefore(lower, it->start, &wordStart)) {
				continue;
			}
			const auto series = Trim(name.substr(0, wordStart));
			if (series.empty() || it->value <= 0) {
				return std::nullopt;
			}
			BookName b{ std::string(series), it->value, 0, std::string(name.substr(it->start, it->end - it->start)) };
			// "Vol. 1-2": two volumes in one book
			std::size_t k = it->end;
			while (k < lower.size() && lower[k] == ' ') {
				++k;
			}
			for (const auto& n : nums) {
				if (n.start > it->end && n.start <= k + 3 && k < lower.size() && lower[k] == '-' && n.value > it->value) {
					b.volumeTo = n.value;
					b.label = std::string(name.substr(it->start, n.end - it->start));
					break;
				}
			}
			return b;
		}
		return std::nullopt;
	}

	std::string Key(std::string_view a_series)
	{
		std::string out;
		out.reserve(a_series.size());
		int depth = 0;  // "[Digital]", "(2019)", "{Group}": not part of the name
		for (const char c : a_series) {
			if (c == '[' || c == '(' || c == '{') {
				++depth;
			} else if ((c == ']' || c == ')' || c == '}') && depth > 0) {
				--depth;
			} else if (depth > 0) {
				continue;
			} else if (IsAlnum(c)) {
				out += Lower(c);
			} else if (static_cast<unsigned char>(c) >= 0x80) {
				out += c;  // letters outside English (UTF-8 bytes): kept as they are
			}
		}
		if (out.empty() && !a_series.empty()) {  // the whole name in brackets: use it anyway
			for (const char c : a_series) {
				if (IsAlnum(c)) {
					out += Lower(c);
				}
			}
		}
		return out;
	}

	std::optional<int> VolumeFromFileName(std::string_view a_stem, std::string_view a_series)
	{
		std::string lower = LowerCopy(a_stem);
		// the series' own name out first ("Overlord 2 v05" -> " v05"), letters and digits compared loosely
		if (const auto key = Key(a_series); !key.empty()) {
			std::string squeezed;
			std::vector<std::size_t> at;  // where each squeezed char came from
			for (std::size_t i = 0; i < lower.size(); ++i) {
				if (IsAlnum(lower[i]) || static_cast<unsigned char>(lower[i]) >= 0x80) {
					squeezed += lower[i];
					at.push_back(i);
				}
			}
			if (const auto found = squeezed.find(key); found != std::string::npos) {
				const std::size_t from = at[found];
				const std::size_t to = at[found + key.size() - 1] + 1;
				lower.replace(from, to - from, std::string(to - from, ' '));
			}
		}
		const auto nums = Numbers(lower);
		if (nums.empty()) {
			return std::nullopt;
		}
		// which characters are inside [ ], ( ) or { } ("[1r0n]", "(2019)", "(Digital)")
		std::vector<bool> bracketed(lower.size(), false);
		{
			int depth = 0;
			for (std::size_t i = 0; i < lower.size(); ++i) {
				const char c = lower[i];
				if (c == '[' || c == '(' || c == '{') {
					++depth;
				} else if ((c == ']' || c == ')' || c == '}') && depth > 0) {
					--depth;
				} else {
					bracketed[i] = depth > 0;
				}
			}
		}
		// 1. "v01", "vol. 1", "vol 1", "volume 1"... outside brackets: the first one
		// 2. the same inside brackets ("Frieren (v01)")
		for (const bool inside : { false, true }) {
			for (const auto& n : nums) {
				if (bracketed[n.start] == inside && n.value > 0 && VolumeWordBefore(lower, n.start)) {
					return n.value;
				}
			}
		}
		// 3. no volume word: the last plain number outside brackets that isn't a year ("07", "100 Girlfriends 05")
		for (auto it = nums.rbegin(); it != nums.rend(); ++it) {
			const bool year = it->end - it->start == 4 && it->value >= 1900 && it->value <= 2100;
			if (!bracketed[it->start] && !year && it->value > 0 && it->value < 1000) {
				return it->value;
			}
		}
		return std::nullopt;
	}

	bool NaturalLess(std::string_view a, std::string_view b)
	{
		std::size_t i = 0, j = 0;
		while (i < a.size() && j < b.size()) {
			if (IsDigit(a[i]) && IsDigit(b[j])) {
				std::size_t i2 = i, j2 = j;
				while (i2 < a.size() && a[i2] == '0') {
					++i2;
				}
				while (j2 < b.size() && b[j2] == '0') {
					++j2;
				}
				std::size_t ie = i2, je = j2;
				while (ie < a.size() && IsDigit(a[ie])) {
					++ie;
				}
				while (je < b.size() && IsDigit(b[je])) {
					++je;
				}
				if (ie - i2 != je - j2) {
					return ie - i2 < je - j2;
				}
				const int cmp = a.substr(i2, ie - i2).compare(b.substr(j2, je - j2));
				if (cmp != 0) {
					return cmp < 0;
				}
				i = ie;
				j = je;
				continue;
			}
			const char ca = Lower(a[i]), cb = Lower(b[j]);
			if (ca != cb) {
				// a folder's pages before the next folder: '/' sorts first
				if (ca == '/' || ca == '\\') {
					return true;
				}
				if (cb == '/' || cb == '\\') {
					return false;
				}
				return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb);
			}
			++i;
			++j;
		}
		return a.size() - i < b.size() - j;
	}

	bool IsPicture(std::string_view a_path)
	{
		const auto dot = a_path.rfind('.');
		if (dot == std::string_view::npos) {
			return false;
		}
		const std::string ext = LowerCopy(a_path.substr(dot + 1));
		return ext == "jpg" || ext == "jpeg" || ext == "jpe" || ext == "png" || ext == "webp" || ext == "gif" || ext == "bmp" || ext == "tif" || ext == "tiff";
	}

	bool IsJunk(std::string_view a_path)
	{
		const std::string lower = LowerCopy(a_path);
		if (lower.find("__macosx") != std::string::npos) {
			return true;
		}
		const auto        slash = lower.find_last_of("/\\");
		const std::string file = slash == std::string::npos ? lower : lower.substr(slash + 1);
		return file.empty() || file.front() == '.' || file == "thumbs.db" || file == "desktop.ini";
	}
}
