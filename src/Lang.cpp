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

#include "Lang.h"

#include "LangFile.h"

namespace mr::lang
{
	namespace
	{
		const Lines& English()
		{
			static const Lines lines{
#define LINE(key, text) { key, text },
#include "Strings.inc"
#undef LINE
			};
			return lines;
		}

		Lines g_lines = English();  // written once, in Load, before anything is drawn

		std::string Lower(std::string a_s)
		{
			for (auto& c : a_s) {
				if (c >= 'A' && c <= 'Z') {
					c = static_cast<char>(c - 'A' + 'a');
				}
			}
			return a_s;
		}

		std::string GameLanguage()
		{
			auto* setting = RE::GetINISetting("sLanguage:General"sv);
			if (setting && setting->GetType() == RE::Setting::SETTING_TYPE::kString && !setting->GetString().empty()) {
				return Lower(std::string(setting->GetString()));
			}
			return "en";
		}

		std::wstring Widen(const std::string& a_s)
		{
			if (a_s.empty()) {
				return {};
			}
			const int    len = ::MultiByteToWideChar(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), nullptr, 0);
			std::wstring out(static_cast<std::size_t>(len), L'\0');
			::MultiByteToWideChar(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), out.data(), len);
			return out;
		}
	}

	void Load(const std::string& a_forced)
	{
		const auto language = a_forced.empty() ? GameLanguage() : Lower(a_forced);
		const auto path = std::filesystem::path(L"Data\\F4SE\\Plugins\\MangaReader\\Lang") / Widen(language + ".json");
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			spdlog::info("Lang: {} (no {}.json: English)", language, language);
			return;
		}
		const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		Lines             read;
		std::string       error;
		if (!Parse(bytes, read, error)) {
			spdlog::warn("Lang: {}.json, {}", language, error);
		}
		std::size_t used = 0;
		for (auto& [key, text] : read) {
			if (auto it = g_lines.find(key); it != g_lines.end() && !text.empty()) {
				it->second = text;
				++used;
			}
		}
		spdlog::info("Lang: {}.json, {} of {} lines", language, used, g_lines.size());
	}

	const char* T(std::string_view a_key)
	{
		if (const auto it = g_lines.find(a_key); it != g_lines.end()) {
			return it->second.c_str();
		}
		return "?";
	}

	std::string AllText()
	{
		std::string out;
		for (const auto& [key, text] : g_lines) {
			out += text;
			out += '\n';
		}
		return out;
	}

	std::string F(std::string_view a_key, std::initializer_list<Arg> a_args)
	{
		const std::string_view text = T(a_key);
		std::string            out;
		for (std::size_t i = 0; i < text.size();) {
			const auto end = text[i] == '{' ? text.find('}', i) : std::string_view::npos;
			if (end != std::string_view::npos) {
				const auto name = text.substr(i + 1, end - i - 1);
				const auto arg = std::ranges::find(a_args, name, &Arg::first);
				if (arg != a_args.end()) {
					out += arg->second;
					i = end + 1;
					continue;
				}
			}
			out += text[i++];
		}
		return out;
	}
}
