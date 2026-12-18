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

#include "Settings.h"

#include <cfloat>

#include "F4SEMenuFramework.h"
#include "Lang.h"

namespace Settings
{
	namespace
	{
		using mr::T;

		Data              g_data;
		std::string       g_ini;
		std::atomic<int>  g_version{ 1 };
		std::atomic<bool> g_saving{ false };

		std::string ToUtf8(const std::wstring& a_s)
		{
			if (a_s.empty()) {
				return {};
			}
			const int   n = ::WideCharToMultiByte(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), nullptr, 0, nullptr, nullptr);
			std::string out(static_cast<std::size_t>(n), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), out.data(), n, nullptr, nullptr);
			return out;
		}

		int ReadInt(const char* a_sec, const char* a_key, int a_def, int a_min, int a_max)
		{
			return std::clamp(static_cast<int>(::GetPrivateProfileIntA(a_sec, a_key, a_def, g_ini.c_str())), a_min, a_max);
		}
		bool ReadBool(const char* a_sec, const char* a_key, bool a_def) { return ::GetPrivateProfileIntA(a_sec, a_key, a_def ? 1 : 0, g_ini.c_str()) != 0; }
		float ReadFloat(const char* a_sec, const char* a_key, float a_def, float a_min, float a_max)
		{
			char buf[64]{};
			::GetPrivateProfileStringA(a_sec, a_key, std::format("{}", a_def).c_str(), buf, sizeof buf, g_ini.c_str());
			const float v = static_cast<float>(std::atof(buf));
			return std::isfinite(v) ? std::clamp(v, a_min, a_max) : a_def;
		}

		// [Reader] and [Library] each have their own; an INI from 0.3.0 (one shared [Window]) gives both its values
		void ReadWindow(const char* a_sec, Window& a_w)
		{
			const auto one = [&](const char* a_key, int a_def, int a_min, int a_max) {
				return ReadInt(a_sec, a_key, ReadInt("Window", a_key, a_def, a_min, a_max), a_min, a_max);
			};
			a_w.sizePct = one("iWindowSize", 80, 40, 100);
			a_w.textPct = one("iTextSize", 80, 50, 150);
			a_w.posX = one("iPositionX", 50, 0, 100);
			a_w.posY = one("iPositionY", 50, 0, 100);
			a_w.dimPct = one("iBackgroundDim", 60, 0, 100);
		}

		void Save(const Data& a_d)
		{
			const auto w = [](const char* a_sec, const char* a_key, const std::string& a_v) { ::WritePrivateProfileStringA(a_sec, a_key, a_v.c_str(), g_ini.c_str()); };
			const auto b = [](bool a_v) { return std::string(a_v ? "1" : "0"); };
			const auto win = [&](const char* a_sec, const Window& a_w) {
				w(a_sec, "iWindowSize", std::to_string(a_w.sizePct));
				w(a_sec, "iTextSize", std::to_string(a_w.textPct));
				w(a_sec, "iPositionX", std::to_string(a_w.posX));
				w(a_sec, "iPositionY", std::to_string(a_w.posY));
				w(a_sec, "iBackgroundDim", std::to_string(a_w.dimPct));
			};
			win("Reader", a_d.reader);
			win("Library", a_d.library);
			w("Reader", "bTwoPages", b(a_d.twoPages));
			w("Reader", "bRightToLeft", b(a_d.rightToLeft));
			w("Reader", "bResetZoomOnTurn", b(a_d.resetZoomOnTurn));
			w("Reader", "bHideControls", b(a_d.hideControls));
			w("Library", "bShowUnfound", b(a_d.showUnfound));
			w("Library", "bReadUncarried", b(a_d.readUncarried));
			w("Look", "iAccent", std::to_string(a_d.accent));
			w("General", "iLibraryKey", std::to_string(a_d.libraryVk));
			w("General", "bOpenFromPipBoy", b(a_d.openFromPipBoy));
			w("General", "bAllowInCombat", b(a_d.allowInCombat));
			w("General", "bController", b(a_d.controller));
			w("General", "fMouseSpeed", std::format("{:.2f}", a_d.mouseSpeed));
		}

		// ---------------------------------------------------------------- the F4SE Menu Framework page
		using namespace ImGuiMCP;

		bool  g_binding = false;
		bool  g_armed = false;

		std::string KeyName(int a_vk)
		{
			if (a_vk <= 0) {
				return T("menu.key.none");
			}
			UINT sc = ::MapVirtualKeyW(static_cast<UINT>(a_vk), MAPVK_VK_TO_VSC_EX);
			switch (a_vk) {
			case VK_PRIOR:
			case VK_NEXT:
			case VK_END:
			case VK_HOME:
			case VK_INSERT:
			case VK_DELETE:
			case VK_LEFT:
			case VK_RIGHT:
			case VK_UP:
			case VK_DOWN:
				sc |= 0xE000;
				break;
			default:
				break;
			}
			wchar_t    name[64]{};
			const LONG lparam = static_cast<LONG>(((sc & 0xFF) << 16) | ((sc & 0xFF00) ? (1 << 24) : 0));
			if (sc && ::GetKeyNameTextW(lparam, name, 64) > 0) {
				return ToUtf8(name);
			}
			return std::format("Key {}", a_vk);
		}

		void Tip(const char* a_text)
		{
			if (IsItemHovered()) {
				SetTooltip("%s", a_text);
			}
		}

		float Room()
		{
			ImVec2 v{};
			GetContentRegionAvail(&v);
			return v.x;
		}

		bool Slider(const char* a_key, int* a_v, int a_min, int a_max, const char* a_fmt = "%d%%")
		{
			SetNextItemWidth(Room() * 0.45f);
			SliderInt((std::string(T(a_key)) + "##" + a_key).c_str(), a_v, a_min, a_max, a_fmt);
			*a_v = std::clamp(*a_v, a_min, a_max);
			return IsItemDeactivatedAfterEdit();
		}

		bool Box(const char* a_key, bool* a_v, const char* a_tip = nullptr)
		{
			const bool c = Checkbox((std::string(T(a_key)) + "##" + a_key).c_str(), a_v);
			if (a_tip) {
				Tip(T(a_tip));
			}
			return c;
		}

		bool WindowSection(const char* a_title, Window& a_w, const char* a_id)
		{
			bool changed = false;
			SeparatorText(T(a_title));
			PushID(a_id);
			changed |= Slider("menu.size", &a_w.sizePct, 40, 100);
			Tip(T("menu.size.tip"));
			changed |= Slider("menu.text", &a_w.textPct, 50, 150);
			Tip(T("menu.text.tip"));
			changed |= Slider("menu.posx", &a_w.posX, 0, 100);
			changed |= Slider("menu.posy", &a_w.posY, 0, 100);
			changed |= Slider("menu.dim", &a_w.dimPct, 0, 100);
			Tip(T("menu.dim.tip"));
			PopID();
			return changed;
		}

		void __stdcall RenderPage()
		{
			auto& d = g_data;
			bool  changed = false;
			// live while dragging: the version goes up so an open reader follows along
			const Data before = d;

			TextWrapped("%s", T("menu.intro"));

			changed |= WindowSection("menu.reader", d.reader, "reader");
			changed |= Box("menu.twopages", &d.twoPages);
			changed |= Box("menu.rtl", &d.rightToLeft, "menu.rtl.tip");
			changed |= Box("menu.resetzoom", &d.resetZoomOnTurn);
			changed |= Box("menu.hide", &d.hideControls, "menu.hide.tip");

			changed |= WindowSection("menu.library", d.library, "library");
			changed |= Box("menu.unfound", &d.showUnfound, "menu.unfound.tip");
			changed |= Box("menu.uncarried", &d.readUncarried, "menu.uncarried.tip");

			SeparatorText(T("menu.look"));
			{
				const char* items[] = { T("menu.accent.green"), T("menu.accent.amber"), T("menu.accent.cyan"), T("menu.accent.pink") };
				SetNextItemWidth(Room() * 0.45f);
				changed |= Combo((std::string(T("menu.accent")) + "##accent").c_str(), &d.accent, items, 4);
				d.accent = std::clamp(d.accent, 0, 3);
			}

			SeparatorText(T("menu.controls"));
			{
				TextUnformatted(T("menu.key"));
				SameLine();
				const std::string label = (g_binding ? std::string(T("menu.key.press")) : KeyName(d.libraryVk)) + "##libkey";
				if (Button(label.c_str())) {
					g_binding = !g_binding;
					g_armed = false;
				}
				Tip(T("menu.key.tip"));
				SameLine();
				if (Button((std::string(T("menu.key.clear")) + "##clearkey").c_str())) {
					d.libraryVk = 0;
					g_binding = false;
					changed = true;
				}
				if (g_binding) {
					int down = 0;
					for (int k = VK_BACK; k < 0xFF && !down; ++k) {
						const bool sided = k == VK_SHIFT || k == VK_CONTROL || k == VK_MENU;
						down = !sided && (::GetAsyncKeyState(k) & 0x8000) ? k : 0;
					}
					if (!down) {
						g_armed = true;  // the click that started this is let go first
					} else if (g_armed) {
						if (down != VK_ESCAPE) {
							d.libraryVk = down;
							changed = true;
						}
						g_binding = false;
					}
				}
			}
			changed |= Box("menu.pipboy", &d.openFromPipBoy, "menu.pipboy.tip");
			changed |= Box("menu.combat", &d.allowInCombat);
			changed |= Box("menu.controller", &d.controller);
			SetNextItemWidth(Room() * 0.45f);
			SliderFloat((std::string(T("menu.mouse")) + "##mouse").c_str(), &d.mouseSpeed, 0.3f, 3.0f, "%.1fx");
			d.mouseSpeed = std::clamp(d.mouseSpeed, 0.3f, 3.0f);
			changed |= IsItemDeactivatedAfterEdit();

			Spacing();
			if (Button((std::string(T("menu.reset")) + "##reset").c_str())) {
				const auto keepLanguage = d.language;
				d = Data{};
				d.language = keepLanguage;
				changed = true;
			}

			// a slider being dragged changes the picture straight away; the INI is written when it's let go
			const bool moved = std::memcmp(&before.reader, &d.reader, sizeof(Window)) != 0 || std::memcmp(&before.library, &d.library, sizeof(Window)) != 0 ||
			                   before.accent != d.accent || before.twoPages != d.twoPages || before.rightToLeft != d.rightToLeft || before.hideControls != d.hideControls || before.mouseSpeed != d.mouseSpeed;
			if (moved) {
				++g_version;
			}
			if (changed) {
				Changed();
			}
		}
	}

	void Load()
	{
		std::error_code ec;
		g_ini = ToUtf8(std::filesystem::absolute(std::filesystem::path(L"Data\\F4SE\\Plugins\\MangaReader.ini"), ec).wstring());
		auto& d = g_data;
		ReadWindow("Reader", d.reader);
		ReadWindow("Library", d.library);
		d.twoPages = ReadBool("Reader", "bTwoPages", true);
		d.rightToLeft = ReadBool("Reader", "bRightToLeft", true);
		d.resetZoomOnTurn = ReadBool("Reader", "bResetZoomOnTurn", true);
		d.hideControls = ReadBool("Reader", "bHideControls", false);
		d.showUnfound = ReadBool("Library", "bShowUnfound", true);
		d.readUncarried = ReadBool("Library", "bReadUncarried", false);
		d.accent = ReadInt("Look", "iAccent", 0, 0, 3);
		d.libraryVk = ReadInt("General", "iLibraryKey", VK_HOME, 0, 255);
		d.openFromPipBoy = ReadBool("General", "bOpenFromPipBoy", true);
		d.allowInCombat = ReadBool("General", "bAllowInCombat", false);
		d.controller = ReadBool("General", "bController", true);
		d.mouseSpeed = ReadFloat("General", "fMouseSpeed", 1.0f, 0.3f, 3.0f);
		{
			char buf[32]{};
			::GetPrivateProfileStringA("General", "sLanguage", "", buf, sizeof buf, g_ini.c_str());
			d.language = buf;
		}
		d.hookPresent = ReadBool("Debug", "bHookPresent", true);
		d.blockInput = ReadBool("Debug", "bBlockInput", true);
		d.logInput = ReadBool("Debug", "bLogInput", false);
		d.lowLevelHooks = ReadBool("Debug", "bLowLevelHooks", true);
		spdlog::info("INI: {} ({})", g_ini, std::filesystem::exists(std::filesystem::path(g_ini), ec) ? "found" : "not found - using defaults");
	}

	Data& Get() { return g_data; }

	int Version() { return g_version.load(); }

	const char* IniPath() { return g_ini.c_str(); }

	void Changed()
	{
		++g_version;
		const Data copy = g_data;
		std::thread([copy]() { Save(copy); }).detach();
	}

	void RegisterMenu()
	{
		static bool done = false;
		if (done) {
			return;
		}
		done = true;
		const auto host = F4SEMenuFramework_GetHostModule();
		if (!host || !::GetProcAddress(host, "AddSectionItem")) {
			spdlog::info("F4SE Menu Framework not found: settings are in {} only", g_ini);
			return;
		}
		F4SEMenuFramework::SetSection("Manga Reader");
		F4SEMenuFramework::AddSectionItem(T("menu.page"), RenderPage);
		spdlog::info("F4SE Menu Framework: Manga Reader page added");
	}

	std::uint32_t AccentColour(std::uint8_t a_alpha)
	{
		static constexpr std::uint32_t rgb[4] = { 0x4AD37C, 0x41B6FF, 0xE8D14F, 0xB67EFF };  // as 0xBBGGRR: green, amber, cyan, pink
		return rgb[std::clamp(g_data.accent, 0, 3)] | (static_cast<std::uint32_t>(a_alpha) << 24);
	}
}
