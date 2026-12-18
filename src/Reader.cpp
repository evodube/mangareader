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

// The reader and the library: everything the player sees, drawn with Dear ImGui inside the game's Present.
//
// Threads:
//  - the game's main thread: the book listener (a manga opened in the Pip-Boy) and reading the player's inventory
//  - the keyboard / mouse hook thread (Input.cpp): turns keys into actions, nothing else
//  - our loader thread (Loader.cpp): unzips and decodes pages
//  - the render thread (Present): owns every bit of state below that isn't atomic or behind a mutex

#include "Reader.h"

#include "Input.h"
#include "Lang.h"
#include "Library.h"
#include "Loader.h"
#include "Names.h"
#include "Spreads.h"

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <Xinput.h>

#include <cfloat>
#include <set>

namespace fs = std::filesystem;

namespace Reader
{
	namespace
	{
		using mr::F;
		using mr::T;

		// ================================================================ settings (Data\F4SE\Plugins\MangaReader.ini)
		struct Config
		{
			int         libraryVk = VK_HOME;     // [General] iLibraryKey
			bool        openFromPipBoy = true;   // [General] bOpenFromPipBoy
			bool        onlyCarried = true;      // [General] bOnlyCarried: the library lists the manga you carry
			bool        allowInCombat = false;   // [General] bAllowInCombat
			bool        controller = true;       // [General] bController
			float       mouseSpeed = 1.0f;       // [General] fMouseSpeed
			std::string language;                // [General] sLanguage (empty: the game's)
			bool        twoPages = true;         // [Reader] bTwoPages
			bool        rightToLeft = true;      // [Reader] bRightToLeft
			int         backdropPct = 92;        // [Reader] iBackdropOpacity
			bool        showHints = true;        // [Reader] bShowHints
			bool        resetZoomOnTurn = true;  // [Reader] bResetZoomOnTurn
			float       uiScale = 1.0f;          // [Reader] fUIScale
		};
		Config        cfg;
		DebugSwitches dbg;
		std::string   g_iniPath;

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

		std::wstring FromUtf8(const std::string& a_s)
		{
			if (a_s.empty()) {
				return {};
			}
			const int    n = ::MultiByteToWideChar(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), nullptr, 0);
			std::wstring out(static_cast<std::size_t>(n), L'\0');
			::MultiByteToWideChar(CP_UTF8, 0, a_s.c_str(), static_cast<int>(a_s.size()), out.data(), n);
			return out;
		}

		float ReadFloat(const char* a_sec, const char* a_key, float a_def, float a_min, float a_max)
		{
			char buf[64]{};
			::GetPrivateProfileStringA(a_sec, a_key, std::format("{}", a_def).c_str(), buf, sizeof buf, g_iniPath.c_str());
			const float v = static_cast<float>(std::atof(buf));
			return std::isfinite(v) ? std::clamp(v, a_min, a_max) : a_def;
		}
		int ReadInt(const char* a_sec, const char* a_key, int a_def, int a_min, int a_max)
		{
			return std::clamp(static_cast<int>(::GetPrivateProfileIntA(a_sec, a_key, a_def, g_iniPath.c_str())), a_min, a_max);
		}
		bool ReadBool(const char* a_sec, const char* a_key, bool a_def)
		{
			return ::GetPrivateProfileIntA(a_sec, a_key, a_def ? 1 : 0, g_iniPath.c_str()) != 0;
		}
		void WriteIni(const char* a_sec, const char* a_key, const std::string& a_v)
		{
			::WritePrivateProfileStringA(a_sec, a_key, a_v.c_str(), g_iniPath.c_str());
		}

		// the reader's own toggles are remembered for next time
		void SaveReaderToggles()
		{
			const bool two = cfg.twoPages, rtl = cfg.rightToLeft;
			std::thread([two, rtl]() {
				WriteIni("Reader", "bTwoPages", two ? "1" : "0");
				WriteIni("Reader", "bRightToLeft", rtl ? "1" : "0");
			}).detach();
		}

		// ================================================================ keys
		std::uint32_t VirtualKeyToDIK(int a_vk)
		{
			if (a_vk <= 0) {
				return 0;
			}
			UINT sc = ::MapVirtualKeyW(static_cast<UINT>(a_vk), MAPVK_VK_TO_VSC_EX);
			if (sc == 0) {
				return 0;
			}
			switch (a_vk) {  // keys Windows doesn't always mark as extended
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
			case VK_RCONTROL:
			case VK_RMENU:
			case VK_DIVIDE:
				sc |= 0xE000;
				break;
			default:
				break;
			}
			if ((sc & 0xFF00) == 0xE000 || (sc & 0xFF00) == 0xE100) {
				return (sc & 0x7F) | 0x80;
			}
			return sc & 0xFF;
		}

		std::string KeyName(int a_vk)
		{
			if (a_vk <= 0) {
				return "None";
			}
			const std::uint32_t dik = VirtualKeyToDIK(a_vk);
			wchar_t             name[64]{};
			const LONG          lparam = static_cast<LONG>(((dik & 0x7F) << 16) | ((dik & 0x80) ? (1 << 24) : 0));
			if (dik && ::GetKeyNameTextW(lparam, name, 64) > 0) {
				return ToUtf8(name);
			}
			return std::format("Key {}", a_vk);
		}

		std::atomic<std::uint32_t> g_libraryDik{ 0 };

		// DirectInput key codes used in the reader
		namespace dik
		{
			constexpr std::uint32_t Esc = 0x01, Tab = 0x0F, Enter = 0x1C, NumEnter = 0x9C, Space = 0x39, Backspace = 0x0E;
			constexpr std::uint32_t Left = 0xCB, Right = 0xCD, Up = 0xC8, Down = 0xD0, PgUp = 0xC9, PgDn = 0xD1, Home = 0xC7, End = 0xCF;
			constexpr std::uint32_t A = 0x1E, D = 0x20, W = 0x11, S = 0x1F, T = 0x14, R = 0x13, G = 0x22, Z = 0x2C;
			constexpr std::uint32_t Minus = 0x0C, Equals = 0x0D, NumPlus = 0x4E, NumMinus = 0x4A;
		}

		// ================================================================ what the keys do (input thread -> render thread)
		enum class Act : std::uint8_t
		{
			None,
			ScreenLeft,   // the page on the left / the next one in the direction of the arrow
			ScreenRight,
			Up,
			Down,
			Next,         // the next page whatever the direction
			Prev,
			First,
			Last,
			Confirm,
			Back,         // Esc: back to the library, or close
			Close,
			LibraryKey,   // the library key while something is open
			OpenLibrary,  // the library key with nothing open
			ToggleTwo,
			ToggleDir,
			ToggleShift,
			ZoomIn,
			ZoomOut,
			ZoomReset
		};

		struct InputMsg
		{
			enum class Kind : std::uint8_t
			{
				MouseMove,
				MouseButton,
				Wheel,
				Action
			} kind = Kind::Action;
			float x = 0.0f, y = 0.0f;
			int   button = 0;
			bool  down = false;
			Act   act = Act::None;
		};
		std::mutex            g_inputMtx;
		std::vector<InputMsg> g_input;

		void PushInput(const InputMsg& a_m)
		{
			std::lock_guard lk(g_inputMtx);
			if (g_input.size() < 512) {
				g_input.push_back(a_m);
			}
		}
		void PushAct(Act a_act)
		{
			InputMsg m;
			m.kind = InputMsg::Kind::Action;
			m.act = a_act;
			PushInput(m);
		}

		enum class Screen : std::uint8_t
		{
			Closed,
			Library,
			Reading
		};
		std::atomic<Screen> g_screen{ Screen::Closed };  // written by the render thread only

		std::atomic<bool> g_gameLoaded{ false };
		std::atomic<bool> g_inputDisabled{ false };
		std::atomic<bool> g_keyState[256]{};

		// ================================================================ the game's state (fenced: a failure switches that part off)
		std::atomic<bool> g_gameStateBroken{ false };

		template <class Fn>
		bool Fenced(std::atomic<bool>& a_broken, Fn a_fn, const char* a_what)  // no C++ objects with destructors in here: __try needs that
		{
			if (a_broken) {
				return false;
			}
			__try {
				return a_fn();
			} __except (SehFilter(GetExceptionInformation(), a_what)) {
				a_broken = true;
				return false;
			}
		}

