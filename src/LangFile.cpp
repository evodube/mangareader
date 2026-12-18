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

#include "LangFile.h"

#include <cstdint>

namespace mr::lang
{
	namespace
	{
		void PutUtf8(std::string& a_out, std::uint32_t a_c)
		{
			if (a_c < 0x80) {
				a_out += static_cast<char>(a_c);
			} else if (a_c < 0x800) {
				a_out += static_cast<char>(0xC0 | (a_c >> 6));
				a_out += static_cast<char>(0x80 | (a_c & 0x3F));
			} else if (a_c < 0x10000) {
				a_out += static_cast<char>(0xE0 | (a_c >> 12));
				a_out += static_cast<char>(0x80 | ((a_c >> 6) & 0x3F));
				a_out += static_cast<char>(0x80 | (a_c & 0x3F));
			} else {
				a_out += static_cast<char>(0xF0 | (a_c >> 18));
				a_out += static_cast<char>(0x80 | ((a_c >> 12) & 0x3F));
				a_out += static_cast<char>(0x80 | ((a_c >> 6) & 0x3F));
				a_out += static_cast<char>(0x80 | (a_c & 0x3F));
			}
		}

		std::string FromUtf16(std::string_view a_b)
		{
			std::string out;
			const auto  unit = [&](std::size_t a_i) {
                return static_cast<std::uint32_t>(static_cast<unsigned char>(a_b[a_i]) | (static_cast<unsigned char>(a_b[a_i + 1]) << 8));
			};
			for (std::size_t i = 0; i + 1 < a_b.size(); i += 2) {
				auto c = unit(i);
				if (c >= 0xD800 && c < 0xDC00 && i + 3 < a_b.size()) {
					c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
					i += 2;
				}
				PutUtf8(out, c);
			}
			return out;
		}
	}

	bool Parse(std::string_view a_bytes, Lines& a_out, std::string& a_error)
	{
		std::string text;
		if (a_bytes.size() >= 2 && a_bytes[0] == '\xFF' && a_bytes[1] == '\xFE') {
			text = FromUtf16(a_bytes.substr(2));
		} else {
			text = a_bytes.starts_with("\xEF\xBB\xBF") ? a_bytes.substr(3) : a_bytes;
		}

		std::size_t i = 0;
		int         line = 1;
		const auto  fail = [&](const char* a_what) {
            a_error = "line " + std::to_string(line) + ": " + a_what;
            return false;
		};
		const auto skip = [&]() {
			for (; i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n'); ++i) {
				line += text[i] == '\n';
			}
		};
		const auto read = [&](std::string& a_s) {
			if (i >= text.size() || text[i] != '"') {
				return false;
			}
			for (++i; i < text.size() && text[i] != '"'; ++i) {
				if (text[i] == '\n') {
					return false;
				}
				if (text[i] != '\\') {
					a_s += text[i];
					continue;
				}
				if (++i >= text.size()) {
					return false;
				}
				switch (text[i]) {
				case 'n': a_s += '\n'; break;
				case 't': a_s += '\t'; break;
				case 'r': break;
				case 'u':
					{
						const auto four = [&](std::uint32_t& a_c) {
							a_c = 0;
							for (int k = 0; k < 4; ++k) {
								if (++i >= text.size()) {
									return false;
								}
								const char c = text[i];
								const int  d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
								if (d < 0) {
									return false;
								}
								a_c = a_c * 16 + static_cast<std::uint32_t>(d);
							}
							return true;
						};
						std::uint32_t c = 0, low = 0;
						if (!four(c)) {
							return false;
						}
						if (c >= 0xD800 && c < 0xDC00 && i + 2 < text.size() && text[i + 1] == '\\' && text[i + 2] == 'u') {
							i += 2;
							if (!four(low)) {
								return false;
							}
							c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
						}
						PutUtf8(a_s, c);
						break;
					}
				default: a_s += text[i];
				}
			}
			return i++ < text.size();
		};

		skip();
		if (i >= text.size() || text[i++] != '{') {
			return fail("the file should start with {");
		}
		for (skip(); i < text.size() && text[i] != '}'; skip()) {
			std::string key, value;
			if (!read(key)) {
				return fail("expected a key in quotes (is a comma or quote missing?)");
			}
			skip();
			if (i >= text.size() || text[i++] != ':') {
				return fail("expected : after the key");
			}
			skip();
			if (!read(value)) {
				return fail("expected the text in quotes");
			}
			a_out.insert_or_assign(std::move(key), std::move(value));
			skip();
			if (i < text.size() && text[i] == ',') {
				++i;
			} else if (i >= text.size() || text[i] != '}') {
				return fail("expected a comma at the end of the line before");
			}
		}
		return i < text.size() ? true : fail("the file should end with }");
	}
}