		bool MenuOpen(std::string_view a_name)
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && ui->GetMenuOpen(RE::BSFixedString(a_name));
		}

		bool PlayerInCombat()
		{
			bool combat = false;
			Fenced(g_gameStateBroken, [&]() { auto* pc = RE::PlayerCharacter::GetSingleton(); combat = pc && pc->IsInCombat(); return true; }, "PlayerInCombat");
			return combat;
		}

		// no reading while the game is loading, on the main menu, or in the console
		bool BlockedByMenusRaw()
		{
			for (const auto m : { "MainMenu"sv, "LoadingMenu"sv, "Console"sv, "CreditsMenu"sv }) {
				if (MenuOpen(m)) {
					return true;
				}
			}
			return false;
		}

		void Notify(std::string a_text)
		{
			if (auto* t = F4SE::GetTaskInterface()) {
				t->AddTask([a_text]() { RE::SendHUDMessage::ShowHUDMessage(a_text.c_str(), "", false, false); });
			}
		}

		// ================================================================ the game's own controls: off while reading
		// (an input layer the way the game's menus do it, and the player-input block scenes use - each fenced on its own)
		auto* g_inputLayer = new RE::BSTSmartPointer<RE::BSInputEnableLayer>();  // never freed: the game may outlive us

		using UEF = RE::UserEvents::USER_EVENT_FLAG;
		constexpr std::int32_t kAllControls = 0xFFF;

		void LayerRaw(bool a_off)
		{
			auto* mgr = RE::BSInputEnableManager::GetSingleton();
			if (!mgr) {
				return;
			}
			auto& layer = *g_inputLayer;
			if (!layer && !mgr->AllocateNewLayer(layer, "MangaReader")) {
				return;
			}
			if (layer) {
				mgr->EnableUserEvent(layer->layerID, static_cast<UEF>(kAllControls), !a_off, RE::UserEvents::SENDER_ID::kMenu);
			}
		}

		bool g_blockSet = false, g_blockWas = false;
		void BlockRaw(bool a_off)
		{
			auto* pc = RE::PlayerControls::GetSingleton();
			if (!pc) {
				return;
			}
			if (a_off && !g_blockSet) {
				g_blockWas = pc->blockPlayerInput;
				pc->blockPlayerInput = true;
				g_blockSet = true;
			} else if (!a_off && g_blockSet) {
				pc->blockPlayerInput = g_blockWas;
				g_blockSet = false;
			}
		}

		std::atomic<bool> g_lockBroken[2]{};
		bool SafeLock(int a_which, void (*a_fn)(bool), bool a_off, const char* a_what)  // no C++ objects here: __try needs that
		{
			if (g_lockBroken[a_which]) {
				return false;
			}
			__try {
				a_fn(a_off);
				return true;
			} __except (SehFilter(GetExceptionInformation(), a_what)) {
				g_lockBroken[a_which] = true;
				return false;
			}
		}

		std::atomic<bool> g_controlsOff{ false };
		void SetGameControls(bool a_off)
		{
			g_controlsOff = a_off;
			if (auto* t = F4SE::GetTaskInterface()) {
				t->AddTask([a_off]() {
					const bool layer = SafeLock(0, LayerRaw, a_off, "GameControls.Layer");
					const bool block = SafeLock(1, BlockRaw, a_off, "GameControls.Block");
					spdlog::info("Game controls {}: input layer {}, player input block {}", a_off ? "off (reading)" : "back on", layer ? "ok" : "failed", block ? "ok" : "failed");
				});
			}
		}

		// ================================================================ input thread
		void HandleInput(const Input::Event& a_e)
		{
			const Screen screen = g_screen;
			if (dbg.logInput && a_e.kind != Input::Kind::MouseMove) {
				spdlog::info("input: kind {} code {:X} down {} y {}", static_cast<int>(a_e.kind), a_e.code, a_e.down, a_e.y);
			}
			if (a_e.kind == Input::Kind::MouseMove) {
				if (screen != Screen::Closed) {
					InputMsg m;
					m.kind = InputMsg::Kind::MouseMove;
					m.x = a_e.x;
					m.y = a_e.y;
					PushInput(m);
				}
				return;
			}
			if (a_e.kind == Input::Kind::Wheel) {
				if (screen != Screen::Closed && a_e.y != 0.0f) {
					InputMsg m;
					m.kind = InputMsg::Kind::Wheel;
					m.y = a_e.y;
					PushInput(m);
				}
				return;
			}
			if (a_e.kind == Input::Kind::MouseButton) {
				if (screen != Screen::Closed && a_e.code <= 2) {
					InputMsg m;
					m.kind = InputMsg::Kind::MouseButton;
					m.button = static_cast<int>(a_e.code);
					m.down = a_e.down;
					PushInput(m);
				}
				return;
			}
			// keys: presses only
			if (!a_e.down) {
				return;
			}
			const auto code = a_e.code;
			const auto lib = g_libraryDik.load();
			if (screen == Screen::Closed) {
				if (code == lib && lib != 0 && g_gameLoaded) {
					PushAct(Act::OpenLibrary);
				}
				return;
			}
			if (code == lib && lib != 0) {
				PushAct(Act::LibraryKey);
				return;
			}
			Act act = Act::None;
			switch (code) {
			case dik::Esc: act = Act::Back; break;
			case dik::Tab: act = Act::Close; break;
			case dik::Left:
			case dik::A: act = Act::ScreenLeft; break;
			case dik::Right:
			case dik::D: act = Act::ScreenRight; break;
			case dik::Up:
			case dik::W: act = Act::Up; break;
			case dik::Down:
			case dik::S: act = Act::Down; break;
			case dik::PgDn:
			case dik::Space: act = Act::Next; break;
			case dik::PgUp:
			case dik::Backspace: act = Act::Prev; break;
			case dik::Home: act = Act::First; break;
			case dik::End: act = Act::Last; break;
			case dik::Enter:
			case dik::NumEnter: act = Act::Confirm; break;
			case dik::T: act = Act::ToggleTwo; break;
			case dik::R: act = Act::ToggleDir; break;
			case dik::G: act = Act::ToggleShift; break;
			case dik::Z: act = Act::ZoomReset; break;
			case dik::Equals:
			case dik::NumPlus: act = Act::ZoomIn; break;
			case dik::Minus:
			case dik::NumMinus: act = Act::ZoomOut; break;
			default: break;
			}
			if (act != Act::None) {
				PushAct(act);
			}
		}

		void SafeHandleInput(const Input::Event& a_e)
		{
			__try {
				HandleInput(a_e);
			} __except (SehFilter(GetExceptionInformation(), "HandleInput")) {
				g_inputDisabled = true;
			}
		}

		// Keys come from up to three places (the keyboard hook, the game's own input events, Windows' key state) - each
		// press and release counts once, whichever reports it first.
		void OnInputEvent(const Input::Event& a_e)
		{
			if (a_e.kind == Input::Kind::Key) {
				if (a_e.code >= 256 || g_keyState[a_e.code].exchange(a_e.down) == a_e.down) {
					return;
				}
			}
			if (!g_inputDisabled) {
				SafeHandleInput(a_e);
			}
		}

		// ---- Windows' key state, read every frame while Fallout 4 is in front (covers for a hook something else hides)
		bool g_polledDown[256]{};
		bool g_wasInFront = true;

		bool GameWindowInFront()
		{
			HWND  w = ::GetForegroundWindow();
			DWORD pid = 0;
			::GetWindowThreadProcessId(w, &pid);
			return w && pid == ::GetCurrentProcessId();
		}

		void PollKeys()
		{
			const bool front = GameWindowInFront();
			if (!front && g_wasInFront) {
				for (std::uint32_t k = 0; k < 256; ++k) {
					if (g_keyState[k]) {
						OnInputEvent({ Input::Kind::Key, k, false });
					}
				}
			}
			g_wasInFront = front;
			for (int vk = 0x08; vk < 0xFF; ++vk) {
				if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || (vk >= VK_LBUTTON && vk <= VK_XBUTTON2)) {
					continue;
				}
				const bool down = front && (::GetAsyncKeyState(vk) & 0x8000) != 0;
				if (down == g_polledDown[vk]) {
					continue;
				}
				g_polledDown[vk] = down;
				if (!g_gameLoaded) {
					continue;
				}
				const std::uint32_t d = VirtualKeyToDIK(vk);
				if (d && d < 256) {
					OnInputEvent({ Input::Kind::Key, d, down });
				}
			}
		}

		// ---- the game's own input events (keys as Fallout 4 itself sees them)
		class GameKeys final : public RE::BSInputEventUser
		{
		public:
			bool ShouldHandleEvent(const RE::InputEvent* a_e) override { return a_e && a_e->device.get() == RE::INPUT_DEVICE::kKeyboard; }
			void OnButtonEvent(const RE::ButtonEvent* a_e) override
			{
				if (!a_e || a_e->device.get() != RE::INPUT_DEVICE::kKeyboard || a_e->idCode <= 0 || a_e->idCode >= 256) {
					return;
				}
				const int vk = a_e->idCode;  // Fallout 4's keyboard events carry virtual-key codes
				if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) {
					return;
				}
				const std::uint32_t d = VirtualKeyToDIK(vk);
				if (!d || d >= 256) {
					return;
				}
				if (a_e->QJustPressed()) {
					OnInputEvent({ Input::Kind::Key, d, true });
				} else if (a_e->QReleased()) {
					OnInputEvent({ Input::Kind::Key, d, false });
				}
			}
		};
		GameKeys*         g_gameKeys = nullptr;
		std::atomic<bool> g_gameKeysBroken{ false };

		// ================================================================ a manga opened in the Pip-Boy
		struct OpenRequest
		{
			std::string series;
			int         volume = 0;
			std::string book;
			bool        fromCollector = false;
		};
		std::mutex                 g_reqMtx;
		std::optional<OpenRequest> g_openRequest;

		bool IEquals(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
		}

		void OnEquipRaw(const RE::TESEquipEvent& a_e)
		{
			if (!a_e.equipped || !cfg.openFromPipBoy) {
				return;
			}
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || a_e.actor.get() != pc) {
				return;
			}
			auto* form = RE::TESForm::GetFormByID(a_e.baseObject);
			if (!form || form->GetFormType() != RE::ENUM_FORM_ID::kBOOK) {
				return;
			}
			const std::string name(RE::TESFullName::GetFullName(*form));
			const auto        parsed = mr::names::ParseBookName(name);
			if (!parsed) {
				return;
			}
			bool fromCollector = false;
			if (auto* file = form->GetFile(0)) {
				fromCollector = IEquals(file->GetFilename(), "MangaCollector.esp");
			}
			spdlog::info("Book opened: \"{}\" ({} vol. {}{})", name, parsed->series, parsed->volume, fromCollector ? ", Manga Collector" : "");
			std::lock_guard lk(g_reqMtx);
			g_openRequest = OpenRequest{ parsed->series, parsed->volume, name, fromCollector };
		}

		std::atomic<bool> g_equipBroken{ false };
		class EquipSink final : public RE::BSTEventSink<RE::TESEquipEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent& a_e, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				Fenced(g_equipBroken, [&]() { OnEquipRaw(a_e); return true; }, "Equip");
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		EquipSink* g_equipSink = nullptr;

		// ================================================================ the manga the player carries (main thread)
		struct Carried
		{
			std::string series;
			int         volume = 0;
			std::string book;
		};
		std::mutex           g_carryMtx;
		std::vector<Carried> g_carried;
		std::atomic<int>     g_carriedVersion{ 0 };
		std::atomic<bool>    g_carryBroken{ false };

		void GatherCarriedRaw()
		{
			std::vector<Carried> out;
			auto*                pc = RE::PlayerCharacter::GetSingleton();
			if (pc && pc->inventoryList) {
				auto*               inv = pc->inventoryList;
				RE::BSAutoReadLock  lk(inv->rwLock);
				for (auto& item : inv->data) {
					auto* obj = item.object;
					if (!obj || obj->GetFormType() != RE::ENUM_FORM_ID::kBOOK || item.GetCount() == 0) {
						continue;
					}
					const std::string name(RE::TESFullName::GetFullName(*obj));
					if (const auto parsed = mr::names::ParseBookName(name)) {
						out.push_back({ parsed->series, parsed->volume, name });
					}
				}
			}
			std::lock_guard lk(g_carryMtx);
			g_carried = std::move(out);
			++g_carriedVersion;
		}

		void GatherCarried()
		{
			if (auto* t = F4SE::GetTaskInterface()) {
				t->AddTask([]() { Fenced(g_carryBroken, []() { GatherCarriedRaw(); return true; }, "GatherCarried"); });
			}
		}

		// ================================================================ the library and where each volume was left
		const fs::path kRoot = L"Data\\MangaReader";
		const fs::path kProgressFile = L"Data\\F4SE\\Plugins\\MangaReader\\Progress.txt";

		mr::Library  g_lib;
		bool         g_libScanned = false;
		mr::Progress g_progress;
		bool         g_progressDirty = false;
		float        g_progressDirtyAt = 0.0f;

		void Rescan()
		{
			g_lib = mr::Library::Scan(kRoot);
			g_libScanned = true;
			std::error_code ec;
			spdlog::info("Library: {} volume files in {}", g_lib.volumes.size(), ToUtf8(fs::absolute(kRoot, ec).wstring()));
			// per series folder: which volumes it has
			for (std::size_t i = 0; i < g_lib.volumes.size();) {
				std::size_t j = i;
				std::string nums;
				while (j < g_lib.volumes.size() && g_lib.volumes[j].seriesKey == g_lib.volumes[i].seriesKey) {
					nums += (nums.empty() ? "" : ", ") + std::to_string(g_lib.volumes[j].number);
					++j;
				}
				spdlog::info("  {}: volume {}", g_lib.volumes[i].series, nums);
				i = j;
			}
			for (const auto& p : g_lib.problems) {
				spdlog::warn("  skipped: {}", p);
			}
		}

		void SaveProgressAsync()
		{
			g_progressDirty = false;
			std::thread([copy = g_progress]() {
				if (!copy.Save(kProgressFile)) {
					spdlog::warn("Couldn't save {}", ToUtf8(kProgressFile.wstring()));
				}
			}).detach();
		}

		// ================================================================ rendering basics
		ID3D11Device*        g_dev = nullptr;
		ID3D11DeviceContext* g_ctx = nullptr;
		IDXGISwapChain*      g_sc = nullptr;
		bool                 g_imguiReady = false, g_imguiFailed = false, g_pendingFonts = false;
		float                g_displayW = 1920.0f, g_displayH = 1080.0f;
		float                g_k = 1.0f;  // UI scale: 1 at 1080p
		float                g_time = 0.0f;
		std::chrono::steady_clock::time_point g_lastFrame{};

		ImFont* g_fBody = nullptr;
		ImFont* g_fSmall = nullptr;
		ImFont* g_fTitle = nullptr;
		ImFont* g_fBig = nullptr;

		float S(float a_px) { return a_px * g_k; }

		// colours: dark, soft, one pink accent
		constexpr ImU32 kText = IM_COL32(238, 234, 240, 255);
		constexpr ImU32 kDim = IM_COL32(160, 154, 172, 255);
		constexpr ImU32 kFaint = IM_COL32(110, 104, 122, 255);
		constexpr ImU32 kAccent = IM_COL32(255, 126, 182, 255);
		constexpr ImU32 kPanel = IM_COL32(20, 18, 26, 246);
		constexpr ImU32 kCard = IM_COL32(36, 33, 44, 255);
		constexpr ImU32 kCardHover = IM_COL32(52, 47, 62, 255);

		ImU32 Alpha(ImU32 a_c, float a_a)
		{
			const auto a = static_cast<ImU32>(std::clamp(((a_c >> IM_COL32_A_SHIFT) & 0xFF) * a_a, 0.0f, 255.0f));
			return (a_c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
		}

		ImVec2 TextSize(ImFont* a_f, float a_size, std::string_view a_t, float a_wrap = 0.0f)
		{
			return a_f->CalcTextSizeA(a_size, FLT_MAX, a_wrap, a_t.data(), a_t.data() + a_t.size());
		}

		void Text(ImDrawList* a_dl, ImFont* a_f, float a_size, ImVec2 a_p, ImU32 a_col, std::string_view a_t, float a_wrap = 0.0f)
		{
			a_dl->AddText(a_f, a_size, a_p, a_col, a_t.data(), a_t.data() + a_t.size(), a_wrap);
		}

		// Shortened with "..." to fit a_maxW
		std::string Fit(ImFont* a_f, float a_size, const std::string& a_t, float a_maxW)
		{
			if (TextSize(a_f, a_size, a_t).x <= a_maxW) {
				return a_t;
			}
			std::string s = a_t;
			while (!s.empty() && TextSize(a_f, a_size, s + "...").x > a_maxW) {
				s.pop_back();
				while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) {
					s.pop_back();  // whole UTF-8 letters only
				}
			}
			return s + "...";
		}

		ID3D11ShaderResourceView* MakeSRV(const std::uint8_t* a_px, int a_w, int a_h)
		{
			D3D11_TEXTURE2D_DESC d{};
			d.Width = static_cast<UINT>(a_w);
			d.Height = static_cast<UINT>(a_h);
			d.MipLevels = 1;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			d.SampleDesc.Count = 1;
			d.Usage = D3D11_USAGE_IMMUTABLE;
			d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			D3D11_SUBRESOURCE_DATA sd{ a_px, static_cast<UINT>(a_w) * 4, 0 };
			ID3D11Texture2D*       tex = nullptr;
			if (FAILED(g_dev->CreateTexture2D(&d, &sd, &tex)) || !tex) {
				return nullptr;
			}
			ID3D11ShaderResourceView* srv = nullptr;
			g_dev->CreateShaderResourceView(tex, nullptr, &srv);
			tex->Release();
			return srv;
		}

		struct Tex
		{
			ID3D11ShaderResourceView* srv = nullptr;
			int                       w = 0, h = 0;
		};
		void Release(Tex& a_t)
		{
			if (a_t.srv) {
				a_t.srv->Release();
				a_t.srv = nullptr;
			}
		}
		template <class Map>
		void ReleaseAll(Map& a_map)
		{
			for (auto& [k, t] : a_map) {
				Release(t);
			}
			a_map.clear();
		}

		// ================================================================ the open volume
		struct Book
		{
			std::string              id;
			fs::path                 path;
			std::string              series;
			int                      number = 0;
			int                      pageCount = -1;  // -1: not opened yet
			std::string              error;           // can't be opened
			std::vector<std::int8_t> wide;            // per page: 1 wide, 0 not, -1 not known yet
			std::vector<ImVec2>      size;            // per page: its own size (0 x 0 not known yet)
		};
		Book g_book;

		std::map<int, Tex>                 g_fit;   // pages made to fit the screen
		std::map<int, Tex>                 g_full;  // full size, for zooming in
		std::map<int, std::string>         g_pageErr;
		std::map<std::string, Tex>         g_thumbs;  // covers, per volume id
		std::map<std::string, std::string> g_thumbErr;
		std::deque<Loader::Result>         g_ready;   // decoded, waiting to become textures
		std::vector<Loader::Request>       g_lastWant;

		int   g_page = 0;          // the first page of the spread on screen
		bool  g_shift = false;     // two-page mode: pairs moved on by one
		bool  g_fromLibrary = false;
		float g_zoom = 1.0f;
		ImVec2 g_pan{ 0.0f, 0.0f };
		std::string g_toast;
		float       g_toastAt = -100.0f;

		void Toast(std::string a_t)
		{
			g_toast = std::move(a_t);
			g_toastAt = g_time;
		}

		void DropBookTextures()
		{
			ReleaseAll(g_fit);
			ReleaseAll(g_full);
			g_pageErr.clear();
			std::erase_if(g_ready, [](const Loader::Result& r) { return r.request.kind == Loader::Kind::Page; });
		}

		std::vector<mr::Spread> Spreads()
		{
			if (g_book.pageCount <= 0) {
				return {};
			}
			return mr::BuildSpreads(g_book.wide, cfg.twoPages, g_shift);
		}

		void RememberPage()
		{
			if (g_book.id.empty() || g_book.pageCount <= 0) {
				return;
			}
			const auto sp = Spreads();
			const int  s = mr::SpreadOf(sp, g_page);
			const bool atEnd = !sp.empty() && s == static_cast<int>(sp.size()) - 1;
			const bool finished = atEnd || g_progress.Finished(g_book.id);
			if (g_progress.Get(g_book.id) != g_page || g_progress.PageCount(g_book.id) != g_book.pageCount || g_progress.Finished(g_book.id) != finished) {
				g_progress.Set(g_book.id, g_page, g_book.pageCount, finished);
				g_progressDirty = true;
				g_progressDirtyAt = g_time;
			}
		}

		void CloseBook()
		{
			RememberPage();
			if (g_progressDirty) {
				SaveProgressAsync();
			}
			DropBookTextures();
			g_book = {};
			g_zoom = 1.0f;
			g_pan = {};
		}

		void OpenVolume(const mr::Volume& a_v, bool a_fromLibrary)
		{
			CloseBook();
			g_book.id = a_v.id;
			g_book.path = a_v.path;
			g_book.series = a_v.series;
			g_book.number = a_v.number;
			g_page = g_progress.Get(a_v.id);
			// read to the end before: start again from the cover
			if (g_progress.Finished(a_v.id) && g_progress.PageCount(a_v.id) > 0 && g_page >= g_progress.PageCount(a_v.id) - 2) {
				g_page = 0;
			}
			g_shift = false;
			g_fromLibrary = a_fromLibrary;
			g_screen = Screen::Reading;
			spdlog::info("Reading {} from page {}", a_v.id, g_page + 1);
		}

		// ================================================================ the library screen's list
		struct Entry
		{
			std::string series;     // shown
			std::string seriesKey;
			int         number = 0;
			int         vol = -1;   // g_lib.volumes index, -1: no file
			std::string bookSeries; // the series as the book names it (for "put it in ...")
		};
		std::vector<Entry> g_entries;
		bool               g_showAll = false;
		int                g_entriesFrom = -1;  // g_carriedVersion they were built from
		float              g_libScroll = 0.0f, g_libScrollTarget = 0.0f;
		int                g_libSel = -1;  // keyboard / controller selection
		bool               g_libSelVisible = false;

		void BuildEntries()
		{
			std::vector<Carried> carried;
			{
				std::lock_guard lk(g_carryMtx);
				carried = g_carried;
			}
			g_entriesFrom = g_carriedVersion;
			g_entries.clear();
			std::set<std::pair<std::string, int>> seen;
			for (const auto& c : carried) {
				const auto key = mr::names::Key(c.series);
				if (!seen.insert({ key, c.volume }).second) {
					continue;
				}
				Entry e{ c.series, key, c.volume, -1, c.series };
				for (int i = 0; i < static_cast<int>(g_lib.volumes.size()); ++i) {
					if (g_lib.volumes[i].seriesKey == key && g_lib.volumes[i].number == c.volume) {
						e.vol = i;
						e.series = g_lib.volumes[i].series;
						break;
					}
				}
				g_entries.push_back(std::move(e));
			}
			if (g_showAll || !cfg.onlyCarried) {
				for (int i = 0; i < static_cast<int>(g_lib.volumes.size()); ++i) {
					const auto& v = g_lib.volumes[i];
					if (seen.insert({ v.seriesKey, v.number }).second) {
						g_entries.push_back({ v.series, v.seriesKey, v.number, i, v.series });
					}
				}
			}
			std::ranges::sort(g_entries, [](const Entry& a, const Entry& b) {
				if (a.seriesKey != b.seriesKey) {
					return mr::names::NaturalLess(a.series, b.series);
				}
				return a.number < b.number;
			});
			if (g_libSel >= static_cast<int>(g_entries.size())) {
				g_libSel = static_cast<int>(g_entries.size()) - 1;
			}
		}

		void OpenLibrary()
		{
			CloseBook();
			Rescan();
			GatherCarried();
			g_entriesFrom = -1;
			BuildEntries();
			g_screen = Screen::Library;
		}

		// ================================================================ open / close (cursor, input blocking, game controls)
		bool g_open = false;  // what was applied
		ImVec2 g_mouse{ 0.0f, 0.0f };

		void ApplyOpen(bool a_on)
		{
			if (g_open == a_on) {
				return;
			}
			g_open = a_on;
			Input::SetBlocking(a_on && dbg.blockInput);
			if (dbg.blockInput) {
				if (a_on) {
					Input::Rehook(2);
				}
				SetGameControls(a_on);
			}
			if (a_on) {
				g_mouse = { g_displayW * 0.5f, g_displayH * 0.5f };
			}
			std::lock_guard lk(g_inputMtx);
			g_input.clear();
		}

		void CloseAll()
		{
			CloseBook();
			ReleaseAll(g_thumbs);
			g_thumbErr.clear();
			g_ready.clear();
			g_screen = Screen::Closed;
			Loader::Want({});
			g_lastWant.clear();
		}

		// ================================================================ controller (XInput, read directly)
		using XInputGetState_t = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
		XInputGetState_t g_xget = nullptr;
		bool             g_xtried = false;
		WORD             g_padLast = 0;
		int              g_padIndex = -1;

		struct Pad
		{
			bool  present = false;
			WORD  pressed = 0;  // went down this frame
			WORD  held = 0;
			float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
		};

		float Stick(SHORT a_v)
		{
			const float v = a_v / 32767.0f;
			constexpr float dead = 0.24f;
			return std::fabs(v) < dead ? 0.0f : (v - std::copysign(dead, v)) / (1.0f - dead);
		}

		Pad ReadPad()
		{
			Pad p;
			if (!cfg.controller) {
				return p;
			}
			if (!g_xtried) {
				g_xtried = true;
				for (const wchar_t* dll : { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" }) {
					if (HMODULE m = ::LoadLibraryW(dll)) {
						g_xget = reinterpret_cast<XInputGetState_t>(::GetProcAddress(m, "XInputGetState"));
						if (g_xget) {
							break;
						}
					}
				}
			}
			if (!g_xget) {
				return p;
			}
			XINPUT_STATE st{};
			bool         got = false;
			if (g_padIndex >= 0) {
				got = g_xget(static_cast<DWORD>(g_padIndex), &st) == ERROR_SUCCESS;
			}
			if (!got) {
				g_padIndex = -1;
				static float nextScan = 0.0f;  // looking for a pad that isn't there is slow: not every frame
				if (g_time < nextScan) {
					return p;
				}
				nextScan = g_time + 2.0f;
				for (DWORD i = 0; i < 4 && !got; ++i) {
					if (g_xget(i, &st) == ERROR_SUCCESS) {
						g_padIndex = static_cast<int>(i);
						got = true;
					}
				}
				if (!got) {
					return p;
				}
			}
			p.present = true;
			p.held = st.Gamepad.wButtons;
			p.pressed = static_cast<WORD>(p.held & ~g_padLast);
			g_padLast = p.held;
			p.lx = Stick(st.Gamepad.sThumbLX);
			p.ly = Stick(st.Gamepad.sThumbLY);
			p.rx = Stick(st.Gamepad.sThumbRX);
			p.ry = Stick(st.Gamepad.sThumbRY);
			p.lt = st.Gamepad.bLeftTrigger / 255.0f;
			p.rt = st.Gamepad.bRightTrigger / 255.0f;
			return p;
		}

		// ================================================================ fonts / ImGui
		const ImWchar* GlyphRanges()
		{
			static const ImWchar ranges[] = { 0x0020, 0x024F, 0x0370, 0x03FF, 0x0400, 0x052F, 0x1E00, 0x1EFF, 0x2000, 0x206F, 0x20A0, 0x20CF, 0x2100, 0x214F, 0x2190, 0x21FF, 0 };
			return ranges;
		}

		void ApplyFonts()
		{
			auto& io = ImGui::GetIO();
			if (g_imguiReady) {
				ImGui_ImplDX11_InvalidateDeviceObjects();
			}
			io.Fonts->Clear();
			std::error_code   ec;
			const std::string dir = ToUtf8(fs::absolute(fs::path(L"Data\\F4SE\\Plugins\\MangaReader\\Fonts"), ec).wstring()) + "\\";
			const std::string reg = dir + "Inter-Regular.ttf", semi = dir + "Inter-SemiBold.ttf";
			const bool        have = fs::exists(fs::path(FromUtf8(reg)), ec) && fs::exists(fs::path(FromUtf8(semi)), ec);
			g_k = (std::max)(1.0f, g_displayH / 1080.0f) * cfg.uiScale;
			const auto load = [&](const std::string& a_path, float a_px) -> ImFont* {
				ImFontConfig fc;
				fc.OversampleH = 2;
				fc.OversampleV = 2;
				if (have) {
					return io.Fonts->AddFontFromFileTTF(a_path.c_str(), a_px, &fc, GlyphRanges());
				}
				fc.SizePixels = a_px;
				return io.Fonts->AddFontDefault(&fc);
			};
			g_fBody = load(reg, std::round(16.0f * g_k));
			g_fSmall = load(reg, std::round(13.0f * g_k));
			g_fTitle = load(semi, std::round(19.0f * g_k));
			g_fBig = load(semi, std::round(28.0f * g_k));
			io.FontDefault = g_fBody;
			spdlog::info("UI: scale {:.2f}, fonts {}", g_k, have ? "Inter" : "MISSING (Data\\F4SE\\Plugins\\MangaReader\\Fonts) - using ImGui's own");
		}

		bool InitImGui()
		{
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
			ApplyFonts();
			return ImGui_ImplDX11_Init(g_dev, g_ctx);
		}

		// ================================================================ one frame's mouse
		struct Mouse
		{
			ImVec2 pos;
			bool   down = false;       // left button held
			bool   pressed = false;    // went down this frame
			bool   released = false;   // went up this frame
			bool   rightPressed = false;
			float  wheel = 0.0f;
			ImVec2 moved{ 0.0f, 0.0f };  // this frame
			bool   moving = false;
		};
		Mouse  g_m;
		bool   g_leftDown = false;
		float  g_lastMoveAt = -100.0f;
		bool   g_uiHit = false;  // the press this frame landed on a button

		std::vector<Act> DrainInput()
		{
			std::vector<InputMsg> msgs;
			{
				std::lock_guard lk(g_inputMtx);
				msgs.swap(g_input);
			}
			std::vector<Act> acts;
			g_m.pressed = g_m.released = g_m.rightPressed = false;
			g_m.wheel = 0.0f;
			g_m.moved = {};
			for (const auto& m : msgs) {
				switch (m.kind) {
				case InputMsg::Kind::MouseMove:
					{
						const ImVec2 before = g_mouse;
						g_mouse.x = std::clamp(g_mouse.x + m.x * cfg.mouseSpeed, 0.0f, g_displayW - 1.0f);
						g_mouse.y = std::clamp(g_mouse.y + m.y * cfg.mouseSpeed, 0.0f, g_displayH - 1.0f);
						g_m.moved += g_mouse - before;
						break;
					}
				case InputMsg::Kind::MouseButton:
					if (m.button == 0) {
						if (m.down && !g_leftDown) {
							g_m.pressed = true;
						} else if (!m.down && g_leftDown) {
							g_m.released = true;
						}
						g_leftDown = m.down;
					} else if (m.button == 1 && m.down) {
						g_m.rightPressed = true;
					}
					break;
				case InputMsg::Kind::Wheel:
					g_m.wheel += m.y;
					break;
				case InputMsg::Kind::Action:
					acts.push_back(m.act);
					break;
				}
			}
			g_m.pos = g_mouse;
			g_m.down = g_leftDown;
			g_m.moving = g_m.moved.x != 0.0f || g_m.moved.y != 0.0f;
			if (g_m.moving || g_m.pressed || g_m.wheel != 0.0f) {
				g_lastMoveAt = g_time;
			}
			g_uiHit = false;
			return acts;
		}

		bool Inside(ImVec2 a_p, ImVec2 a_a, ImVec2 a_b) { return a_p.x >= a_a.x && a_p.y >= a_a.y && a_p.x < a_b.x && a_p.y < a_b.y; }

		// A text button. a_on: drawn as switched on.
		bool Button(ImDrawList* a_dl, ImVec2 a_pos, const std::string& a_label, float a_alpha, bool a_on = false, ImVec2* a_size = nullptr)
		{
			const float  fs = S(14.0f);
			const ImVec2 ts = TextSize(g_fBody, fs, a_label);
			const ImVec2 size(ts.x + S(22.0f), S(30.0f));
			if (a_size) {
				*a_size = size;
			}
			const ImVec2 b = a_pos + size;
			const bool   hover = a_alpha > 0.3f && Inside(g_m.pos, a_pos, b);
			a_dl->AddRectFilled(a_pos, b, Alpha(a_on ? IM_COL32(255, 126, 182, 60) : hover ? IM_COL32(255, 255, 255, 34) : IM_COL32(255, 255, 255, 16), a_alpha), S(7.0f));
			a_dl->AddRect(a_pos, b, Alpha(a_on ? kAccent : IM_COL32(255, 255, 255, hover ? 70 : 34), a_alpha), S(7.0f), 0, S(1.0f));
			Text(a_dl, g_fBody, fs, a_pos + ImVec2(S(11.0f), (size.y - ts.y) * 0.5f), Alpha(a_on ? kText : hover ? kText : kDim, a_alpha), a_label);
			if (hover && g_m.pressed) {
				g_uiHit = true;
				return true;
			}
			return false;
		}

		// ================================================================ the reader
		struct Placed
		{
			int    page = 0;
			ImVec2 a, b;  // on screen
		};

		bool  g_dragging = false;
		ImVec2 g_pressAt{};
		bool  g_pressOnUi = false;
		bool  g_scrubbing = false;
		float g_uiAlpha = 1.0f;
		float g_lastReleaseAt = -100.0f;
		ImVec2 g_lastReleasePos{};

		float Aspect(int a_page)
		{
			if (a_page >= 0 && a_page < static_cast<int>(g_book.size.size())) {
				const auto s = g_book.size[a_page];
				if (s.x > 0 && s.y > 0) {
					return s.x / s.y;
				}
			}
			if (const auto it = g_fit.find(a_page); it != g_fit.end() && it->second.h > 0) {
				return static_cast<float>(it->second.w) / it->second.h;
			}
			return 0.7f;
		}

		// the spread at zoom 1, centred on the screen
		std::vector<Placed> BaseLayout(const mr::Spread& a_sp)
		{
			std::vector<int> order;
			if (a_sp.second < 0) {
				order = { a_sp.first };
			} else if (cfg.rightToLeft) {
				order = { a_sp.second, a_sp.first };
			} else {
				order = { a_sp.first, a_sp.second };
			}
			float h = g_displayH * 0.965f;
			float total = 0.0f;
			for (const int p : order) {
				total += Aspect(p) * h;
			}
			const float maxW = g_displayW * 0.985f;
			if (total > maxW) {
				h *= maxW / total;
				total = maxW;
			}
			std::vector<Placed> out;
			float               x = (g_displayW - total) * 0.5f;
			const float         y = (g_displayH - h) * 0.5f;
			for (const int p : order) {
				const float w = Aspect(p) * h;
				out.push_back({ p, ImVec2(x, y), ImVec2(x + w, y + h) });
				x += w;
			}
			return out;
		}

		ImVec2 ToScreen(ImVec2 a_p)
		{
			const ImVec2 c(g_displayW * 0.5f, g_displayH * 0.5f);
			return c + (a_p - c) * g_zoom + g_pan;
		}

		void ClampPan(const std::vector<Placed>& a_base)
		{
			if (a_base.empty()) {
				g_pan = {};
				return;
			}
			ImVec2 lo = a_base.front().a, hi = a_base.back().b;
			for (const auto& p : a_base) {
				lo = ImVec2((std::min)(lo.x, p.a.x), (std::min)(lo.y, p.a.y));
				hi = ImVec2((std::max)(hi.x, p.b.x), (std::max)(hi.y, p.b.y));
			}
			const ImVec2 c(g_displayW * 0.5f, g_displayH * 0.5f);
			const auto   axis = [&](float a_lo, float a_hi, float a_c, float a_screen, float& a_pan) {
                const float sLo = a_c + (a_lo - a_c) * g_zoom;  // edges at pan 0
                const float sHi = a_c + (a_hi - a_c) * g_zoom;
                if (sHi - sLo <= a_screen) {
                    a_pan = 0.0f;  // fits: centred
                    return;
                }
                a_pan = std::clamp(a_pan, a_screen - sHi, -sLo);
			};
			axis(lo.x, hi.x, c.x, g_displayW, g_pan.x);
			axis(lo.y, hi.y, c.y, g_displayH, g_pan.y);
		}

		void ZoomAt(float a_newZoom, ImVec2 a_at)
		{
			a_newZoom = std::clamp(a_newZoom, 1.0f, 6.0f);
			const ImVec2 c(g_displayW * 0.5f, g_displayH * 0.5f);
			const float  k = a_newZoom / g_zoom;
			g_pan = (a_at - c) - (a_at - c - g_pan) * k;
			g_zoom = a_newZoom;
		}

		void GoTo(int a_page, bool a_tell)
		{
			if (g_book.pageCount <= 0) {
				return;
			}
			a_page = std::clamp(a_page, 0, g_book.pageCount - 1);
			const auto sp = Spreads();
			const int  s = mr::SpreadOf(sp, a_page);
			const int  first = sp.empty() ? 0 : sp[s].first;
			if (first != g_page) {
				g_page = first;
				if (cfg.resetZoomOnTurn) {
					g_zoom = 1.0f;
					g_pan = {};
				}
				RememberPage();
			} else if (a_tell) {
				Toast(T(a_page <= 0 ? "reader.first" : "reader.last"));
			}
		}

		void Turn(int a_dir)  // +1 next, -1 previous
		{
			const auto sp = Spreads();
			if (sp.empty()) {
				return;
			}
			const int s = mr::SpreadOf(sp, g_page);
			const int t = s + a_dir;
			if (t < 0) {
				Toast(T("reader.first"));
				return;
			}
			if (t >= static_cast<int>(sp.size())) {
				Toast(T("reader.last"));
				return;
			}
			GoTo(sp[t].first, false);
		}

		void ScreenSide(bool a_left)
		{
			// right to left: the page on the left is the next one
			Turn((a_left == cfg.rightToLeft) ? +1 : -1);
		}

		void BackOrClose()
		{
			if (g_screen == Screen::Reading && g_fromLibrary) {
				CloseBook();
				OpenLibrary();
			} else {
				CloseAll();
			}
		}

		void DrawReader(float a_dt, const std::vector<Act>& a_acts, const Pad& a_pad)
		{
			auto*       dl = ImGui::GetForegroundDrawList();
			const auto  sp = Spreads();
			const bool  ready = g_book.pageCount > 0;
			if (ready) {
				g_page = sp.empty() ? 0 : sp[mr::SpreadOf(sp, std::clamp(g_page, 0, g_book.pageCount - 1))].first;
			}
			const int         s = ready ? mr::SpreadOf(sp, g_page) : 0;
			const mr::Spread  cur = ready && !sp.empty() ? sp[s] : mr::Spread{ 0, -1 };
			auto              base = ready ? BaseLayout(cur) : std::vector<Placed>{};
			const ImVec2      center(g_displayW * 0.5f, g_displayH * 0.5f);

			// ---- actions
			for (const Act a : a_acts) {
				switch (a) {
				case Act::ScreenLeft: ScreenSide(true); break;
				case Act::ScreenRight: ScreenSide(false); break;
				case Act::Next: Turn(+1); break;
				case Act::Prev: Turn(-1); break;
				case Act::First: GoTo(0, true); break;
				case Act::Last: GoTo(g_book.pageCount - 1, true); break;
				case Act::Back: BackOrClose(); return;
				case Act::Close: CloseAll(); return;
				case Act::LibraryKey: OpenLibrary(); return;
				case Act::ToggleTwo:
					cfg.twoPages = !cfg.twoPages;
					SaveReaderToggles();
					break;
				case Act::ToggleDir:
					cfg.rightToLeft = !cfg.rightToLeft;
					SaveReaderToggles();
					break;
				case Act::ToggleShift: g_shift = !g_shift; break;
				case Act::ZoomIn: ZoomAt(g_zoom * 1.25f, center); break;
				case Act::ZoomOut: ZoomAt(g_zoom / 1.25f, center); break;
				case Act::ZoomReset:
					g_zoom = 1.0f;
					g_pan = {};
					break;
				default: break;
				}
			}
			// ---- controller
			if (a_pad.present) {
				if (a_pad.pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_LEFT_SHOULDER)) {
					ScreenSide(true);
				}
				if (a_pad.pressed & (XINPUT_GAMEPAD_DPAD_RIGHT | XINPUT_GAMEPAD_RIGHT_SHOULDER)) {
					ScreenSide(false);
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_B) {
					BackOrClose();
					return;
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_BACK) {
					CloseAll();
					return;
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_Y) {
					cfg.twoPages = !cfg.twoPages;
					SaveReaderToggles();
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_X) {
					cfg.rightToLeft = !cfg.rightToLeft;
					SaveReaderToggles();
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_RIGHT_THUMB) {
					g_zoom = 1.0f;
					g_pan = {};
				}
				const float zoomRate = a_pad.rt - a_pad.lt;
				if (std::fabs(zoomRate) > 0.05f) {
					ZoomAt(g_zoom * std::exp(zoomRate * 1.6f * a_dt), center);
				}
				const ImVec2 stick(a_pad.rx + a_pad.lx, a_pad.ry + a_pad.ly);
				if (stick.x != 0.0f || stick.y != 0.0f) {
					g_pan -= ImVec2(stick.x, -stick.y) * (S(1400.0f) * a_dt);
				}
			}
			// held arrow keys / W S: move around a zoomed page
			{
				float v = 0.0f;
				if (g_keyState[dik::Up] || g_keyState[dik::W]) {
					v += 1.0f;
				}
				if (g_keyState[dik::Down] || g_keyState[dik::S]) {
					v -= 1.0f;
				}
				if (v != 0.0f) {
					g_pan.y += v * S(1100.0f) * a_dt;
				}
			}
			if (g_screen != Screen::Reading) {
				return;
			}

			// ---- the bars: shown while the mouse moves, or near the top / bottom
			const float topH = S(54.0f), botH = S(64.0f);
			const bool  nearBars = g_m.pos.y < topH * 1.4f || g_m.pos.y > g_displayH - botH * 1.4f;
			const bool  wantUi = !ready || g_time - g_lastMoveAt < 2.2f || nearBars || g_scrubbing;
			g_uiAlpha += ((wantUi ? 1.0f : 0.0f) - g_uiAlpha) * (1.0f - std::exp(-a_dt * 9.0f));

			// ---- mouse: wheel zooms where it points, drag moves, a click on a side turns the page
			if (g_m.wheel != 0.0f && ready) {
				ZoomAt(g_zoom * std::pow(1.18f, g_m.wheel), g_m.pos);
			}
			if (g_m.pressed) {
				g_pressAt = g_m.pos;
				g_dragging = false;
				g_pressOnUi = g_uiAlpha > 0.3f && (g_m.pos.y < topH || g_m.pos.y > g_displayH - botH);
			}
			if (g_m.down && !g_pressOnUi && !g_scrubbing) {
				const ImVec2 d = g_m.pos - g_pressAt;
				if (!g_dragging && d.x * d.x + d.y * d.y > S(6.0f) * S(6.0f)) {
					g_dragging = true;
				}
				if (g_dragging) {
					g_pan += g_m.moved;
				}
			}
			if (g_m.released) {
				if (!g_dragging && !g_pressOnUi && !g_scrubbing && ready) {
					const bool dbl = g_time - g_lastReleaseAt < 0.32f && std::fabs(g_m.pos.x - g_lastReleasePos.x) < S(12.0f);
					const float x = g_m.pos.x / g_displayW;
					if (x < 0.33f) {
						ScreenSide(true);
					} else if (x > 0.67f) {
						ScreenSide(false);
					} else if (dbl) {
						if (g_zoom > 1.05f) {
							g_zoom = 1.0f;
							g_pan = {};
						} else {
							ZoomAt(2.5f, g_m.pos);
						}
					}
					g_lastReleaseAt = g_time;
					g_lastReleasePos = g_m.pos;
				}
				g_dragging = false;
				g_pressOnUi = false;
			}
			if (g_m.rightPressed) {
				BackOrClose();
				return;
			}

			// the page may have turned above: lay it out again
			const auto sp2 = Spreads();
			const int  s2 = ready ? mr::SpreadOf(sp2, g_page) : 0;
			base = ready && !sp2.empty() ? BaseLayout(sp2[s2]) : std::vector<Placed>{};
			ClampPan(base);

			// ---- backdrop and pages
			dl->AddRectFilled(ImVec2(0, 0), ImVec2(g_displayW, g_displayH), IM_COL32(6, 5, 9, static_cast<int>(cfg.backdropPct * 2.55f)));
			if (!g_book.error.empty()) {
				const std::string msg = F("reader.openerror", { { "error", g_book.error } });
				const float       wrap = g_displayW * 0.5f;
				const ImVec2      ts = TextSize(g_fBody, S(17.0f), msg, wrap);
				Text(dl, g_fBody, S(17.0f), center - ts * 0.5f, kText, msg, wrap);
			} else if (!ready) {
				const std::string msg = T("reader.loading");
				const ImVec2      ts = TextSize(g_fBody, S(17.0f), msg);
				Text(dl, g_fBody, S(17.0f), center - ts * 0.5f, kDim, msg);
			}
			for (const auto& p : base) {
				const ImVec2 a = ToScreen(p.a), b = ToScreen(p.b);
				// a soft shadow
				for (int i = 1; i <= 3; ++i) {
					const float o = S(4.0f) * i;
					dl->AddRectFilled(a - ImVec2(o, o), b + ImVec2(o, o), IM_COL32(0, 0, 0, 26), o);
				}
				const Tex* tex = nullptr;
				if (g_zoom > 1.15f) {
					if (const auto it = g_full.find(p.page); it != g_full.end()) {
						tex = &it->second;
					}
				}
				if (!tex) {
					if (const auto it = g_fit.find(p.page); it != g_fit.end()) {
						tex = &it->second;
					}
				}
				if (tex && tex->srv) {
					dl->AddImage(reinterpret_cast<ImTextureID>(tex->srv), a, b);
				} else {
					dl->AddRectFilled(a, b, IM_COL32(28, 26, 34, 255));
					const auto        err = g_pageErr.find(p.page);
					const std::string msg = err != g_pageErr.end() ? F("reader.pageerror", { { "error", err->second } }) : std::string(T("reader.loading"));
					const float       wrap = (std::max)(S(120.0f), (b.x - a.x) * 0.8f);
					const ImVec2      ts = TextSize(g_fSmall, S(14.0f), msg, wrap);
					Text(dl, g_fSmall, S(14.0f), (a + b) * 0.5f - ts * 0.5f, err != g_pageErr.end() ? IM_COL32(255, 150, 150, 255) : kDim, msg, wrap);
				}
			}

			// ---- top bar: title, page, buttons
			const float ua = g_uiAlpha;
			if (ua > 0.01f) {
				dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(g_displayW, topH * 1.6f), Alpha(IM_COL32(0, 0, 0, 200), ua), Alpha(IM_COL32(0, 0, 0, 200), ua),
					IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
				const float pad = S(20.0f);
				const float by = (topH - S(30.0f)) * 0.5f;

				// buttons, from the right
				float               x = g_displayW - pad;
				std::vector<std::pair<std::string, int>> buttons = { { T("reader.close"), 0 } };
				if (g_fromLibrary) {
					buttons.push_back({ T("reader.library"), 1 });
				}
				if (cfg.twoPages) {
					buttons.push_back({ T("reader.shift"), 2 });
				}
				buttons.push_back({ T(cfg.rightToLeft ? "reader.rtl" : "reader.ltr"), 3 });
				buttons.push_back({ T(cfg.twoPages ? "reader.twopages" : "reader.onepage"), 4 });
				float leftmost = x;
				for (const auto& [label, id] : buttons) {
					const float w = TextSize(g_fBody, S(14.0f), label).x + S(22.0f);
					x -= w;
					leftmost = x;
					if (Button(dl, ImVec2(x, by), label, ua, id == 2 && g_shift)) {
						switch (id) {
						case 0: CloseAll(); return;
						case 1: BackOrClose(); return;
						case 2: g_shift = !g_shift; break;
						case 3:
							cfg.rightToLeft = !cfg.rightToLeft;
							SaveReaderToggles();
							break;
						case 4:
							cfg.twoPages = !cfg.twoPages;
							SaveReaderToggles();
							break;
						default: break;
						}
					}
					x -= S(8.0f);
				}
				// title on the left, page in the middle
				std::string page;
				if (ready && !sp2.empty()) {
					const auto& c = sp2[s2];
					page = c.second >= 0 ? F("reader.pages", { { "first", std::to_string(c.first + 1) }, { "second", std::to_string(c.second + 1) }, { "pages", std::to_string(g_book.pageCount) } }) :
					                       F("reader.page", { { "page", std::to_string(c.first + 1) }, { "pages", std::to_string(g_book.pageCount) } });
				}
				const ImVec2      pts = TextSize(g_fBody, S(15.0f), page);
				const float       px = (std::min)(center.x - pts.x * 0.5f, leftmost - S(16.0f) - pts.x);
				const std::string title = g_book.series + "  \xC2\xB7  " + F("library.vol", { { "number", std::format("{:02}", g_book.number) } });
				const std::string shown = Fit(g_fTitle, S(19.0f), title, (std::max)(S(60.0f), px - pad - S(16.0f)));
				Text(dl, g_fTitle, S(19.0f), ImVec2(pad, (topH - S(19.0f)) * 0.5f), Alpha(kText, ua), shown);
				if (!page.empty()) {
					Text(dl, g_fBody, S(15.0f), ImVec2(px, (topH - pts.y) * 0.5f), Alpha(kDim, ua), page);
				}
			}

			// ---- bottom: progress bar you can drag along, and the hints
			if (ready && g_book.pageCount > 1) {
				const float  y0 = g_displayH - botH;
				dl->AddRectFilledMultiColor(ImVec2(0, y0 - botH * 0.6f), ImVec2(g_displayW, g_displayH), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
					Alpha(IM_COL32(0, 0, 0, 200), ua), Alpha(IM_COL32(0, 0, 0, 200), ua));
				const float  bx0 = g_displayW * 0.18f, bx1 = g_displayW * 0.82f;
				const float  by = y0 + S(20.0f);
				const ImVec2 hitA(bx0 - S(10.0f), by - S(12.0f)), hitB(bx1 + S(10.0f), by + S(12.0f));
				if (g_m.pressed && ua > 0.3f && Inside(g_m.pos, hitA, hitB)) {
					g_scrubbing = true;
					g_uiHit = true;
				}
				if (!g_m.down) {
					g_scrubbing = false;
				}
				const auto toPage = [&](float a_x) {
					float t = std::clamp((a_x - bx0) / (bx1 - bx0), 0.0f, 1.0f);
					if (cfg.rightToLeft) {
						t = 1.0f - t;  // right to left: the bar fills from the right, like the book
					}
					return static_cast<int>(std::lround(t * (g_book.pageCount - 1)));
				};
				if (g_scrubbing) {
					GoTo(toPage(g_m.pos.x), false);
				}
				const float shownPage = static_cast<float>(g_page) / (g_book.pageCount - 1);
				const float fx = cfg.rightToLeft ? bx1 - (bx1 - bx0) * shownPage : bx0 + (bx1 - bx0) * shownPage;
				if (ua > 0.01f) {
					dl->AddRectFilled(ImVec2(bx0, by - S(2.0f)), ImVec2(bx1, by + S(2.0f)), Alpha(IM_COL32(255, 255, 255, 46), ua), S(2.0f));
					dl->AddRectFilled(ImVec2((std::min)(fx, cfg.rightToLeft ? bx1 : bx0), by - S(2.0f)), ImVec2((std::max)(fx, cfg.rightToLeft ? bx1 : bx0), by + S(2.0f)),
						Alpha(kAccent, ua), S(2.0f));
					dl->AddCircleFilled(ImVec2(fx, by), S(g_scrubbing ? 7.5f : 6.0f), Alpha(kAccent, ua));
					const bool hoverBar = Inside(g_m.pos, hitA, hitB);
					if (hoverBar || g_scrubbing) {
						const std::string tip = std::to_string(toPage(g_m.pos.x) + 1);
						const ImVec2      ts = TextSize(g_fSmall, S(13.0f), tip);
						const ImVec2      tp(std::clamp(g_m.pos.x, bx0, bx1) - ts.x * 0.5f, by - S(28.0f));
						dl->AddRectFilled(tp - ImVec2(S(6.0f), S(3.0f)), tp + ts + ImVec2(S(6.0f), S(3.0f)), Alpha(IM_COL32(20, 18, 26, 235), ua), S(4.0f));
						Text(dl, g_fSmall, S(13.0f), tp, Alpha(kText, ua), tip);
					}
					if (cfg.showHints) {
						const std::string hint = T("reader.hints");
						const ImVec2      hs = TextSize(g_fSmall, S(13.0f), hint);
						Text(dl, g_fSmall, S(13.0f), ImVec2(center.x - hs.x * 0.5f, by + S(14.0f)), Alpha(kFaint, ua), hint);
					}
				}
			}

			// ---- a short message ("Last page")
			if (g_time - g_toastAt < 1.6f && !g_toast.empty()) {
				const float  a = std::clamp((1.6f - (g_time - g_toastAt)) / 0.4f, 0.0f, 1.0f);
				const ImVec2 ts = TextSize(g_fBody, S(16.0f), g_toast);
				const ImVec2 p(center.x - ts.x * 0.5f, g_displayH - botH - S(56.0f));
				dl->AddRectFilled(p - ImVec2(S(16.0f), S(9.0f)), p + ts + ImVec2(S(16.0f), S(9.0f)), Alpha(IM_COL32(20, 18, 26, 235), a), S(10.0f));
				dl->AddRect(p - ImVec2(S(16.0f), S(9.0f)), p + ts + ImVec2(S(16.0f), S(9.0f)), Alpha(IM_COL32(255, 126, 182, 120), a), S(10.0f), 0, S(1.0f));
				Text(dl, g_fBody, S(16.0f), p, Alpha(kText, a), g_toast);
			}
		}

		// ================================================================ the library
		std::vector<std::string> g_thumbWanted;  // this frame: covers on screen without one yet

		void DrawLibrary(float a_dt, const std::vector<Act>& a_acts, const Pad& a_pad)
		{
			if (g_entriesFrom != g_carriedVersion) {
				BuildEntries();
			}
			auto*        dl = ImGui::GetForegroundDrawList();
			const ImVec2 center(g_displayW * 0.5f, g_displayH * 0.5f);
			dl->AddRectFilled(ImVec2(0, 0), ImVec2(g_displayW, g_displayH), IM_COL32(6, 5, 9, static_cast<int>(cfg.backdropPct * 2.2f)));

			const ImVec2 pa(g_displayW * 0.08f, g_displayH * 0.07f), pb(g_displayW * 0.92f, g_displayH * 0.93f);
			dl->AddRectFilled(pa, pb, kPanel, S(14.0f));
			dl->AddRect(pa, pb, IM_COL32(255, 126, 182, 50), S(14.0f), 0, S(1.0f));

			// ---- header
			const float pad = S(28.0f);
			Text(dl, g_fBig, S(28.0f), pa + ImVec2(pad, S(22.0f)), kText, T("library.title"));
			const float tw = TextSize(g_fBig, S(28.0f), T("library.title")).x;
			int         withFile = 0;
			for (const auto& e : g_entries) {
				withFile += e.vol >= 0;
			}
			Text(dl, g_fBody, S(15.0f), pa + ImVec2(pad + tw + S(14.0f), S(32.0f)), kDim, F("library.count", { { "count", std::to_string(g_entries.size()) } }));

			bool  close = false, refresh = false;
			float bx = pb.x - pad;
			const float by = pa.y + S(24.0f);
			{
				const std::string c = T("library.close");
				bx -= TextSize(g_fBody, S(14.0f), c).x + S(22.0f);
				close = Button(dl, ImVec2(bx, by), c, 1.0f);
				bx -= S(8.0f);
				const std::string r = T("library.refresh");
				bx -= TextSize(g_fBody, S(14.0f), r).x + S(22.0f);
				refresh = Button(dl, ImVec2(bx, by), r, 1.0f);
				bx -= S(18.0f);
				// "show every file" tick box
				if (cfg.onlyCarried) {
					const std::string label = T("library.showall");
					const ImVec2      ls = TextSize(g_fBody, S(14.0f), label);
					const float       box = S(16.0f);
					const ImVec2      ba(bx - ls.x - box - S(8.0f), by + (S(30.0f) - box) * 0.5f);
					const ImVec2      hitB(bx, by + S(30.0f));
					const bool        hover = Inside(g_m.pos, ImVec2(ba.x, by), hitB);
					dl->AddRect(ba, ba + ImVec2(box, box), hover ? kAccent : IM_COL32(255, 255, 255, 90), S(4.0f), 0, S(1.5f));
					if (g_showAll) {
						dl->AddRectFilled(ba + ImVec2(S(4.0f), S(4.0f)), ba + ImVec2(box - S(4.0f), box - S(4.0f)), kAccent, S(2.0f));
					}
					Text(dl, g_fBody, S(14.0f), ImVec2(ba.x + box + S(8.0f), by + (S(30.0f) - ls.y) * 0.5f), hover ? kText : kDim, label);
					if (hover && g_m.pressed) {
						g_uiHit = true;
						g_showAll = !g_showAll;
						BuildEntries();
					}
				}
			}
			if (close) {
				CloseAll();
				return;
			}
			if (refresh) {
				Rescan();
				GatherCarried();
				ReleaseAll(g_thumbs);
				g_thumbErr.clear();
				BuildEntries();
			}

			// ---- the grid
			const ImVec2 ca(pa.x + pad, pa.y + S(82.0f)), cb(pb.x - pad, pb.y - S(46.0f));
			const float  tileW = S(128.0f), coverH = tileW * 1.5f, tileH = coverH + S(46.0f), gap = S(18.0f);
			const int    cols = (std::max)(1, static_cast<int>((cb.x - ca.x + gap) / (tileW + gap)));

			struct TilePos
			{
				int    entry;
				ImVec2 a;  // in content space (before scrolling)
			};
			std::vector<TilePos> tiles;
			std::vector<std::pair<float, std::string>> headers;
			float y = 0.0f;
			for (std::size_t i = 0; i < g_entries.size();) {
				const auto& key = g_entries[i].seriesKey;
				std::size_t j = i;
				while (j < g_entries.size() && g_entries[j].seriesKey == key) {
					++j;
				}
				headers.push_back({ y, g_entries[i].series });
				y += S(34.0f);
				for (std::size_t k = i; k < j; ++k) {
					const int c = static_cast<int>(k - i) % cols;
					if (c == 0 && k != i) {
						y += tileH + gap;
					}
					tiles.push_back({ static_cast<int>(k), ImVec2(c * (tileW + gap), y) });
				}
				y += tileH + gap * 1.6f;
				i = j;
			}
			const float contentH = y;
			const float viewH = cb.y - ca.y;

			// keyboard / controller: move a selection around the grid
			int sel = g_libSel;
			const auto move = [&](int a_d) {
				if (tiles.empty()) {
					return;
				}
				g_libSelVisible = true;
				sel = sel < 0 ? 0 : std::clamp(sel + a_d, 0, static_cast<int>(tiles.size()) - 1);
			};
			const auto moveRow = [&](int a_dir) {  // to the nearest tile in the row above / below
				if (tiles.empty()) {
					return;
				}
				g_libSelVisible = true;
				if (sel < 0) {
					sel = 0;
					return;
				}
				const ImVec2 at = tiles[sel].a;
				int          best = sel;
				float        bestD = FLT_MAX;
				for (int t = 0; t < static_cast<int>(tiles.size()); ++t) {
					const float dy = tiles[t].a.y - at.y;
					if ((a_dir > 0 && dy <= 1.0f) || (a_dir < 0 && dy >= -1.0f)) {
						continue;
					}
					const float d = std::fabs(dy) * 4.0f + std::fabs(tiles[t].a.x - at.x);
					if (d < bestD) {
						bestD = d;
						best = t;
					}
				}
				sel = best;
			};
			bool confirm = false;
			for (const Act a : a_acts) {
				switch (a) {
				case Act::ScreenLeft: move(-1); break;
				case Act::ScreenRight: move(+1); break;
				case Act::Up: moveRow(-1); break;
				case Act::Down: moveRow(+1); break;
				case Act::Confirm: confirm = true; break;
				case Act::Back:
				case Act::Close:
				case Act::LibraryKey: CloseAll(); return;
				default: break;
				}
			}
			if (a_pad.present) {
				static float repeatAt = 0.0f;
				const bool   l = a_pad.lx < -0.5f || (a_pad.held & XINPUT_GAMEPAD_DPAD_LEFT), r = a_pad.lx > 0.5f || (a_pad.held & XINPUT_GAMEPAD_DPAD_RIGHT);
				const bool   u = a_pad.ly > 0.5f || (a_pad.held & XINPUT_GAMEPAD_DPAD_UP), d = a_pad.ly < -0.5f || (a_pad.held & XINPUT_GAMEPAD_DPAD_DOWN);
				const bool   any = l || r || u || d;
				const bool   fresh = a_pad.pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT | XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN);
				static bool  stickWas = false;
				const bool   stickNow = std::fabs(a_pad.lx) > 0.5f || std::fabs(a_pad.ly) > 0.5f;
				if (any && (fresh || (stickNow && !stickWas) || g_time >= repeatAt)) {
					repeatAt = g_time + ((fresh || (stickNow && !stickWas)) ? 0.38f : 0.11f);
					if (l) {
						move(-1);
					} else if (r) {
						move(+1);
					} else if (u) {
						moveRow(-1);
					} else if (d) {
						moveRow(+1);
					}
				}
				stickWas = stickNow;
				if (a_pad.pressed & XINPUT_GAMEPAD_A) {
					confirm = true;
				}
				if (a_pad.pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
					CloseAll();
					return;
				}
				g_libScrollTarget -= a_pad.ry * S(1200.0f) * a_dt;
			}
			if (g_m.moving) {
				g_libSelVisible = false;  // the mouse is in charge again
			}
			if (sel != g_libSel && sel >= 0) {
				g_libSel = sel;
				// keep it in view
				const float ty = tiles[sel].a.y;
				if (ty < g_libScrollTarget) {
					g_libScrollTarget = ty - S(34.0f);
				} else if (ty + tileH > g_libScrollTarget + viewH) {
					g_libScrollTarget = ty + tileH - viewH + gap;
				}
			}

			// scrolling (wheel, smooth)
			if (g_m.wheel != 0.0f) {
				g_libScrollTarget -= g_m.wheel * S(120.0f);
			}
			g_libScrollTarget = std::clamp(g_libScrollTarget, 0.0f, (std::max)(0.0f, contentH - viewH));
			g_libScroll += (g_libScrollTarget - g_libScroll) * (1.0f - std::exp(-a_dt * 16.0f));

			dl->PushClipRect(ca, cb, true);
			g_thumbWanted.clear();
			for (const auto& [hy, name] : headers) {
				const float sy = ca.y + hy - g_libScroll;
				if (sy > cb.y || sy + S(30.0f) < ca.y) {
					continue;
				}
				Text(dl, g_fTitle, S(19.0f), ImVec2(ca.x, sy), kText, Fit(g_fTitle, S(19.0f), name, cb.x - ca.x));
				dl->AddLine(ImVec2(ca.x, sy + S(27.0f)), ImVec2(cb.x, sy + S(27.0f)), IM_COL32(255, 255, 255, 18), S(1.0f));
			}
			int hovered = -1;
			for (int t = 0; t < static_cast<int>(tiles.size()); ++t) {
				const auto&  e = g_entries[tiles[t].entry];
				const ImVec2 a = ca + tiles[t].a - ImVec2(0.0f, g_libScroll);
				const ImVec2 b = a + ImVec2(tileW, tileH);
				if (b.y < ca.y || a.y > cb.y) {
					continue;
				}
				const bool hover = Inside(g_m.pos, a, b) && Inside(g_m.pos, ca, cb) && !g_libSelVisible;
				const bool selected = g_libSelVisible && t == g_libSel;
				if (hover) {
					hovered = t;
				}
				const bool   hasFile = e.vol >= 0;
				const ImVec2 coverA = a, coverB = a + ImVec2(tileW, coverH);
				const float  lift = (hover || selected) ? S(3.0f) : 0.0f;
				const ImVec2 la = coverA - ImVec2(0, lift), lb = coverB - ImVec2(0, lift);
				dl->AddRectFilled(la + ImVec2(S(3.0f), S(5.0f)), lb + ImVec2(S(3.0f), S(5.0f)), IM_COL32(0, 0, 0, 90), S(6.0f));
				dl->AddRectFilled(la, lb, (hover || selected) ? kCardHover : kCard, S(6.0f));
				std::string id = hasFile ? g_lib.volumes[e.vol].id : std::string();
				if (hasFile) {
					if (const auto it = g_thumbs.find(id); it != g_thumbs.end() && it->second.srv) {
						// cover, cropped to the tile's shape
						const float ta = static_cast<float>(it->second.w) / (std::max)(1, it->second.h);
						const float tile = tileW / coverH;
						ImVec2      uv0(0, 0), uv1(1, 1);
						if (ta > tile) {  // wider: crop the sides (keep the right half for a wide cover: the front of a right-to-left book)
							const float keep = tile / ta;
							uv0.x = 1.0f - keep;
						} else {
							const float keep = ta / tile;
							uv0.y = (1.0f - keep) * 0.5f;
							uv1.y = uv0.y + keep;
						}
						dl->AddImageRounded(reinterpret_cast<ImTextureID>(it->second.srv), la, lb, uv0, uv1, IM_COL32_WHITE, S(6.0f));
					} else {
						if (!g_thumbErr.contains(id)) {
							g_thumbWanted.push_back(id);
						}
						const std::string n = std::format("{:02}", e.number);
						const ImVec2      ns = TextSize(g_fBig, S(28.0f), n);
						Text(dl, g_fBig, S(28.0f), (la + lb) * 0.5f - ns * 0.5f, kFaint, n);
					}
				} else {
					const std::string n = std::format("{:02}", e.number);
					const ImVec2      ns = TextSize(g_fBig, S(28.0f), n);
					Text(dl, g_fBig, S(28.0f), (la + lb) * 0.5f - ns * 0.5f - ImVec2(0, S(10.0f)), IM_COL32(90, 84, 100, 255), n);
					const std::string nf = T("library.nofile");
					const ImVec2      fs2 = TextSize(g_fSmall, S(13.0f), nf);
					Text(dl, g_fSmall, S(13.0f), (la + lb) * 0.5f - fs2 * 0.5f + ImVec2(0, S(20.0f)), kFaint, nf);
				}
				if (hover || selected) {
					dl->AddRect(la, lb, kAccent, S(6.0f), 0, S(2.0f));
				}
				// progress
				if (hasFile) {
					const int  pages = g_progress.PageCount(id);
					const bool done = g_progress.Finished(id);
					if (pages > 1 && (g_progress.Get(id) > 0 || done)) {
						const float f = done ? 1.0f : std::clamp(static_cast<float>(g_progress.Get(id) + 1) / pages, 0.0f, 1.0f);
						dl->AddRectFilled(ImVec2(la.x + S(6.0f), lb.y - S(9.0f)), ImVec2(lb.x - S(6.0f), lb.y - S(5.0f)), IM_COL32(0, 0, 0, 150), S(2.0f));
						dl->AddRectFilled(ImVec2(la.x + S(6.0f), lb.y - S(9.0f)), ImVec2(la.x + S(6.0f) + (tileW - S(12.0f)) * f, lb.y - S(5.0f)), kAccent, S(2.0f));
					}
					if (done) {
						const std::string r = T("library.finished");
						const ImVec2      rs = TextSize(g_fSmall, S(12.0f), r);
						const ImVec2      rp(lb.x - rs.x - S(12.0f), la.y + S(8.0f));
						dl->AddRectFilled(rp - ImVec2(S(5.0f), S(2.0f)), rp + rs + ImVec2(S(5.0f), S(2.0f)), kAccent, S(4.0f));
						Text(dl, g_fSmall, S(12.0f), rp, IM_COL32(30, 10, 22, 255), r);
					}
				}
				// label
				const std::string vol = F("library.vol", { { "number", std::format("{:02}", e.number) } });
				Text(dl, g_fBody, S(14.0f), ImVec2(a.x, coverB.y + S(8.0f)), hasFile ? kText : kFaint, vol);
				if (hasFile) {
					const int pages = g_progress.PageCount(id);
					if (pages > 0 && !g_progress.Finished(id) && g_progress.Get(id) > 0) {
						Text(dl, g_fSmall, S(12.0f), ImVec2(a.x, coverB.y + S(26.0f)), kFaint,
							F("library.progress", { { "page", std::to_string(g_progress.Get(id) + 1) }, { "pages", std::to_string(pages) } }));
					}
				}
			}
			dl->PopClipRect();

			// empty
			if (g_entries.empty()) {
				const bool        noFiles = g_lib.volumes.empty();
				const std::string msg = T(noFiles || g_showAll || !cfg.onlyCarried ? "library.empty.files" : "library.empty.carry");
				const float       wrap = (cb.x - ca.x) * 0.7f;
				const ImVec2      ms = TextSize(g_fBody, S(16.0f), msg, wrap);
				const ImVec2      mp((ca.x + cb.x) * 0.5f - ms.x * 0.5f, (ca.y + cb.y) * 0.5f - ms.y);
				Text(dl, g_fBody, S(16.0f), mp, kDim, msg, wrap);
				if (noFiles || g_showAll || !cfg.onlyCarried) {
					const std::string ex = T("library.example");
					const ImVec2      es = TextSize(g_fBody, S(15.0f), ex);
					Text(dl, g_fBody, S(15.0f), ImVec2((ca.x + cb.x) * 0.5f - es.x * 0.5f, mp.y + ms.y + S(16.0f)), kAccent, ex);
				}
			}

			// footer hint / tooltip for a volume with no file
			const int tip = hovered >= 0 ? hovered : (g_libSelVisible ? g_libSel : -1);
			if (tip >= 0 && tip < static_cast<int>(tiles.size()) && g_entries[tiles[tip].entry].vol < 0) {
				const auto&       e = g_entries[tiles[tip].entry];
				const std::string folder = "Data\\MangaReader\\" + e.bookSeries + "\\";
				const std::string t = F("library.nofile.tip", { { "folder", folder } });
				Text(dl, g_fSmall, S(13.0f), ImVec2(ca.x, pb.y - S(34.0f)), kAccent, t);
			} else {
				Text(dl, g_fSmall, S(13.0f), ImVec2(ca.x, pb.y - S(32.0f)), kFaint, T("library.hint"));
			}

			// open
			int open = -1;
			if (hovered >= 0 && g_m.pressed && !g_uiHit) {
				open = hovered;
			}
			if (confirm && g_libSel >= 0 && g_libSel < static_cast<int>(tiles.size())) {
				open = g_libSel;
			}
			if (open >= 0) {
				const auto& e = g_entries[tiles[open].entry];
				if (e.vol >= 0) {
					const mr::Volume v = g_lib.volumes[e.vol];
					OpenVolume(v, true);
				}
			}
			if (g_m.rightPressed) {
				CloseAll();
			}
		}

		// ================================================================ loader: what to ask for, and what came back
		void TakeResults()
		{
			Loader::Result r;
			while (Loader::Take(r)) {
				const auto& q = r.request;
				switch (q.kind) {
				case Loader::Kind::Open:
					if (q.volume != g_book.id) {
						break;
					}
					if (r.ok) {
						g_book.pageCount = r.pageCount;
						g_book.wide.assign(static_cast<std::size_t>(r.pageCount), -1);
						g_book.size.assign(static_cast<std::size_t>(r.pageCount), ImVec2(0, 0));
						g_page = std::clamp(g_page, 0, r.pageCount - 1);
						RememberPage();
					} else {
						g_book.pageCount = 0;
						g_book.error = r.error;
					}
					break;
				case Loader::Kind::Probe:
				case Loader::Kind::Page:
					if (q.volume != g_book.id || q.page < 0 || q.page >= static_cast<int>(g_book.size.size())) {
						break;
					}
					if (r.w > 0 && r.h > 0) {
						g_book.size[q.page] = ImVec2(static_cast<float>(r.w), static_cast<float>(r.h));
						g_book.wide[q.page] = r.w > r.h * 1.08f ? 1 : 0;
					}
					if (q.kind == Loader::Kind::Page) {
						if (r.ok) {
							g_ready.push_back(std::move(r));
						} else {
							g_pageErr[q.page] = r.error;
						}
					} else if (!r.ok && q.kind == Loader::Kind::Probe) {
						g_book.wide[q.page] = 0;  // can't tell: treat as a normal page
					}
					break;
				case Loader::Kind::Thumb:
					if (r.ok) {
						g_ready.push_back(std::move(r));
					} else {
						g_thumbErr[q.volume] = r.error;
						spdlog::warn("Cover of {}: {}", q.volume, r.error);
					}
					break;
				}
			}
			// a few textures a frame, so a burst of pages never stutters
			for (int n = 0; n < 3 && !g_ready.empty(); ++n) {
				auto res = std::move(g_ready.front());
				g_ready.pop_front();
				const auto& q = res.request;
				const auto& img = res.image;
				if (img.rgba.empty() || img.w <= 0 || img.h <= 0) {
					continue;
				}
				Tex t{ MakeSRV(img.rgba.data(), img.w, img.h), img.w, img.h };
				if (!t.srv) {
					continue;
				}
				if (q.kind == Loader::Kind::Thumb) {
					auto& slot = g_thumbs[q.volume];
					Release(slot);
					slot = t;
				} else if (q.volume == g_book.id) {
					auto& slot = (q.level == 1 ? g_full : g_fit)[q.page];
					Release(slot);
					slot = t;
				} else {
					Release(t);
				}
			}
		}

		bool InReady(const Loader::Request& a_r)
		{
			return std::ranges::any_of(g_ready, [&](const Loader::Result& r) { return r.request.Same(a_r); });
		}

		void AskLoader()
		{
			std::vector<Loader::Request> want;
			const int                    fitW = static_cast<int>(g_displayW), fitH = static_cast<int>(g_displayH);
			if (g_screen == Screen::Reading && !g_book.id.empty() && g_book.error.empty()) {
				Loader::Request base;
				base.volume = g_book.id;
				base.path = g_book.path;
				if (g_book.pageCount < 0) {
					base.kind = Loader::Kind::Open;
					want.push_back(base);
				} else if (g_book.pageCount > 0) {
					const auto sp = Spreads();
					const int  s = mr::SpreadOf(sp, g_page);
					const auto addPage = [&](int a_page, int a_level) {
						if (a_page < 0 || a_page >= g_book.pageCount || g_pageErr.contains(a_page)) {
							return;
						}
						auto& map = a_level == 1 ? g_full : g_fit;
						if (map.contains(a_page)) {
							return;
						}
						Loader::Request r = base;
						r.kind = Loader::Kind::Page;
						r.page = a_page;
						r.level = a_level;
						r.maxW = a_level == 1 ? 0 : fitW;
						r.maxH = a_level == 1 ? 0 : fitH;
						if (!InReady(r)) {
							want.push_back(std::move(r));
						}
					};
					const auto addSpread = [&](int a_s, int a_level) {
						if (a_s < 0 || a_s >= static_cast<int>(sp.size())) {
							return;
						}
						addPage(sp[a_s].first, a_level);
						addPage(sp[a_s].second, a_level);
					};
					addSpread(s, 0);
					if (g_zoom > 1.15f) {
						addSpread(s, 1);
					}
					addSpread(s + 1, 0);
					addSpread(s - 1, 0);
					addSpread(s + 2, 0);
					// sizes of the pages not seen yet: which ones are double pages (forward first)
					for (int p = g_page; p < g_book.pageCount; ++p) {
						if (g_book.wide[p] < 0 && !g_fit.contains(p)) {
							Loader::Request r = base;
							r.kind = Loader::Kind::Probe;
							r.page = p;
							want.push_back(std::move(r));
						}
					}
					for (int p = g_page - 1; p >= 0; --p) {
						if (g_book.wide[p] < 0 && !g_fit.contains(p)) {
							Loader::Request r = base;
							r.kind = Loader::Kind::Probe;
							r.page = p;
							want.push_back(std::move(r));
						}
					}

					// let go of pages far from here
					std::set<int> keep;
					for (int k = s - 2; k <= s + 3; ++k) {
						if (k >= 0 && k < static_cast<int>(sp.size())) {
							keep.insert(sp[k].first);
							if (sp[k].second >= 0) {
								keep.insert(sp[k].second);
							}
						}
					}
					for (auto it = g_fit.begin(); it != g_fit.end();) {
						if (!keep.contains(it->first)) {
							Release(it->second);
							it = g_fit.erase(it);
						} else {
							++it;
						}
					}
					for (auto it = g_full.begin(); it != g_full.end();) {
						const bool onScreen = it->first == sp[s].first || it->first == sp[s].second;
						if (!onScreen) {
							Release(it->second);
							it = g_full.erase(it);
						} else {
							++it;
						}
					}
				}
			} else if (g_screen == Screen::Library) {
				for (const auto& id : g_thumbWanted) {
					const auto* v = g_lib.FindById(id);
					if (!v) {
						continue;
					}
					Loader::Request r;
					r.kind = Loader::Kind::Thumb;
					r.volume = id;
					r.path = v->path;
					r.maxW = static_cast<int>(S(256.0f));
					r.maxH = static_cast<int>(S(384.0f));
					if (!InReady(r)) {
						want.push_back(std::move(r));
					}
				}
			}
			const bool same = want.size() == g_lastWant.size() && std::equal(want.begin(), want.end(), g_lastWant.begin(), [](const auto& a, const auto& b) { return a.Same(b); });
			if (!same) {
				g_lastWant = want;
				Loader::Want(std::move(want));
			}
		}

		// ================================================================ a book opened in the Pip-Boy
		void HandleOpenRequest()
		{
			std::optional<OpenRequest> req;
			{
				std::lock_guard lk(g_reqMtx);
				req.swap(g_openRequest);
			}
			if (!req) {
				return;
			}
			if (!g_libScanned || !g_lib.Find(req->series, req->volume)) {
				Rescan();  // a file put in since the last look
			}
			const auto* v = g_lib.Find(req->series, req->volume);
			if (!v) {
				spdlog::info("No file for {}: looked for a folder named \"{}\" in Data\\MangaReader (spaces, capitals and punctuation don't matter) with volume {} in it",
					req->book, req->series, req->volume);
				if (req->fromCollector) {
					Notify(F("hud.nofile", { { "book", req->book }, { "series", req->series } }));
				}
				return;
			}
			const mr::Volume copy = *v;
			OpenVolume(copy, false);
			// the game's own book screen (if it opened one for a book with no text): away
			if (auto* t = F4SE::GetTaskInterface()) {
				t->AddTask([]() {
					Fenced(g_gameStateBroken, []() {
						if (MenuOpen("BookMenu")) {
							if (auto* q = RE::UIMessageQueue::GetSingleton()) {
								q->AddMessage(RE::BSFixedString("BookMenu"), RE::UI_MESSAGE_TYPE::kHide);
							}
						}
						return true;
					}, "HideBookMenu");
				});
			}
		}
	}

	// ==================================================================== public
	void LoadSettings()
	{
		std::error_code ec;
		g_iniPath = ToUtf8(fs::absolute(fs::path(L"Data\\F4SE\\Plugins\\MangaReader.ini"), ec).wstring());
		cfg.libraryVk = ReadInt("General", "iLibraryKey", VK_HOME, 0, 255);
		cfg.openFromPipBoy = ReadBool("General", "bOpenFromPipBoy", true);
		cfg.onlyCarried = ReadBool("General", "bOnlyCarried", true);
		cfg.allowInCombat = ReadBool("General", "bAllowInCombat", false);
		cfg.controller = ReadBool("General", "bController", true);
		cfg.mouseSpeed = ReadFloat("General", "fMouseSpeed", 1.0f, 0.1f, 10.0f);
		{
			char buf[32]{};
			::GetPrivateProfileStringA("General", "sLanguage", "", buf, sizeof buf, g_iniPath.c_str());
			cfg.language = buf;
		}
		cfg.twoPages = ReadBool("Reader", "bTwoPages", true);
		cfg.rightToLeft = ReadBool("Reader", "bRightToLeft", true);
		cfg.backdropPct = ReadInt("Reader", "iBackdropOpacity", 92, 0, 100);
		cfg.showHints = ReadBool("Reader", "bShowHints", true);
		cfg.resetZoomOnTurn = ReadBool("Reader", "bResetZoomOnTurn", true);
		cfg.uiScale = ReadFloat("Reader", "fUIScale", 1.0f, 0.6f, 2.0f);
		dbg.hookPresent = ReadBool("Debug", "bHookPresent", true);
		dbg.blockInput = ReadBool("Debug", "bBlockInput", true);
		dbg.logInput = ReadBool("Debug", "bLogInput", false);
		dbg.lowLevelHooks = ReadBool("Debug", "bLowLevelHooks", true);
		g_libraryDik = VirtualKeyToDIK(cfg.libraryVk);
		spdlog::info("INI: {} ({})", g_iniPath, fs::exists(fs::path(FromUtf8(g_iniPath)), ec) ? "found" : "NOT FOUND - using defaults");
		spdlog::info("Library key: {} ({}), open from the Pip-Boy: {}, two pages: {}, right to left: {}", KeyName(cfg.libraryVk), cfg.libraryVk, cfg.openFromPipBoy,
			cfg.twoPages, cfg.rightToLeft);
	}

	const DebugSwitches& GetDebugSwitches() { return dbg; }

	bool InstallInput()
	{
		return Input::Install(&OnInputEvent, dbg.lowLevelHooks);
	}

	void OnDataLoaded()
	{
		mr::lang::Load(cfg.language);
		g_progress.Load(kProgressFile);
		Loader::Start();
		Rescan();

		const bool equip = Fenced(g_equipBroken, []() {
			auto* src = RE::TESEquipEvent::GetEventSource();
			if (!src) {
				return false;
			}
			if (!g_equipSink) {
				g_equipSink = new EquipSink();
			}
			src->RegisterSink(g_equipSink);
			return true;
		}, "RegisterEquip");
		spdlog::info(equip ? "Listening for books opened in the Pip-Boy" : "Could not listen for books opened in the Pip-Boy - use the library key instead");

		const bool keys = Fenced(g_gameKeysBroken, []() {
			auto* mc = RE::MenuControls::GetSingleton();
			if (!mc) {
				return false;
			}
			if (!g_gameKeys) {
				g_gameKeys = new GameKeys();
			}
			mc->RegisterHandler(g_gameKeys);
			return true;
		}, "RegisterGameKeys");
		spdlog::info(keys ? "Keys: listening to the game's own input events too" : "Keys: couldn't listen to the game's input events");
	}

	void OnGameLoaded()
	{
		g_gameLoaded = true;
		Input::Rehook(1);
	}

	int SehFilter(EXCEPTION_POINTERS* a_info, const char* a_where)
	{
		const auto* rec = a_info ? a_info->ExceptionRecord : nullptr;
		const auto  addr = rec ? reinterpret_cast<std::uintptr_t>(rec->ExceptionAddress) : 0;
		HMODULE     mod = nullptr;
		wchar_t     modPath[MAX_PATH]{};
		if (addr && ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(addr), &mod)) {
			::GetModuleFileNameW(mod, modPath, MAX_PATH);
		}
		const auto offset = mod ? addr - reinterpret_cast<std::uintptr_t>(mod) : addr;
		spdlog::critical("CRASH CAUGHT in {}: exception 0x{:08X} at {}+0x{:X} - this part is now switched off so the game keeps running", a_where,
			rec ? static_cast<std::uint32_t>(rec->ExceptionCode) : 0u, ToUtf8(fs::path(modPath).filename().wstring()), offset);
		return EXCEPTION_EXECUTE_HANDLER;
	}

	void OnPresent(IDXGISwapChain* a_sc)
	{
		if (!g_sc) {
			DXGI_SWAP_CHAIN_DESC desc{};
			if (FAILED(a_sc->GetDesc(&desc)) || !desc.OutputWindow) {
				return;
			}
			if (FAILED(a_sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) || !g_dev) {
				return;
			}
			g_dev->GetImmediateContext(&g_ctx);
			g_sc = a_sc;
			spdlog::info("Attached to the game's swap chain ({}x{})", desc.BufferDesc.Width, desc.BufferDesc.Height);
		}
		if (a_sc != g_sc) {
			return;
		}

		PollKeys();
		const auto now = std::chrono::steady_clock::now();
		float      dt = g_lastFrame.time_since_epoch().count() ? std::chrono::duration<float>(now - g_lastFrame).count() : 1.0f / 60.0f;
		g_lastFrame = now;
		dt = std::clamp(dt, 1.0f / 1000.0f, 0.25f);
		g_time += dt;

		// ---- requests from the other threads
		const bool menusBlock = Fenced(g_gameStateBroken, []() { return BlockedByMenusRaw(); }, "Menus");
		HandleOpenRequest();
		{
			// the library key with nothing open
			std::vector<InputMsg> keep;
			bool                  openLib = false;
			{
				std::lock_guard lk(g_inputMtx);
				if (g_screen == Screen::Closed) {
					for (const auto& m : g_input) {
						if (m.kind == InputMsg::Kind::Action && m.act == Act::OpenLibrary) {
							openLib = true;
						}
					}
					g_input.clear();
				}
			}
			if (openLib && g_gameLoaded && !menusBlock) {
				if (!cfg.allowInCombat && PlayerInCombat()) {
					Notify(T("hud.combat"));
				} else {
					OpenLibrary();
				}
			}
		}
		// loading screen, main menu, combat: close
		if (g_screen != Screen::Closed) {
			if (menusBlock || !g_gameLoaded) {
				CloseAll();
			} else if (!cfg.allowInCombat && PlayerInCombat()) {
				static float lastCheck = 0.0f;
				if (g_time - lastCheck > 0.5f) {
					lastCheck = g_time;
					Notify(T("hud.combat"));
					CloseAll();
				}
			}
		}
		ApplyOpen(g_screen != Screen::Closed);

		// progress: saved a moment after the last page turn
		if (g_progressDirty && g_time - g_progressDirtyAt > 1.5f) {
			SaveProgressAsync();
		}

		if (g_screen == Screen::Closed) {
			if (!g_fit.empty() || !g_thumbs.empty() || !g_ready.empty()) {
				CloseAll();
			}
			// leave results waiting for nothing behind
			Loader::Result drop;
			while (Loader::Take(drop)) {
			}
			return;
		}
		if (g_imguiFailed) {
			return;
		}

		ID3D11Texture2D* back = nullptr;
		if (FAILED(a_sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) {
			return;
		}
		D3D11_TEXTURE2D_DESC bd{};
		back->GetDesc(&bd);
		const bool sizeChanged = std::fabs(g_displayH - static_cast<float>(bd.Height)) > 0.5f || std::fabs(g_displayW - static_cast<float>(bd.Width)) > 0.5f;
		g_displayW = static_cast<float>(bd.Width);
		g_displayH = static_cast<float>(bd.Height);
		if (!g_imguiReady) {
			if (!InitImGui()) {
				g_imguiFailed = true;
				spdlog::error("ImGui failed to start - the reader can't be shown");
				back->Release();
				return;
			}
			g_imguiReady = true;
		} else if (sizeChanged) {
			g_pendingFonts = true;
			ReleaseAll(g_fit);  // made for the old screen size
		}
		if (g_pendingFonts) {
			g_pendingFonts = false;
			ApplyFonts();
		}

		TakeResults();
		const auto acts = DrainInput();
		const Pad  pad = ReadPad();

		auto& io = ImGui::GetIO();
		io.DisplaySize = ImVec2(g_displayW, g_displayH);
		io.DeltaTime = dt;
		io.MouseDrawCursor = true;
		io.AddMousePosEvent(g_mouse.x, g_mouse.y);

		ImGui_ImplDX11_NewFrame();
		ImGui::NewFrame();
		if (g_screen == Screen::Library) {
			DrawLibrary(dt, acts, pad);
		} else if (g_screen == Screen::Reading) {
			DrawReader(dt, acts, pad);
		}
		if (g_screen != Screen::Closed) {
			AskLoader();
		}
		io.MouseDrawCursor = g_screen != Screen::Closed;
		ImGui::Render();

		ID3D11RenderTargetView* rtv = nullptr;
		g_dev->CreateRenderTargetView(back, nullptr, &rtv);
		back->Release();
		if (rtv) {
			g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
			rtv->Release();
		}
	}
}
