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
#include "Settings.h"

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include "HudDraw.h"

#include <imgui_impl_dx11.h>

#include <Xinput.h>

#include <cfloat>
#include <set>
#include <span>
namespace fs = std::filesystem;


namespace Reader
{
	namespace
	{
		using mr::F;
		using mr::T;

		Settings::Data& Cfg() { return Settings::Get(); }
		DebugSwitches   g_dbg;                     // [Debug]: read once at plugin load
		std::atomic<bool> g_openFromPipBoy{ true };  // for the game's thread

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

		std::string Upper(std::string a_s)
		{
			for (auto& c : a_s) {
				if (c >= 'a' && c <= 'z') {
					c = static_cast<char>(c - 'a' + 'A');
				}
			}
			return a_s;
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
			constexpr std::uint32_t A = 0x1E, D = 0x20, W = 0x11, S = 0x1F, T = 0x14, R = 0x13, G = 0x22, Z = 0x2C, H = 0x23;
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
			ToggleControls,  // H: hide / show the reader's bars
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
			if (g_dbg.logInput && a_e.kind != Input::Kind::MouseMove) {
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
			case dik::H: act = Act::ToggleControls; break;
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
			std::string label;  // the volume as the book writes it
		};
		std::mutex                 g_reqMtx;
		std::optional<OpenRequest> g_openRequest;

		bool IEquals(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
		}

		void OnEquipRaw(const RE::TESEquipEvent& a_e)
		{
			if (!a_e.equipped || !g_openFromPipBoy) {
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
			g_openRequest = OpenRequest{ parsed->series, parsed->volume, name, fromCollector, parsed->label };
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
		bool                 g_imguiReady = false, g_imguiFailed = false;
		float                g_displayW = 1920.0f, g_displayH = 1080.0f;
		float                g_time = 0.0f;
		std::chrono::steady_clock::time_point g_lastFrame{};

		ImFont* g_fBold = nullptr;  // Barlow Condensed SemiBold: titles, labels, numbers
		ImFont* g_fMed = nullptr;   // Barlow Condensed Medium: second lines, notes
		float   g_fontBuiltFor = 0.0f;  // the unit the fonts were last made for

		// The window being drawn: its rectangle, and its unit (1 design pixel; the text size setting scales it)
		struct Win
		{
			ImVec2 a, b;
			float  u = 1.0f;
		};
		Win g_win;
		float U(float a_px) { return a_px * g_win.u; }

		ImVec2 TextSize(ImFont* a_f, float a_size, std::string_view a_t, float a_wrap = 0.0f)
		{
			return a_f->CalcTextSizeA(a_size, FLT_MAX, a_wrap, a_t.data(), a_t.data() + a_t.size());
		}

		// Letters past Latin (Cyrillic, Greek, Chinese, Japanese, Korean...): Barlow Condensed has none, so the fonts take
		// them from Windows' own fonts. Only the letters actually shown are added; a new one rebuilds the fonts.
		std::set<ImWchar> g_seenChars;
		bool              g_fontsNeedRebuild = false;

		void NoteText(std::string_view a_t)
		{
			const auto* p = reinterpret_cast<const unsigned char*>(a_t.data());
			const auto* e = p + a_t.size();
			while (p < e) {
				std::uint32_t c = *p;
				int           n = 1;
				if (c >= 0xF0) {
					n = 4;
					c &= 0x07;
				} else if (c >= 0xE0) {
					n = 3;
					c &= 0x0F;
				} else if (c >= 0xC0) {
					n = 2;
					c &= 0x1F;
				}
				for (int i = 1; i < n && p + i < e; ++i) {
					c = (c << 6) | (p[i] & 0x3F);
				}
				p += n;
				if (c >= 0x250 && c <= 0xFFFF && g_seenChars.insert(static_cast<ImWchar>(c)).second) {
					g_fontsNeedRebuild = true;
				}
			}
		}

		void Text(ImDrawList* a_dl, ImFont* a_f, float a_size, ImVec2 a_p, ImU32 a_col, std::string_view a_t, float a_wrap = 0.0f)
		{
			NoteText(a_t);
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

		ImU32 Accent(float a_a = 1.0f) { return static_cast<ImU32>(Settings::AccentColour(static_cast<std::uint8_t>(std::clamp(a_a, 0.0f, 1.0f) * 255.0f))); }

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
			std::string              label;           // "01", "1-2"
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
			return mr::BuildSpreads(g_book.wide, Cfg().twoPages, g_shift);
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

		void OpenVolume(const mr::Volume& a_v, bool a_fromLibrary, const std::string& a_label = {})
		{
			CloseBook();
			g_book.id = a_v.id;
			g_book.path = a_v.path;
			g_book.series = a_v.series;
			g_book.number = a_v.number;
			g_book.label = a_label.empty() ? std::format("{:02}", a_v.number) : a_label;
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

		// ================================================================ the collection: every manga book in the game
		// Built once the game's data has loaded (main thread), read by the render thread after that.
		struct CollectionVolume
		{
			int         number = 0;
			int         ordinal = 0;  // 1, 2, 3... in reading order (the cover textures are numbered so)
			std::string label;        // "01", "1-2"
			std::string book;         // the book's name in the game
		};
		struct CollectionSeries
		{
			std::string                   name;  // as the books write it
			std::string                   key;
			fs::path                      coverFolder;  // Data\Textures\MangaCollection\<Series> (empty: no covers)
			std::vector<CollectionVolume> volumes;      // by number
		};
		std::vector<CollectionSeries> g_collection;  // by name
		std::atomic<bool>             g_collectionReady{ false };
		std::atomic<bool>             g_collectionBroken{ false };

		// Manga Collector's covers: the front of the book, cut out of its texture (where the book's model puts it)
		constexpr float kCoverCrop[4] = { 0.5073f, 0.0181f, 0.981f, 0.7231f };

		void BuildCollectionRaw()
		{
			std::map<std::string, CollectionSeries> byKey;
			auto*                                   dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			std::set<std::string> others;  // series from other mods' books (logged once each)
			for (auto* book : dh->GetFormArray<RE::TESObjectBOOK>()) {
				if (!book) {
					continue;
				}
				const std::string name(RE::TESFullName::GetFullName(*book));
				const auto        parsed = mr::names::ParseBookName(name);
				if (!parsed) {
					continue;
				}
				// Manga Collector's books only: other mods have books named "<something> Vol. <n>" too
				auto* file = book->GetFile(0);
				if (!file || !IEquals(file->GetFilename(), "MangaCollector.esp")) {
					if (others.insert(parsed->series).second) {
						spdlog::info("Collection: left out \"{}\" ({}): not a Manga Collector book", name, file ? std::string(file->GetFilename()) : std::string("?"));
					}
					continue;
				}
				auto& s = byKey[mr::names::Key(parsed->series)];
				if (s.name.empty()) {
					s.name = parsed->series;
					s.key = mr::names::Key(parsed->series);
				}
				if (std::ranges::none_of(s.volumes, [&](const CollectionVolume& v) { return v.number == parsed->volume; })) {
					s.volumes.push_back({ parsed->volume, 0, parsed->label, name });
				}
			}
			// the cover textures' folders, matched loosely ("SignOfAffection" is "A Sign of Affection")
			std::vector<std::pair<std::string, fs::path>> folders;
			std::error_code                               ec;
			for (fs::directory_iterator it(fs::path(L"Data\\Textures\\MangaCollection"), fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
				if (ec) {
					break;
				}
				if (it->is_directory(ec)) {
					folders.push_back({ mr::names::Key(ToUtf8(it->path().filename().wstring())), it->path() });
				}
			}
			int withCovers = 0;
			for (auto& [key, s] : byKey) {
				std::ranges::sort(s.volumes, {}, &CollectionVolume::number);
				for (std::size_t i = 0; i < s.volumes.size(); ++i) {
					s.volumes[i].ordinal = static_cast<int>(i) + 1;
				}
				for (const auto& [fkey, path] : folders) {
					const bool match = fkey == key || (fkey.size() >= 6 && (key.ends_with(fkey) || fkey.ends_with(key)));
					if (match) {
						s.coverFolder = path;
						++withCovers;
						break;
					}
				}
			}
			g_collection.clear();
			for (auto& [key, s] : byKey) {
				g_collection.push_back(std::move(s));
			}
			std::ranges::sort(g_collection, [](const auto& a, const auto& b) { return mr::names::NaturalLess(a.name, b.name); });
			std::size_t vols = 0;
			for (const auto& s : g_collection) {
				vols += s.volumes.size();
			}
			spdlog::info("Collection: {} Manga Collector books in {} series, covers for {} series", vols, g_collection.size(), withCovers);
		}

		fs::path CoverTexture(const CollectionSeries& a_s, const CollectionVolume& a_v)
		{
			if (a_s.coverFolder.empty()) {
				return {};
			}
			static std::map<std::wstring, bool> exists;  // render thread only
			const auto                          file = a_s.coverFolder / (a_s.coverFolder.filename().wstring() + std::format(L"{:02}_d.dds", a_v.ordinal));
			auto [it, fresh] = exists.try_emplace(file.wstring(), false);
			if (fresh) {
				std::error_code ec;
				it->second = fs::exists(file, ec);
			}
			return it->second ? file : fs::path{};
		}

		// ================================================================ the library screen's rows
		struct Tile
		{
			int         number = 0;
			std::string label;     // "01", "1-2"
			std::string book;      // the book's name (empty: a file with no book in the game)
			bool        carried = false;
			bool        hasBook = false;
			int         file = -1;  // g_lib.volumes index
			fs::path    cover;      // cover texture (empty: the file's first page, or nothing)
		};
		struct Row
		{
			std::string       name;
			std::string       key;
			std::vector<Tile> tiles;
			int               carried = 0;
			int               total = 0;
			bool              hasBooks = false;
		};
		std::vector<Row> g_rows;
		int              g_rowsFrom = -1;  // g_carriedVersion they were built from
		bool             g_showAll = false;
		int              g_seriesCount = 0, g_carriedCount = 0;
		float            g_libScroll = 0.0f, g_libScrollTarget = 0.0f;
		bool             g_libBarHeld = false;  // dragging the shelf's up/down slider
		float            g_libBarGrab = 0.0f;   // where on its handle it was grabbed
		int              g_libSel = -1;  // keyboard / controller selection
		bool             g_libSelVisible = false;

		void BuildRows()
		{
			std::vector<Carried> carried;
			{
				std::lock_guard lk(g_carryMtx);
				carried = g_carried;
			}
			g_rowsFrom = g_carriedVersion;
			std::set<std::pair<std::string, int>> have;
			for (const auto& c : carried) {
				have.insert({ mr::names::Key(c.series), c.volume });
			}
			const auto fileOf = [&](const std::string& a_key, int a_n) {
				for (int i = 0; i < static_cast<int>(g_lib.volumes.size()); ++i) {
					if (g_lib.volumes[i].seriesKey == a_key && g_lib.volumes[i].number == a_n) {
						return i;
					}
				}
				return -1;
			};
			g_rows.clear();
			std::set<std::string> done;
			g_carriedCount = static_cast<int>(have.size());
			g_seriesCount = 0;
			if (g_collectionReady) {
				for (const auto& s : g_collection) {
					++g_seriesCount;
					Row r{ s.name, s.key, {}, 0, static_cast<int>(s.volumes.size()), true };
					for (const auto& v : s.volumes) {
						const bool c = have.contains({ s.key, v.number });
						r.carried += c;
						if (!c && !Cfg().showUnfound) {
							continue;
						}
						r.tiles.push_back({ v.number, v.label, v.book, c, true, fileOf(s.key, v.number), CoverTexture(s, v) });
					}
					// files of this series with no book in the game
					for (int i = 0; i < static_cast<int>(g_lib.volumes.size()); ++i) {
						const auto& f = g_lib.volumes[i];
						if (f.seriesKey == s.key && std::ranges::none_of(s.volumes, [&](const auto& v) { return v.number == f.number; })) {
							r.tiles.push_back({ f.number, std::format("{:02}", f.number), {}, false, false, i, {} });
						}
					}
					if (r.carried > 0 || g_showAll) {
						std::ranges::sort(r.tiles, {}, &Tile::number);
						g_rows.push_back(std::move(r));
					}
					done.insert(s.key);
				}
			}
			// your own manga: series folders with no books in the game (always readable: there's nothing to find)
			for (int i = 0; i < static_cast<int>(g_lib.volumes.size()); ++i) {
				const auto& f = g_lib.volumes[i];
				if (done.contains(f.seriesKey)) {
					continue;
				}
				auto it = std::ranges::find(g_rows, f.seriesKey, &Row::key);
				if (it == g_rows.end()) {
					g_rows.push_back({ f.series, f.seriesKey, {}, 0, 0, false });
					it = std::prev(g_rows.end());
					++g_seriesCount;
				}
				it->tiles.push_back({ f.number, std::format("{:02}", f.number), {}, false, false, i, {} });
				++it->total;
			}
			// series you've started first, then the rest, each by name
			std::ranges::stable_sort(g_rows, [](const Row& a, const Row& b) {
				const bool sa = a.carried > 0 || !a.hasBooks, sb = b.carried > 0 || !b.hasBooks;
				if (sa != sb) {
					return sa;
				}
				return mr::names::NaturalLess(a.name, b.name);
			});
		}

		void OpenLibrary()
		{
			CloseBook();
			Rescan();
			GatherCarried();
			g_rowsFrom = -1;
			BuildRows();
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
			Input::SetBlocking(a_on && g_dbg.blockInput);
			if (g_dbg.blockInput) {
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
			if (!Cfg().controller) {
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

		// Barlow Condensed, made for the size it's drawn at: SemiBold big (titles) and small (labels), Medium small
		ImFont* g_fBoldBig = nullptr;
		ImFont* g_fBoldSmall = nullptr;
		ImFont* g_fMedSmall = nullptr;
		bool    g_fontsMissing = false;
		constexpr float kBigPx = 28.0f, kSmallPx = 18.0f;  // design pixels they're made for

		// The biggest unit either window uses: fonts are made for it, and drawn smaller where needed
		float WantedFontUnit()
		{
			const auto& c = Cfg();
			return (g_displayH / 800.0f) * ((std::max)(c.reader.textPct, c.library.textPct) / 80.0f);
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
			const std::string semi = dir + "BarlowCondensed-SemiBold.ttf", med = dir + "BarlowCondensed-Medium.ttf";
			const bool        have = fs::exists(fs::path(FromUtf8(semi)), ec) && fs::exists(fs::path(FromUtf8(med)), ec);
			g_fontsMissing = !have;
			const float u = WantedFontUnit();
			g_fontBuiltFor = u;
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
			// the letters Barlow doesn't have, from Windows' fonts: Segoe UI (Cyrillic, Greek...), Microsoft YaHei and
			// JhengHei (Chinese, and Japanese kana), Yu Gothic (Japanese), Malgun Gothic (Korean)
			static std::vector<ImWchar> extra;
			extra.clear();
			if (!g_seenChars.empty()) {
				ImFontGlyphRangesBuilder b;
				for (const ImWchar c : g_seenChars) {
					b.AddChar(c);
				}
				ImVector<ImWchar> r;
				b.BuildRanges(&r);
				extra.assign(r.begin(), r.end());
			}
			wchar_t winDir[MAX_PATH]{};
			::GetWindowsDirectoryW(winDir, MAX_PATH);
			const fs::path fontsDir = fs::path(winDir) / L"Fonts";
			const auto     merge = [&](bool a_bold, float a_px) {
                if (extra.empty()) {
                    return;
                }
                static const wchar_t* bold[] = { L"seguisb.ttf", L"msyhbd.ttc", L"msjhbd.ttc", L"YuGothB.ttc", L"malgunbd.ttf", L"segoeui.ttf", L"msyh.ttc", L"msjh.ttc", L"YuGothM.ttc", L"malgun.ttf", L"simsun.ttc", L"msgothic.ttc" };
                static const wchar_t* medium[] = { L"segoeui.ttf", L"msyh.ttc", L"msjh.ttc", L"YuGothM.ttc", L"malgun.ttf", L"seguisb.ttf", L"msyhbd.ttc", L"simsun.ttc", L"msgothic.ttc" };
                const auto            list = a_bold ? std::span<const wchar_t* const>(bold) : std::span<const wchar_t* const>(medium);
                for (const wchar_t* name : list) {
                    const fs::path  path = fontsDir / name;
                    std::error_code ec2;
                    if (!fs::exists(path, ec2)) {
                        continue;
                    }
                    ImFontConfig fc;
                    fc.MergeMode = true;  // only letters the fonts before it lack
                    fc.OversampleH = 1;
                    fc.OversampleV = 1;
                    io.Fonts->AddFontFromFileTTF(ToUtf8(path.wstring()).c_str(), a_px, &fc, extra.data());
                }
			};
			g_fBoldBig = load(semi, std::round(kBigPx * u));
			merge(true, std::round(kBigPx * u));
			g_fBoldSmall = load(semi, std::round(kSmallPx * u));
			merge(true, std::round(kSmallPx * u));
			g_fMedSmall = load(med, std::round(kSmallPx * u));
			merge(false, std::round(kSmallPx * u));
			g_fontsNeedRebuild = false;
			if (!g_seenChars.empty()) {
				spdlog::info("UI: {} letters beyond Latin taken from Windows' fonts", g_seenChars.size());
			}
			io.FontDefault = g_fBoldSmall;
			spdlog::info("UI: fonts made for {:.2f}x ({})", u, have ? "Barlow Condensed" : "MISSING (Data\\F4SE\\Plugins\\MangaReader\\Fonts) - using ImGui's own");
		}

		bool InitImGui()
		{
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
			NoteText(mr::lang::AllText());  // the translation's letters, from the first frame
			ApplyFonts();
			return ImGui_ImplDX11_Init(g_dev, g_ctx);
		}

		// The font for text a_px design pixels tall (in this window's unit)
		ImFont* Bold(float a_px) { return a_px > (kSmallPx + kBigPx) * 0.5f ? g_fBoldBig : g_fBoldSmall; }
		ImFont* Medium(float) { return g_fMedSmall; }

		// The length of the UTF-8 letter that starts at a_p
		int Utf8Len(const char* a_p, const char* a_end)
		{
			const auto c = static_cast<unsigned char>(*a_p);
			const int  n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
			return static_cast<int>((std::min)(static_cast<std::ptrdiff_t>(n), a_end - a_p));
		}

		// Letters spaced out a little, like the design's letter-spacing (a_em: of the text's size)
		float SpacedWidth(ImFont* a_f, float a_size, std::string_view a_t, float a_em)
		{
			if (a_t.empty()) {
				return 0.0f;
			}
			float       w = 0.0f;
			const char* p = a_t.data();
			const char* e = p + a_t.size();
			int         n = 0;
			while (p < e) {
				const int len = Utf8Len(p, e);
				w += a_f->CalcTextSizeA(a_size, FLT_MAX, 0.0f, p, p + len).x;
				p += len;
				++n;
			}
			return w + a_size * a_em * (n - 1);
		}

		void Spaced(ImDrawList* a_dl, ImFont* a_f, float a_size, ImVec2 a_p, ImU32 a_col, std::string_view a_t, float a_em)
		{
			NoteText(a_t);
			const char* p = a_t.data();
			const char* e = p + a_t.size();
			float       x = a_p.x;
			while (p < e) {
				const int len = Utf8Len(p, e);
				a_dl->AddText(a_f, a_size, ImVec2(std::round(x), a_p.y), a_col, p, p + len);
				x += a_f->CalcTextSizeA(a_size, FLT_MAX, 0.0f, p, p + len).x + a_size * a_em;
				p += len;
			}
		}

		// Spaced capitals, shortened to fit a_maxW; returns the width drawn
		float Caps(ImDrawList* a_dl, float a_px, bool a_bold, ImVec2 a_p, ImU32 a_col, const std::string& a_t, float a_em, float a_maxW = FLT_MAX)
		{
			const float size = U(a_px);
			ImFont*     f = a_bold ? Bold(a_px) : Medium(a_px);
			std::string s = Upper(a_t);
			if (SpacedWidth(f, size, s, a_em) > a_maxW) {
				while (!s.empty() && SpacedWidth(f, size, s + "...", a_em) > a_maxW) {
					s.pop_back();
					while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) {
						s.pop_back();
					}
				}
				s += "...";
			}
			if (a_dl) {
				Spaced(a_dl, f, size, a_p, a_col, s, a_em);
			}
			return SpacedWidth(f, size, s, a_em);
		}
		float CapsWidth(float a_px, bool a_bold, const std::string& a_t, float a_em)
		{
			return SpacedWidth(a_bold ? Bold(a_px) : Medium(a_px), U(a_px), Upper(a_t), a_em);
		}
		// The height of a line of text (for centring)
		float LineH(float a_px) { return U(a_px) * 1.18f; }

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
						g_mouse.x = std::clamp(g_mouse.x + m.x * Cfg().mouseSpeed, 0.0f, g_displayW - 1.0f);
						g_mouse.y = std::clamp(g_mouse.y + m.y * Cfg().mouseSpeed, 0.0f, g_displayH - 1.0f);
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

		// ================================================================ HUD widgets
		bool Inside(ImVec2 a_p, ImVec2 a_a, ImVec2 a_b) { return a_p.x >= a_a.x && a_p.y >= a_a.y && a_p.x < a_b.x && a_p.y < a_b.y; }

		bool   g_popupOpen = false;  // the quick settings under the gear
		float  g_gearRight = 0.0f;   // the gear's right edge: the popup hangs from it
		bool   g_modalHit = false;   // this frame's press landed on the popup: nothing under it gets it
		ImVec2 g_popA{}, g_popB{};   // where the popup was last frame

		// At the start of a frame: while the popup is open it takes every press (one outside it just closes it)
		void ModalStart()
		{
			g_modalHit = g_popupOpen && g_m.pressed;
			if (g_modalHit) {
				g_uiHit = true;
				if (!Inside(g_m.pos, g_popA, g_popB)) {
					g_popupOpen = false;
				}
			}
		}

		// An invisible button: hover highlight (rounded), returns true when clicked
		bool HitButton(ImDrawList* a_dl, ImVec2 a_a, ImVec2 a_b, float a_round, bool a_circle = false, bool a_on = false)
		{
			const bool hover = !g_modalHit && Inside(g_m.pos, a_a, a_b);
			if (hover || a_on) {
				const ImU32 c = a_on ? Accent(0.22f) : Accent(0.14f);
				if (a_circle) {
					a_dl->AddCircleFilled((a_a + a_b) * 0.5f, (a_b.x - a_a.x) * 0.5f, c, 40);
				} else {
					a_dl->AddRectFilled(a_a, a_b, c, a_round);
				}
			}
			if (hover && g_m.pressed) {
				g_uiHit = true;
				return true;
			}
			return false;
		}

		// A panel: chamfered corners, the line colour all round
		void Panel(ImDrawList* a_dl, ImVec2 a_a, ImVec2 a_b, float a_cutPx)
		{
			hud::Chamfer(a_dl, a_a, a_b, U(a_cutPx), hud::kPanel, hud::kLine, U(1.5f));
		}

		// The dash between a title and its second line
		void Dash(ImDrawList* a_dl, ImVec2 a_p)
		{
			a_dl->AddRectFilled(a_p, a_p + ImVec2(U(18.0f), U(2.0f)), hud::kLine);
		}

		// A divider between buttons
		void Divider(ImDrawList* a_dl, ImVec2 a_center, float a_hPx, float a_wPx = 2.0f)
		{
			a_dl->AddRectFilled(a_center - ImVec2(U(a_wPx) * 0.5f, U(a_hPx) * 0.5f), a_center + ImVec2(U(a_wPx) * 0.5f, U(a_hPx) * 0.5f), hud::kLine);
		}

		// A slider like the page bar, for the quick settings: a label, its value, and a track. Returns true when let go
		// after a change. a_id: which slider is held.
		int g_sliderHeld = -1;
		bool Slider(ImDrawList* a_dl, int a_id, ImVec2 a_p, float a_w, const std::string& a_label, int* a_v, int a_min, int a_max)
		{
			const float labelPx = 17.0f;
			Caps(a_dl, labelPx, true, a_p, hud::kTextDim, a_label, 0.08f, a_w * 0.75f);
			const std::string val = std::to_string(*a_v) + "%";
			const float       vw = CapsWidth(labelPx, true, val, 0.06f);
			Caps(a_dl, labelPx, true, ImVec2(a_p.x + a_w - vw, a_p.y), hud::kText, val, 0.06f);
			const float  ty = a_p.y + LineH(labelPx) + U(14.0f);
			const ImVec2 ta(a_p.x + U(10.0f), ty - U(3.0f)), tb(a_p.x + a_w - U(10.0f), ty + U(3.0f));
			const ImVec2 hitA(a_p.x, ty - U(14.0f)), hitB(a_p.x + a_w, ty + U(14.0f));
			if (!g_modalHit && g_m.pressed && Inside(g_m.pos, hitA, hitB)) {
				g_sliderHeld = a_id;
				g_uiHit = true;
			}
			bool done = false;
			if (g_sliderHeld == a_id) {
				const float t = std::clamp((g_m.pos.x - ta.x) / (tb.x - ta.x), 0.0f, 1.0f);
				*a_v = a_min + static_cast<int>(std::lround(t * (a_max - a_min) / 5.0f)) * 5;
				*a_v = std::clamp(*a_v, a_min, a_max);
				if (!g_m.down) {
					g_sliderHeld = -1;
					done = true;
				}
			}
			const float t = static_cast<float>(*a_v - a_min) / (a_max - a_min);
			const float kx = ta.x + (tb.x - ta.x) * t;
			a_dl->AddRectFilled(ta, tb, Accent(0.13f), U(3.0f));
			a_dl->AddRectFilled(ta, ImVec2(kx, tb.y), Accent(), U(3.0f));
			a_dl->AddCircleFilled(ImVec2(kx, ty), U(10.0f), IM_COL32(10, 15, 10, 255), 28);
			a_dl->AddCircle(ImVec2(kx, ty), U(9.0f), Accent(), 28, U(2.5f));
			return done;
		}

		// A tick box with a label after it (spaced capitals). Returns true when clicked.
		bool Tick(ImDrawList* a_dl, ImVec2 a_p, float a_h, const std::string& a_label, bool a_on, float* a_width = nullptr)
		{
			const float  box = U(22.0f), labelPx = 19.0f;
			const float  lw = CapsWidth(labelPx, true, a_label, 0.08f);
			const float  w = box + U(10.0f) + lw;
			if (a_width) {
				*a_width = w;
			}
			if (!a_dl) {
				return false;
			}
			const ImVec2 ba(a_p.x, a_p.y + (a_h - box) * 0.5f);
			const bool   hover = !g_modalHit && Inside(g_m.pos, a_p, a_p + ImVec2(w, a_h));
			a_dl->AddRect(ba, ba + ImVec2(box, box), Accent(hover ? 1.0f : 0.9f), U(4.0f), 0, U(1.5f));
			if (a_on) {
				// a tick
				const ImVec2 pts[3] = { ba + ImVec2(box * 0.24f, box * 0.52f), ba + ImVec2(box * 0.43f, box * 0.7f), ba + ImVec2(box * 0.78f, box * 0.3f) };
				a_dl->AddPolyline(pts, 3, Accent(), 0, U(2.2f));
			}
			Caps(a_dl, labelPx, true, ImVec2(ba.x + box + U(10.0f), a_p.y + (a_h - LineH(labelPx)) * 0.5f), hover ? hud::kText : hud::kTextDim, a_label, 0.08f);
			if (hover && g_m.pressed) {
				g_uiHit = true;
				return true;
			}
			return false;
		}

		void DrawToast(ImDrawList* a_dl, ImVec2 a_centerBottom)
		{
			if (g_toast.empty() || g_time - g_toastAt > 2.4f) {
				return;
			}
			const float a = std::clamp((2.4f - (g_time - g_toastAt)) / 0.4f, 0.0f, 1.0f);
			const float px = 19.0f;
			const float tw = CapsWidth(px, true, g_toast, 0.08f);
			const ImVec2 size(tw + U(48.0f), U(46.0f));
			const ImVec2 ta(a_centerBottom.x - size.x * 0.5f, a_centerBottom.y - size.y);
			hud::Chamfer(a_dl, ta, ta + size, U(10.0f), hud::Fade(hud::kPanel, a), hud::Fade(Accent(), a * 0.8f), U(1.5f));
			Caps(a_dl, px, true, ImVec2(ta.x + U(24.0f), ta.y + (size.y - LineH(px)) * 0.5f), hud::Fade(hud::kText, a), g_toast, 0.08f);
		}

		// ================================================================ the window: where it is and how big
		// The design is 1088 x 728 on an 800 pixel high screen; the size setting is how much of the screen's height it
		// takes (100% = nearly all of it), the text size setting scales everything inside (80% = as designed).
		Win Place(const Settings::Window& a_w)
		{
			Win         w;
			float       h = g_displayH * 0.94f * a_w.sizePct / 100.0f;
			float       wd = h * (1088.0f / 728.0f);
			const float maxW = g_displayW * 0.98f;
			if (wd > maxW) {
				wd = maxW;
			}
			h = (std::min)(h, g_displayH);
			const float x = (g_displayW - wd) * (a_w.posX / 100.0f);
			const float y = (g_displayH - h) * (a_w.posY / 100.0f);
			w.a = ImVec2(std::round(x), std::round(y));
			w.b = ImVec2(std::round(x + wd), std::round(y + h));
			w.u = (g_displayH / 800.0f) * (a_w.textPct / 80.0f);
			return w;
		}

		// Dragging the title bar moves the window
		bool   g_moving = false;
		ImVec2 g_moveGrab{};
		void   MoveWindow(Settings::Window& a_w, ImVec2 a_barA, ImVec2 a_barB)
		{
			if (g_m.pressed && !g_uiHit && !g_modalHit && Inside(g_m.pos, a_barA, a_barB)) {
				g_moving = true;
				g_moveGrab = g_m.pos - g_win.a;
				g_uiHit = true;
			}
			if (!g_moving) {
				return;
			}
			const ImVec2 size = g_win.b - g_win.a;
			const ImVec2 to = g_m.pos - g_moveGrab;
			const float  freeX = g_displayW - size.x, freeY = g_displayH - size.y;
			if (freeX > 1.0f) {
				a_w.posX = std::clamp(static_cast<int>(std::lround(to.x / freeX * 100.0f)), 0, 100);
			}
			if (freeY > 1.0f) {
				a_w.posY = std::clamp(static_cast<int>(std::lround(to.y / freeY * 100.0f)), 0, 100);
			}
			if (!g_m.down) {
				g_moving = false;
				Settings::Changed();
			}
		}

		void Backdrop(ImDrawList* a_dl, const Settings::Window& a_w)
		{
			if (a_w.dimPct > 0) {
				a_dl->AddRectFilled(ImVec2(0, 0), ImVec2(g_displayW, g_displayH), IM_COL32(4, 7, 4, static_cast<int>(a_w.dimPct * 2.55f)));
			}
		}

		// The quick settings under the gear: this window's size, text and backdrop
		// While one of its sliders is held the popup stays exactly where it was: the window (and the gear it hangs
		// from) changes size under it as you drag, and a moving track made the value jump back and forth.
		Win    g_popWin{};
		ImVec2 g_popAnchor{};

		void DrawQuickSettings(ImDrawList* a_dl, ImVec2 a_anchor, Settings::Window& a_w)
		{
			if (g_sliderHeld >= 10) {
				a_anchor = g_popAnchor;
			} else {
				g_popWin = g_win;
				g_popAnchor = a_anchor;
			}
			const Win live = g_win;
			g_win = g_popWin;  // its own size, as when the drag started
			const float  w = U(330.0f);
			const ImVec2 a(a_anchor.x - w, a_anchor.y + U(8.0f));
			const float  pad = U(22.0f);
			const float  rowH = LineH(17.0f) + U(30.0f);
			const float  noteW = w - pad * 2.0f;
			const std::string note = T("reader.quick.note");
			const ImVec2 ns = TextSize(Medium(16.0f), U(16.0f), note, noteW);
			const ImVec2 b(a.x + w, a.y + pad + LineH(19.0f) + U(16.0f) + rowH * 3.0f + U(6.0f) + ns.y + pad);
			g_popA = a;
			g_popB = b;
			const bool modal = g_modalHit;
			g_modalHit = false;  // its own sliders take the press
			Panel(a_dl, a, b, 12.0f);
			float y = a.y + pad;
			Caps(a_dl, 19.0f, true, ImVec2(a.x + pad, y), hud::kText, T("reader.quick.title"), 0.08f, noteW);
			y += LineH(19.0f) + U(16.0f);
			bool done = false;
			done |= Slider(a_dl, 10, ImVec2(a.x + pad, y), noteW, T("reader.quick.size"), &a_w.sizePct, 40, 100);
			y += rowH;
			done |= Slider(a_dl, 11, ImVec2(a.x + pad, y), noteW, T("reader.quick.text"), &a_w.textPct, 50, 150);
			y += rowH;
			done |= Slider(a_dl, 12, ImVec2(a.x + pad, y), noteW, T("reader.quick.dim"), &a_w.dimPct, 0, 95);
			y += rowH + U(6.0f);
			Text(a_dl, Medium(16.0f), U(16.0f), ImVec2(a.x + pad, y), hud::kTextMuted, note, noteW);
			if (done) {
				Settings::Changed();
			}
			g_modalHit = modal;
			g_win = live;
		}

		// ================================================================ the reader
		struct Placed
		{
			int    page = 0;
			ImVec2 a, b;  // on screen at zoom 1
		};

		ImVec2 g_areaA{}, g_areaB{};  // where the pages go (between the bars)
		bool   g_dragging = false;
		ImVec2 g_pressAt{};
		bool   g_pressOnUi = false;
		bool   g_scrubbing = false;
		float  g_lastReleaseAt = -100.0f;
		ImVec2 g_lastReleasePos{};

		ImVec2 AreaCenter() { return (g_areaA + g_areaB) * 0.5f; }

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

		// the spread at zoom 1, centred in the page area (a_gap: the line between two pages)
		std::vector<Placed> BaseLayout(const mr::Spread& a_sp)
		{
			std::vector<int> order;
			if (a_sp.second < 0) {
				order = { a_sp.first };
			} else if (Cfg().rightToLeft) {
				order = { a_sp.second, a_sp.first };
			} else {
				order = { a_sp.first, a_sp.second };
			}
			const float frame = U(3.0f);
			const float gap = order.size() > 1 ? frame : 0.0f;
			const float availW = (std::max)(U(40.0f), g_areaB.x - g_areaA.x - U(8.0f) - frame * 2.0f - gap);
			const float availH = (std::max)(U(40.0f), g_areaB.y - g_areaA.y - U(8.0f) - frame * 2.0f);
			float       h = availH;
			float       total = 0.0f;
			for (const int p : order) {
				total += Aspect(p) * h;
			}
			if (total > availW) {
				h *= availW / total;
				total = availW;
			}
			std::vector<Placed> out;
			const ImVec2        c = AreaCenter();
			float               x = c.x - (total + gap) * 0.5f;
			const float         y = c.y - h * 0.5f;
			for (const int p : order) {
				const float w = Aspect(p) * h;
				out.push_back({ p, ImVec2(std::round(x), std::round(y)), ImVec2(std::round(x + w), std::round(y + h)) });
				x += w + gap;
			}
			return out;
		}

		ImVec2 ToScreen(ImVec2 a_p)
		{
			const ImVec2 c = AreaCenter();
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
			const ImVec2 c = AreaCenter();
			const auto   axis = [&](float a_lo, float a_hi, float a_c, float a_from, float a_to, float& a_pan) {
                const float sLo = a_c + (a_lo - a_c) * g_zoom;  // edges at pan 0
                const float sHi = a_c + (a_hi - a_c) * g_zoom;
                if (sHi - sLo <= a_to - a_from) {
                    a_pan = 0.0f;  // fits: centred
                    return;
                }
                a_pan = std::clamp(a_pan, a_to - sHi, a_from - sLo);
			};
			axis(lo.x, hi.x, c.x, g_areaA.x, g_areaB.x, g_pan.x);
			axis(lo.y, hi.y, c.y, g_areaA.y, g_areaB.y, g_pan.y);
		}

		void ZoomAt(float a_newZoom, ImVec2 a_at)
		{
			a_newZoom = std::clamp(a_newZoom, 1.0f, 6.0f);
			const ImVec2 c = AreaCenter();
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
				if (Cfg().resetZoomOnTurn) {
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
			Turn((a_left == Cfg().rightToLeft) ? +1 : -1);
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

		void ToggleTwoPages()
		{
			Cfg().twoPages = !Cfg().twoPages;
			Settings::Changed();
			Toast(T(Cfg().twoPages ? "reader.twopages" : "reader.onepage"));
		}

		void ToggleDirection()
		{
			Cfg().rightToLeft = !Cfg().rightToLeft;
			Settings::Changed();
			Toast(T(Cfg().rightToLeft ? "reader.rtl" : "reader.ltr"));
		}

		void ToggleControls()
		{
			Cfg().hideControls = !Cfg().hideControls;
			Settings::Changed();
			g_popupOpen = false;
			if (Cfg().hideControls) {
				Toast(T("reader.hidden"));
			}
		}

		void ResetZoom()
		{
			g_zoom = 1.0f;
			g_pan = {};
		}

		std::string PageText(const std::vector<mr::Spread>& a_sp, int a_s)
		{
			if (g_book.pageCount <= 0 || a_sp.empty()) {
				return {};
			}
			const auto& c = a_sp[a_s];
			return c.second >= 0 ? F("reader.pages", { { "first", std::to_string(c.first + 1) }, { "second", std::to_string(c.second + 1) }, { "pages", std::to_string(g_book.pageCount) } }) :
			                       F("reader.page", { { "page", std::to_string(c.first + 1) }, { "pages", std::to_string(g_book.pageCount) } });
		}

		void DrawReader(float a_dt, const std::vector<Act>& a_acts, const Pad& a_pad)
		{
			auto&       wcfg = Cfg().reader;
			auto*       dl = ImGui::GetForegroundDrawList();
			g_win = Place(wcfg);
			const bool  ready = g_book.pageCount > 0;

			// ---- the window's parts (design: 62 top bar, 12 gaps, 104 bottom bar). Controls hidden: the pages get the
			// window, less a strip down each side; the eye that brings the bars back sits in the right-hand one.
			const bool   hidden = Cfg().hideControls;
			const ImVec2 wa = g_win.a, wb = g_win.b;
			const float  topH = U(62.0f), gapH = U(12.0f), botH = U(104.0f);
			const float  btn = U(44.0f);
			const float  strip = btn + U(20.0f);
			const ImVec2 topA = wa, topB(wb.x, wa.y + topH);
			const ImVec2 botA(wa.x, wb.y - botH), botB = wb;
			if (hidden) {
				g_areaA = ImVec2(wa.x + strip, wa.y);
				g_areaB = ImVec2(wb.x - strip, wb.y);
			} else {
				g_areaA = ImVec2(wa.x, topB.y + gapH);
				g_areaB = ImVec2(wb.x, botA.y - gapH);
			}
			const ImVec2 center = AreaCenter();
			ModalStart();

			// ---- actions
			for (const Act a : a_acts) {
				if (g_popupOpen && (a == Act::Back || a == Act::Close)) {
					g_popupOpen = false;
					continue;
				}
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
				case Act::ToggleTwo: ToggleTwoPages(); break;
				case Act::ToggleDir: ToggleDirection(); break;
				case Act::ToggleShift: g_shift = !g_shift; break;
				case Act::ToggleControls: ToggleControls(); break;
				case Act::ZoomIn: ZoomAt(g_zoom * 1.25f, center); break;
				case Act::ZoomOut: ZoomAt(g_zoom / 1.25f, center); break;
				case Act::ZoomReset: ResetZoom(); break;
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
					if (g_popupOpen) {
						g_popupOpen = false;
					} else {
						BackOrClose();
						return;
					}
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_BACK) {
					CloseAll();
					return;
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_Y) {
					ToggleTwoPages();
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_X) {
					ToggleDirection();
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_RIGHT_THUMB) {
					ResetZoom();
				}
				if (a_pad.pressed & XINPUT_GAMEPAD_START) {
					ToggleControls();
				}
				const float zoomRate = a_pad.rt - a_pad.lt;
				if (std::fabs(zoomRate) > 0.05f) {
					ZoomAt(g_zoom * std::exp(zoomRate * 1.6f * a_dt), center);
				}
				const ImVec2 stick(a_pad.rx + a_pad.lx, a_pad.ry + a_pad.ly);
				if (stick.x != 0.0f || stick.y != 0.0f) {
					g_pan -= ImVec2(stick.x, -stick.y) * (U(1100.0f) * a_dt);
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
					g_pan.y += v * U(900.0f) * a_dt;
				}
			}
			if (g_screen != Screen::Reading) {
				return;
			}

			// ---- backdrop
			Backdrop(dl, wcfg);

			bool clickedEye = false;
			if (hidden) {
				// ---- controls hidden: only the eye, faint until the mouse is on it
				const ImVec2 ea(wb.x - (strip + btn) * 0.5f, wa.y + U(9.0f));
				const bool   over = !g_modalHit && Inside(g_m.pos, ea, ea + ImVec2(btn, btn));
				const float  a = over ? 1.0f : 0.6f;
				hud::Chamfer(dl, ea, ea + ImVec2(btn, btn), U(9.0f), hud::Fade(hud::kPanel, a), hud::Fade(hud::kLine, a), U(1.5f));
				hud::Eye(dl, ea + ImVec2(btn, btn) * 0.5f, U(26.0f), Accent(a), U(1.8f), false);
				clickedEye = over && g_m.pressed;
				if (clickedEye) {
					g_uiHit = true;
				}
			} else {
			// ---- top bar: title, volume and page, gear, library, hide
			const auto sp0 = Spreads();
			const int  s0 = ready && !sp0.empty() ? mr::SpreadOf(sp0, std::clamp(g_page, 0, g_book.pageCount - 1)) : 0;
			Panel(dl, topA, topB, 14.0f);
			bool clickedGear = false, clickedLibrary = false;
			{
				const float  cy = (topA.y + topB.y) * 0.5f;
				const ImVec2 eyeA(topB.x - U(24.0f) - btn, cy - btn * 0.5f);
				Divider(dl, ImVec2(eyeA.x - U(17.0f), cy), 32.0f);
				const ImVec2 libA(eyeA.x - U(34.0f) - btn, cy - btn * 0.5f);
				const ImVec2 gearA(libA.x - U(16.0f) - btn, cy - btn * 0.5f);
				g_gearRight = gearA.x + btn;
				clickedEye = HitButton(dl, eyeA, eyeA + ImVec2(btn, btn), U(8.0f));
				hud::Eye(dl, eyeA + ImVec2(btn, btn) * 0.5f, U(26.0f), IM_COL32(201, 216, 191, 255), U(1.8f), true);
				clickedGear = HitButton(dl, gearA, gearA + ImVec2(btn, btn), U(8.0f), false, g_popupOpen);
				hud::Gear(dl, gearA + ImVec2(btn, btn) * 0.5f, U(25.0f), IM_COL32(201, 216, 191, 255), U(1.8f));
				clickedLibrary = HitButton(dl, libA, libA + ImVec2(btn, btn), U(8.0f));
				hud::Shelf(dl, libA + ImVec2(btn, btn) * 0.5f, U(25.0f), Accent(), U(1.8f));
				float             x = topA.x + U(24.0f);
				const float       maxRight = gearA.x - U(16.0f);
				std::string       sub = F("reader.sub", { { "volume", g_book.label } });
				const std::string page = PageText(sp0, s0);
				if (!page.empty()) {
					sub += "  \xC2\xB7  " + F("reader.sub.page", { { "page", page } });
				}
				const float subW = CapsWidth(21.0f, true, sub, 0.08f);
				const float titleMax = (std::max)(U(80.0f), maxRight - x - subW - U(16.0f) * 2.0f - U(18.0f));
				const float tw = Caps(dl, 27.0f, true, ImVec2(x, cy - LineH(27.0f) * 0.5f), hud::kText, g_book.series, 0.05f, titleMax);
				x += tw + U(16.0f);
				Dash(dl, ImVec2(x, cy - U(1.0f)));
				x += U(18.0f) + U(16.0f);
				Caps(dl, 21.0f, true, ImVec2(x, cy - LineH(21.0f) * 0.5f), hud::kTextMuted, sub, 0.08f, (std::max)(U(30.0f), maxRight - x));
			}
			if (clickedGear) {
				g_popupOpen = !g_popupOpen;
			}
			if (clickedLibrary) {
				OpenLibrary();
				return;
			}

			// ---- bottom bar: zoom | page bar | pages, direction, close
			const float  side = std::clamp((wb.x - wa.x - gapH * 2.0f - U(260.0f)) * 0.5f, U(150.0f), U(300.0f));
			const ImVec2 lA = botA, lB(botA.x + side, botB.y);
			const ImVec2 rA(botB.x - side, botA.y), rB = botB;
			const ImVec2 mA(lB.x + gapH, botA.y), mB(rA.x - gapH, botB.y);
			Panel(dl, lA, lB, 22.0f);
			Panel(dl, mA, mB, 22.0f);
			Panel(dl, rA, rB, 22.0f);
			const float cy = (botA.y + botB.y) * 0.5f;
			{
				// zoom: out, in, fit
				const float d = U(56.0f), gap = (std::min)(U(26.0f), (side - d * 3.0f) / 4.0f);
				float       x = (lA.x + lB.x) * 0.5f - (d * 3.0f + gap * 2.0f) * 0.5f;
				for (int i = 0; i < 3; ++i) {
					const ImVec2 a(x, cy - d * 0.5f), b(x + d, cy + d * 0.5f);
					const ImVec2 c = (a + b) * 0.5f;
					dl->AddCircle(c, d * 0.5f - U(0.75f), hud::kLine, 40, U(1.5f));
					if (HitButton(dl, a, b, 0.0f, true) && ready) {
						if (i == 0) {
							ZoomAt(g_zoom / 1.25f, center);
						} else if (i == 1) {
							ZoomAt(g_zoom * 1.25f, center);
						} else {
							ResetZoom();
						}
					}
					if (i == 0) {
						hud::Minus(dl, c, U(24.0f), Accent(), U(2.0f));
					} else if (i == 1) {
						hud::ZoomIn(dl, c, U(26.0f), Accent(), U(2.0f));
					} else {
						hud::Fit(dl, c, U(24.0f), Accent(), U(2.0f));
					}
					x += d + gap;
				}
			}
			{
				// two pages, direction, close
				const float d = U(60.0f), gap = (std::min)(U(18.0f), (side - d * 3.0f - U(4.0f)) / 6.0f);
				float       x = (rA.x + rB.x) * 0.5f - (d * 3.0f + gap * 4.0f + U(4.0f)) * 0.5f;
				for (int i = 0; i < 3; ++i) {
					const ImVec2 a(x, cy - d * 0.5f), b(x + d, cy + d * 0.5f);
					const ImVec2 c = (a + b) * 0.5f;
					const bool   hit = HitButton(dl, a, b, U(10.0f));
					if (i == 0) {
						hud::Pages(dl, c, U(32.0f), hud::kText, U(1.8f), Cfg().twoPages);
					} else if (i == 1) {
						hud::Direction(dl, c, U(34.0f), hud::kText, Accent(), U(1.8f), Cfg().rightToLeft);
					} else {
						hud::Cross(dl, c, U(34.0f), hud::kText, U(2.0f));
					}
					if (hit) {
						if (i == 0) {
							ToggleTwoPages();
						} else if (i == 1) {
							ToggleDirection();
						} else {
							CloseAll();
							return;
						}
					}
					x += d;
					if (i < 2) {
						Divider(dl, ImVec2(x + gap + U(1.0f), cy), 44.0f);
						x += gap * 2.0f + U(2.0f);
					}
				}
			}

			// ---- the page bar: chevrons on both sides, a track you can drag along, the page count under it
			const bool rtl = Cfg().rightToLeft;
			{
				const ImVec2 cs(U(52.0f), U(60.0f));
				const ImVec2 la(mA.x + U(30.0f), cy - cs.y * 0.5f), ra(mB.x - U(30.0f) - cs.x, cy - cs.y * 0.5f);
				if (HitButton(dl, la, la + cs, U(8.0f))) {
					ScreenSide(true);
				}
				hud::Chevron(dl, la + cs * 0.5f, U(30.0f), hud::kText, U(3.0f), true);
				if (HitButton(dl, ra, ra + cs, U(8.0f))) {
					ScreenSide(false);
				}
				hud::Chevron(dl, ra + cs * 0.5f, U(30.0f), hud::kText, U(3.0f), false);

				const float  bx0 = la.x + cs.x + U(22.0f) + U(13.0f), bx1 = ra.x - U(22.0f) - U(13.0f);
				const float  countPx = 24.0f;
				const float  blockH = U(8.0f) + U(14.0f) + LineH(countPx);
				const float  by = cy - blockH * 0.5f + U(6.0f) + U(4.0f);
				if (ready && g_book.pageCount > 1 && bx1 > bx0) {
					const ImVec2 hitA(bx0 - U(14.0f), by - U(16.0f)), hitB(bx1 + U(14.0f), by + U(16.0f));
					if (g_m.pressed && !g_modalHit && Inside(g_m.pos, hitA, hitB)) {
						g_scrubbing = true;
						g_uiHit = true;
					}
					if (!g_m.down) {
						g_scrubbing = false;
					}
					const auto toPage = [&](float a_x) {
						float t = std::clamp((a_x - bx0) / (bx1 - bx0), 0.0f, 1.0f);
						if (rtl) {
							t = 1.0f - t;  // right to left: the bar fills from the right, like the book
						}
						return static_cast<int>(std::lround(t * (g_book.pageCount - 1)));
					};
					if (g_scrubbing) {
						GoTo(toPage(g_m.pos.x), false);
					}
					const auto  spNow = Spreads();
					const int   sNow = mr::SpreadOf(spNow, g_page);
					const int   lastShown = spNow.empty() ? g_page : (std::max)(spNow[sNow].first, spNow[sNow].second);
					const float t = static_cast<float>(lastShown) / (g_book.pageCount - 1);
					const float fx = rtl ? bx1 - (bx1 - bx0) * t : bx0 + (bx1 - bx0) * t;
					dl->AddRectFilled(ImVec2(bx0, by - U(4.0f)), ImVec2(bx1, by + U(4.0f)), Accent(0.13f), U(4.0f));
					dl->AddRect(ImVec2(bx0, by - U(4.0f)), ImVec2(bx1, by + U(4.0f)), Accent(0.18f), U(4.0f), 0, U(1.0f));
					const ImVec2 fa((std::min)(fx, rtl ? bx1 : bx0), by - U(4.0f)), fb((std::max)(fx, rtl ? bx1 : bx0), by + U(4.0f));
					// a soft glow under the filled part
					for (int i = 3; i >= 1; --i) {
						const float o = U(2.0f) * i;
						dl->AddRectFilled(fa - ImVec2(o, o), fb + ImVec2(o, o), Accent(0.06f), U(4.0f) + o);
					}
					dl->AddRectFilled(fa, fb, Accent(), U(4.0f));
					for (int i = 3; i >= 1; --i) {
						dl->AddCircleFilled(ImVec2(fx, by), U(13.0f) + U(2.5f) * i, Accent(0.07f), 32);
					}
					dl->AddCircleFilled(ImVec2(fx, by), U(13.0f), IM_COL32(10, 15, 10, 255), 32);
					dl->AddCircle(ImVec2(fx, by), U(11.5f), Accent(), 32, U(3.0f));

					const std::string count = PageText(spNow, sNow);
					const float       cw = CapsWidth(countPx, true, count, 0.14f);
					Caps(dl, countPx, true, ImVec2(((bx0 + bx1) - cw) * 0.5f, by + U(4.0f) + U(14.0f)), hud::kTextDim, count, 0.14f);

					// the page under the mouse
					if ((Inside(g_m.pos, hitA, hitB) && !g_popupOpen) || g_scrubbing) {
						const std::string tip = std::to_string(toPage(g_m.pos.x) + 1);
						const float       tw = CapsWidth(17.0f, true, tip, 0.06f);
						const ImVec2      tp(std::clamp(g_m.pos.x, bx0, bx1) - tw * 0.5f, by - U(26.0f) - LineH(17.0f));
						hud::Chamfer(dl, tp - ImVec2(U(10.0f), U(4.0f)), tp + ImVec2(tw + U(10.0f), LineH(17.0f) + U(4.0f)), U(5.0f), hud::kPanel, hud::kLine, U(1.0f));
						Caps(dl, 17.0f, true, tp, hud::kText, tip, 0.06f);
					}
				} else {
					const std::string msg = g_book.error.empty() ? std::string(T("reader.loading")) : std::string();
					const float       cw = CapsWidth(countPx, true, msg, 0.14f);
					Caps(dl, countPx, true, ImVec2(((bx0 + bx1) - cw) * 0.5f, cy - LineH(countPx) * 0.5f), hud::kTextDim, msg, 0.14f);
				}
			}

			}  // controls shown
			if (clickedEye) {
				ToggleControls();
			}

			// ---- mouse in the page area: wheel zooms where it points, drag moves, a click on a side turns the page
			const bool inArea = Inside(g_m.pos, g_areaA, g_areaB);
			if (g_m.wheel != 0.0f && ready && inArea && !g_popupOpen) {
				ZoomAt(g_zoom * std::pow(1.18f, g_m.wheel), g_m.pos);
			}
			if (!hidden) {
				MoveWindow(wcfg, topA, topB);
			}
			if (g_m.pressed) {
				g_pressAt = g_m.pos;
				g_dragging = false;
				g_pressOnUi = g_uiHit || !inArea;
			}
			if (g_m.down && !g_pressOnUi && !g_scrubbing && !g_moving) {
				const ImVec2 d = g_m.pos - g_pressAt;
				if (!g_dragging && d.x * d.x + d.y * d.y > U(6.0f) * U(6.0f)) {
					g_dragging = true;
				}
				if (g_dragging) {
					g_pan += g_m.moved;
				}
			}
			if (g_m.released) {
				if (!g_dragging && !g_pressOnUi && !g_scrubbing && ready) {
					const bool  dbl = g_time - g_lastReleaseAt < 0.32f && std::fabs(g_m.pos.x - g_lastReleasePos.x) < U(12.0f);
					const float x = (g_m.pos.x - g_areaA.x) / (g_areaB.x - g_areaA.x);
					if (x < 0.33f) {
						ScreenSide(true);
					} else if (x > 0.67f) {
						ScreenSide(false);
					} else if (dbl) {
						if (g_zoom > 1.05f) {
							ResetZoom();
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
				if (g_popupOpen) {
					g_popupOpen = false;
				} else {
					BackOrClose();
					return;
				}
			}

			// ---- the pages (laid out after everything above, which may have turned the page)
			const auto sp = Spreads();
			const bool readyNow = g_book.pageCount > 0;
			if (readyNow) {
				g_page = sp.empty() ? 0 : sp[mr::SpreadOf(sp, std::clamp(g_page, 0, g_book.pageCount - 1))].first;
			}
			const auto base = readyNow && !sp.empty() ? BaseLayout(sp[mr::SpreadOf(sp, g_page)]) : std::vector<Placed>{};
			ClampPan(base);
			dl->PushClipRect(g_areaA, g_areaB, true);
			if (!g_book.error.empty()) {
				const std::string msg = F("reader.openerror", { { "error", g_book.error } });
				const float       wrap = (g_areaB.x - g_areaA.x) * 0.7f;
				const ImVec2      ts = TextSize(Medium(19.0f), U(19.0f), msg, wrap);
				Text(dl, Medium(19.0f), U(19.0f), center - ts * 0.5f, hud::kText, msg, wrap);
			} else if (!readyNow) {
				const std::string msg = T("reader.loading");
				const float       w = CapsWidth(21.0f, true, msg, 0.1f);
				Caps(dl, 21.0f, true, center - ImVec2(w * 0.5f, LineH(21.0f) * 0.5f), hud::kTextMuted, msg, 0.1f);
			}
			if (!base.empty()) {
				// the frame round the spread: just the line colour (stacked shadow boxes showed as a grey halo)
				ImVec2 lo = ToScreen(base.front().a), hi = ToScreen(base.back().b);
				for (const auto& p : base) {
					lo = ImVec2((std::min)(lo.x, ToScreen(p.a).x), (std::min)(lo.y, ToScreen(p.a).y));
					hi = ImVec2((std::max)(hi.x, ToScreen(p.b).x), (std::max)(hi.y, ToScreen(p.b).y));
				}
				const float f = U(3.0f);
				dl->AddRectFilled(lo - ImVec2(f, f), hi + ImVec2(f, f), hud::kLine);
			}
			for (const auto& p : base) {
				const ImVec2 a = ToScreen(p.a), b = ToScreen(p.b);
				const Tex*   tex = nullptr;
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
					dl->AddRectFilled(a, b, IM_COL32(24, 30, 22, 255));
					const auto        err = g_pageErr.find(p.page);
					const bool        bad = err != g_pageErr.end();
					const std::string msg = bad ? F("reader.pageerror", { { "error", err->second } }) : std::string(T("reader.loading"));
					const float       wrap = (std::max)(U(120.0f), (b.x - a.x) * 0.8f);
					const ImVec2      ts = TextSize(Medium(16.0f), U(16.0f), msg, wrap);
					Text(dl, Medium(16.0f), U(16.0f), (a + b) * 0.5f - ts * 0.5f, bad ? IM_COL32(255, 160, 140, 255) : hud::kTextMuted, msg, wrap);
				}
			}
			dl->PopClipRect();

			// ---- on top: a short message, the quick settings
			DrawToast(dl, ImVec2(center.x, g_areaB.y - U(18.0f)));
			if (g_popupOpen && !hidden) {
				DrawQuickSettings(dl, ImVec2(g_gearRight, topB.y), wcfg);
			}
		}

		// ================================================================ the library
		std::vector<std::string> g_thumbWanted;  // this frame: covers on screen without one yet
		std::map<std::string, std::pair<fs::path, bool>> g_thumbSource;  // cover key -> where it comes from (true: a game texture)

		std::string CoverKey(const Tile& a_t)
		{
			if (!a_t.cover.empty()) {
				return "tex:" + ToUtf8(a_t.cover.wstring());
			}
			if (a_t.file >= 0 && a_t.file < static_cast<int>(g_lib.volumes.size())) {
				return g_lib.volumes[a_t.file].id;
			}
			return {};
		}

		// What a click on a volume does
		void OpenTile(const Row& a_r, const Tile& a_t)
		{
			const bool canRead = a_t.carried || !a_t.hasBook || Cfg().readUncarried;
			if (!canRead) {
				Toast(T("library.notfound"));
				return;
			}
			if (a_t.file < 0 || a_t.file >= static_cast<int>(g_lib.volumes.size())) {
				Toast(F("library.nofile.toast", { { "series", a_r.name } }));
				spdlog::info("No file for {} vol. {}: put it in Data\\MangaReader\\{}\\", a_r.name, a_t.number, a_r.name);
				return;
			}
			const mr::Volume copy = g_lib.volumes[a_t.file];
			OpenVolume(copy, true, a_t.label);
		}

		void DrawCover(ImDrawList* a_dl, const Row& a_r, const Tile& a_t, ImVec2 a_a, ImVec2 a_b, bool a_faded)
		{
			// a shadow
			for (int i = 3; i >= 1; --i) {
				const float o = U(2.5f) * i;
				a_dl->AddRectFilled(a_a - ImVec2(o * 0.5f, 0.0f) + ImVec2(0, U(4.0f)), a_b + ImVec2(o * 0.5f, o + U(4.0f)), IM_COL32(0, 0, 0, 30), o);
			}
			const std::string key = CoverKey(a_t);
			const Tex*        tex = nullptr;
			if (!key.empty()) {
				if (const auto it = g_thumbs.find(key); it != g_thumbs.end() && it->second.srv) {
					tex = &it->second;
				} else if (!g_thumbErr.contains(key)) {
					g_thumbWanted.push_back(key);
					g_thumbSource[key] = { a_t.cover.empty() ? g_lib.volumes[a_t.file].path : a_t.cover, !a_t.cover.empty() };
				}
			}
			const ImU32 tint = a_faded ? IM_COL32(120, 128, 116, 100) : IM_COL32(255, 255, 255, 255);
			if (tex) {
				// fill the 2:3 tile, cutting the cover's edges if it's another shape
				const float  ta = static_cast<float>(tex->w) / (std::max)(1, tex->h);
				const float  wa = (a_b.x - a_a.x) / (a_b.y - a_a.y);
				ImVec2       uv0(0, 0), uv1(1, 1);
				if (ta > wa) {
					const float k = wa / ta;
					uv0.x = (1.0f - k) * 0.5f;
					uv1.x = 1.0f - uv0.x;
				} else if (ta < wa) {
					const float k = ta / wa;
					uv0.y = (1.0f - k) * 0.5f;
					uv1.y = 1.0f - uv0.y;
				}
				a_dl->AddRectFilled(a_a, a_b, IM_COL32(8, 10, 8, 255));
				a_dl->AddImage(reinterpret_cast<ImTextureID>(tex->srv), a_a, a_b, uv0, uv1, tint);
			} else {
				// no picture: the series' name and the number
				a_dl->AddRectFilled(a_a, a_b, a_faded ? IM_COL32(34, 40, 32, 150) : IM_COL32(38, 50, 34, 255));
				const float  w = a_b.x - a_a.x;
				const ImVec2 ha(a_a.x, a_a.y), hb(a_b.x, a_a.y + (a_b.y - a_a.y) * 0.28f);
				a_dl->AddRectFilled(ha, hb, a_faded ? IM_COL32(200, 205, 196, 90) : IM_COL32(235, 238, 230, 235));
				const std::string name = Upper(a_r.name);
				const ImVec2      ns = TextSize(g_fBoldSmall, U(12.0f), name, w - U(10.0f));
				a_dl->PushClipRect(ha, hb, true);
				Text(a_dl, g_fBoldSmall, U(12.0f), ImVec2(ha.x + (w - (std::min)(ns.x, w - U(10.0f))) * 0.5f, (ha.y + hb.y - ns.y) * 0.5f), IM_COL32(26, 26, 26, a_faded ? 120 : 255), name, w - U(10.0f));
				a_dl->PopClipRect();
				const std::string num = a_t.label;
				const ImVec2      us = TextSize(Bold(26.0f), U(26.0f), num);
				Text(a_dl, Bold(26.0f), U(26.0f), ImVec2(a_b.x - U(6.0f) - us.x, a_b.y - U(4.0f) - us.y), IM_COL32(255, 255, 255, a_faded ? 110 : 235), num);
			}
		}

		void DrawLibrary(float a_dt, const std::vector<Act>& a_acts, const Pad& a_pad)
		{
			if (g_rowsFrom != g_carriedVersion) {
				BuildRows();
			}
			auto& wcfg = Cfg().library;
			auto* dl = ImGui::GetForegroundDrawList();
			g_win = Place(wcfg);
			ModalStart();
			Backdrop(dl, wcfg);

			const ImVec2 wa = g_win.a, wb = g_win.b;
			const float  topH = U(62.0f), gapH = U(12.0f), footH = U(46.0f);
			const ImVec2 topA = wa, topB(wb.x, wa.y + topH);
			const ImVec2 pa(wa.x, topB.y + gapH), pb(wb.x, wb.y - footH - gapH);

			// ---- header: title, count, "show all series", refresh, close
			Panel(dl, topA, topB, 14.0f);
			bool close = false, refresh = false, toggle = false;
			{
				const float cy = (topA.y + topB.y) * 0.5f;
				const float cb = U(52.0f), rb = U(48.0f);
				const ImVec2 closeA(topB.x - U(16.0f) - cb, cy - cb * 0.5f);
				close = HitButton(dl, closeA, closeA + ImVec2(cb, cb), U(8.0f));
				hud::Cross(dl, closeA + ImVec2(cb, cb) * 0.5f, U(36.0f), hud::kText, U(2.0f));
				const ImVec2 refA(closeA.x - U(16.0f) - rb, cy - rb * 0.5f);
				refresh = HitButton(dl, refA, refA + ImVec2(rb, rb), U(8.0f));
				hud::Refresh(dl, refA + ImVec2(rb, rb) * 0.5f, U(26.0f), Accent(), U(1.9f));
				Divider(dl, ImVec2(refA.x - U(16.0f), cy), 32.0f, 1.5f);
				float             tickW = 0.0f;
				const std::string tickLabel = T("library.showall");
				Tick(nullptr, ImVec2(0, 0), 0.0f, tickLabel, false, &tickW);  // measure only (no list to draw in)
				const float tickX = refA.x - U(32.0f) - tickW;
				toggle = Tick(dl, ImVec2(tickX, topA.y), topH, tickLabel, g_showAll);

				float       x = topA.x + U(26.0f);
				const std::string sub = F("library.sub", { { "series", std::to_string(g_seriesCount) }, { "carried", std::to_string(g_carriedCount) } });
				const float subW = CapsWidth(21.0f, true, sub, 0.08f);
				const float tw = Caps(dl, 28.0f, true, ImVec2(x, cy - LineH(28.0f) * 0.5f), hud::kText, T("library.title"), 0.06f,
					(std::max)(U(60.0f), tickX - x - U(68.0f) - subW));
				x += tw + U(16.0f);
				Dash(dl, ImVec2(x, cy - U(1.0f)));
				x += U(34.0f);
				Caps(dl, 21.0f, true, ImVec2(x, cy - LineH(21.0f) * 0.5f), hud::kTextMuted, sub, 0.08f, (std::max)(U(20.0f), tickX - U(24.0f) - x));
			}
			if (close) {
				CloseAll();
				return;
			}
			if (toggle) {
				g_showAll = !g_showAll;
				BuildRows();
			}
			if (refresh) {
				Rescan();
				GatherCarried();
				ReleaseAll(g_thumbs);
				g_thumbErr.clear();
				g_rowsFrom = -1;
				BuildRows();
				Toast(T("library.refreshed"));
			}

			// ---- the shelf: a row per series, covers in a grid
			Panel(dl, pa, pb, 22.0f);
			const ImVec2 ca(pa.x + U(34.0f), pa.y + U(22.0f)), cb(pb.x - U(34.0f), pb.y - U(4.0f));
			const float  cw = cb.x - ca.x;
			const float  gap = U(16.0f);
			const int    cols = (std::max)(3, static_cast<int>((cw + gap) / (U(110.0f) + gap)));
			const float  tileW = (cw - gap * (cols - 1)) / cols;
			const float  coverH = tileW * 1.5f;
			const float  labelH = U(7.0f) + LineH(18.0f);
			const float  tileH = coverH + labelH;
			const float  headH = LineH(24.0f) + U(8.0f) + U(14.0f);

			struct TilePos
			{
				int    row, tile;
				ImVec2 a;  // in content space (before scrolling)
			};
			std::vector<TilePos>                  tiles;
			std::vector<std::pair<float, int>>    headers;
			float y = 0.0f;
			for (int r = 0; r < static_cast<int>(g_rows.size()); ++r) {
				headers.push_back({ y, r });
				y += headH;
				const auto& row = g_rows[r];
				for (int t = 0; t < static_cast<int>(row.tiles.size()); ++t) {
					const int c = t % cols;
					if (c == 0 && t != 0) {
						y += tileH + gap;
					}
					tiles.push_back({ r, t, ImVec2(c * (tileW + gap), y) });
				}
				y += (row.tiles.empty() ? 0.0f : tileH) + U(22.0f);
			}
			const float contentH = y;
			const float viewH = cb.y - ca.y;

			// keyboard / controller: move a selection around the grid
			int        sel = g_libSel;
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
				if (a_pad.pressed & XINPUT_GAMEPAD_Y) {
					g_showAll = !g_showAll;
					BuildRows();
					return;
				}
				if (a_pad.pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
					CloseAll();
					return;
				}
				g_libScrollTarget -= a_pad.ry * U(1000.0f) * a_dt;
			}
			if (g_m.moving) {
				g_libSelVisible = false;  // the mouse is in charge again
			}
			if (sel >= static_cast<int>(tiles.size())) {
				sel = static_cast<int>(tiles.size()) - 1;
			}
			if (sel != g_libSel && sel >= 0) {
				g_libSel = sel;
				// keep it in view
				const float ty = tiles[sel].a.y;
				if (ty - headH < g_libScrollTarget) {
					g_libScrollTarget = ty - headH;
				} else if (ty + tileH > g_libScrollTarget + viewH) {
					g_libScrollTarget = ty + tileH - viewH + gap;
				}
			}
			MoveWindow(wcfg, topA, topB);

			// scrolling (wheel, smooth)
			const float maxScroll = (std::max)(0.0f, contentH - viewH + U(30.0f));
			if (g_m.wheel != 0.0f && Inside(g_m.pos, pa, pb)) {
				g_libScrollTarget -= g_m.wheel * U(120.0f);
			}

			// the up/down slider down the shelf's right side: drag its handle, or click the track to jump there
			const bool   hasBar = maxScroll > 0.5f;
			const float  barX = pb.x - U(17.0f);
			const float  trackTop = pa.y + U(24.0f), trackBot = pb.y - U(24.0f);
			const float  trackLen = trackBot - trackTop;
			const float  handleLen = hasBar ? std::clamp(trackLen * viewH / (contentH + U(30.0f)), U(48.0f), trackLen) : trackLen;
			const auto   handleTopFor = [&](float a_scroll) { return trackTop + (trackLen - handleLen) * (maxScroll > 0.0f ? a_scroll / maxScroll : 0.0f); };
			const ImVec2 barHitA(barX - U(14.0f), trackTop - U(6.0f)), barHitB(barX + U(14.0f), trackBot + U(6.0f));
			if (hasBar && g_m.pressed && !g_uiHit && !g_modalHit && Inside(g_m.pos, barHitA, barHitB)) {
				const float ht = handleTopFor(g_libScroll);
				// on the handle: hold it where it was grabbed; on the track: the handle's middle jumps to the mouse
				g_libBarGrab = (g_m.pos.y >= ht && g_m.pos.y <= ht + handleLen) ? g_m.pos.y - ht : handleLen * 0.5f;
				g_libBarHeld = true;
				g_uiHit = true;
			}
			if (g_libBarHeld) {
				if (!g_m.down || !hasBar) {
					g_libBarHeld = false;
				} else {
					const float t = trackLen > handleLen ? std::clamp((g_m.pos.y - g_libBarGrab - trackTop) / (trackLen - handleLen), 0.0f, 1.0f) : 0.0f;
					g_libScrollTarget = t * maxScroll;
					g_libScroll = g_libScrollTarget;  // follows the mouse exactly
				}
			}
			g_libScrollTarget = std::clamp(g_libScrollTarget, 0.0f, maxScroll);
			g_libScroll += (g_libScrollTarget - g_libScroll) * (1.0f - std::exp(-a_dt * 16.0f));

			dl->PushClipRect(ImVec2(pa.x + U(2.0f), pa.y + U(2.0f)), ImVec2(pb.x - U(2.0f), pb.y - U(2.0f)), true);
			g_thumbWanted.clear();
			if (g_rows.empty()) {
				// nothing to show: say why, and where the files go
				const bool        noFiles = g_lib.volumes.empty();
				const std::string msg = T(noFiles ? "library.empty.files" : "library.empty.carry");
				const float       wrap = cw * 0.8f;
				const ImVec2      ms = TextSize(Medium(19.0f), U(19.0f), msg, wrap);
				const ImVec2      mc((pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f);
				Text(dl, Medium(19.0f), U(19.0f), ImVec2(mc.x - ms.x * 0.5f, mc.y - ms.y), hud::kText, msg, wrap);
				if (noFiles) {
					const std::string ex = T("library.example");
					const ImVec2      es = TextSize(Medium(17.0f), U(17.0f), ex);
					Text(dl, Medium(17.0f), U(17.0f), ImVec2(mc.x - es.x * 0.5f, mc.y + U(14.0f)), Accent(), ex);
				}
			}
			for (const auto& [hy, r] : headers) {
				const float sy = ca.y + hy - g_libScroll;
				if (sy > cb.y || sy + headH < pa.y) {
					continue;
				}
				const auto&       row = g_rows[r];
				const std::string count = row.hasBooks ? F("library.series.count", { { "carried", std::to_string(row.carried) }, { "total", std::to_string(row.total) } }) :
				                                         F("library.series.files", { { "count", std::to_string(row.total) } });
				const float countW = CapsWidth(18.0f, true, count, 0.08f);
				const float nw = Caps(dl, 24.0f, true, ImVec2(ca.x, sy), hud::kText, row.name, 0.06f, cw - countW - U(14.0f));
				Caps(dl, 18.0f, true, ImVec2(ca.x + nw + U(14.0f), sy + LineH(24.0f) - LineH(18.0f) - U(1.0f)), hud::kTextMuted, count, 0.08f);
				const float ly = sy + LineH(24.0f) + U(8.0f);
				dl->AddRectFilled(ImVec2(ca.x, ly - U(0.75f)), ImVec2(cb.x, ly + U(0.75f)), hud::kLineSoft);
			}
			int hovered = -1;
			for (int t = 0; t < static_cast<int>(tiles.size()); ++t) {
				const auto&  row = g_rows[tiles[t].row];
				const auto&  tile = row.tiles[tiles[t].tile];
				const ImVec2 a = ca + tiles[t].a - ImVec2(0.0f, g_libScroll);
				const ImVec2 b = a + ImVec2(tileW, coverH);
				if (a.y > pb.y || a.y + tileH < pa.y) {
					continue;
				}
				const bool faded = tile.hasBook && !tile.carried;
				const bool hover = !g_modalHit && !g_moving && !g_libBarHeld && Inside(g_m.pos, a, a + ImVec2(tileW, tileH)) && Inside(g_m.pos, pa, pb);
				const bool selected = g_libSelVisible && t == g_libSel;
				if (hover) {
					hovered = t;
				}
				const float lift = (hover || selected) ? U(3.0f) : 0.0f;
				const ImVec2 la = a - ImVec2(0, lift), lb = b - ImVec2(0, lift);
				DrawCover(dl, row, tile, la, lb, faded);

				// what you've read of it
				const bool hasFile = tile.file >= 0 && tile.file < static_cast<int>(g_lib.volumes.size());
				std::string note;
				if (hasFile) {
					const auto& id = g_lib.volumes[tile.file].id;
					const int   pages = g_progress.PageCount(id);
					const int   page = g_progress.Get(id);
					if (g_progress.Finished(id)) {
						const std::string tag = T("library.read");
						const float       w = CapsWidth(13.0f, true, tag, 0.08f);
						const ImVec2      ta(la.x + U(6.0f), lb.y - U(8.0f) - LineH(13.0f));
						dl->AddRectFilled(ta - ImVec2(0, U(1.0f)), ta + ImVec2(w + U(14.0f), LineH(13.0f) + U(1.0f)), Accent(faded ? 0.5f : 1.0f));
						Caps(dl, 13.0f, true, ta + ImVec2(U(7.0f), 0), IM_COL32(11, 26, 6, 255), tag, 0.08f);
						note = T("library.done");
					} else if (pages > 1 && page > 0) {
						const float  pct = static_cast<float>(page + 1) / pages;
						const ImVec2 ba(la.x + U(6.0f), lb.y - U(11.0f)), bb(lb.x - U(6.0f), lb.y - U(6.0f));
						dl->AddRectFilled(ba, bb, IM_COL32(0, 0, 0, 166));
						dl->AddRectFilled(ba, ImVec2(ba.x + (bb.x - ba.x) * pct, bb.y), Accent(faded ? 0.5f : 1.0f));
						note = F("library.pct", { { "pct", std::to_string(static_cast<int>(pct * 100.0f)) } });
					}
				} else if (tile.carried) {
					const std::string tag = T("library.nofile");
					const float       w = CapsWidth(12.0f, true, tag, 0.08f);
					const ImVec2      ta(la.x + U(6.0f), lb.y - U(8.0f) - LineH(12.0f));
					dl->AddRectFilled(ta - ImVec2(0, U(1.0f)), ta + ImVec2(w + U(12.0f), LineH(12.0f) + U(1.0f)), IM_COL32(8, 12, 8, 225));
					dl->AddRect(ta - ImVec2(0, U(1.0f)), ta + ImVec2(w + U(12.0f), LineH(12.0f) + U(1.0f)), Accent(), 0.0f, 0, U(1.0f));
					Caps(dl, 12.0f, true, ta + ImVec2(U(6.0f), 0), Accent(), tag, 0.08f);
				}
				if (hover || selected) {
					dl->AddRect(la - ImVec2(U(2.0f), U(2.0f)), lb + ImVec2(U(2.0f), U(2.0f)), Accent(selected ? 1.0f : 0.8f), 0.0f, 0, U(2.0f));
				}
				// the label under it
				const float noteW = note.empty() ? 0.0f : CapsWidth(14.0f, true, note, 0.04f);
				const float ly = b.y + U(7.0f);
				Caps(dl, 18.0f, true, ImVec2(a.x, ly), faded ? hud::kTextFaint : hud::kText, F("library.vol", { { "number", tile.label } }), 0.06f,
					tileW - noteW - U(4.0f));
				if (!note.empty()) {
					Caps(dl, 14.0f, true, ImVec2(b.x - noteW, ly + LineH(18.0f) - LineH(14.0f) - U(1.0f)), hud::kTextMuted, note, 0.04f);
				}
			}
			dl->PopClipRect();
			// the shelf fades out at the bottom
			dl->AddRectFilledMultiColor(ImVec2(pa.x + U(2.0f), pb.y - U(40.0f)), ImVec2(pb.x - U(2.0f), pb.y - U(2.0f)), IM_COL32(10, 15, 10, 0), IM_COL32(10, 15, 10, 0),
				IM_COL32(10, 15, 10, 240), IM_COL32(10, 15, 10, 240));

			// the up/down slider, over the fade
			if (hasBar) {
				const bool  over = g_libBarHeld || (!g_modalHit && !g_moving && Inside(g_m.pos, barHitA, barHitB));
				const float ht = handleTopFor(g_libScroll);
				dl->AddRectFilled(ImVec2(barX - U(3.0f), trackTop), ImVec2(barX + U(3.0f), trackBot), Accent(0.13f), U(3.0f));
				dl->AddRect(ImVec2(barX - U(3.0f), trackTop), ImVec2(barX + U(3.0f), trackBot), Accent(0.18f), U(3.0f), 0, U(1.0f));
				const float  hw = over ? U(5.5f) : U(4.5f);
				const ImVec2 ha(barX - hw, ht), hb(barX + hw, ht + handleLen);
				for (int i = 3; i >= 1; --i) {
					const float o = U(2.0f) * i;
					dl->AddRectFilled(ha - ImVec2(o, o), hb + ImVec2(o, o), Accent(over ? 0.08f : 0.05f), hw + o);
				}
				dl->AddRectFilled(ha, hb, Accent(over ? 1.0f : 0.85f), hw);
				// grip lines in its middle
				const float my = ht + handleLen * 0.5f;
				for (int i = -1; i <= 1; ++i) {
					dl->AddLine(ImVec2(barX - hw + U(2.5f), my + U(4.0f) * i), ImVec2(barX + hw - U(2.5f), my + U(4.0f) * i), IM_COL32(11, 26, 6, 200), U(1.2f));
				}
			}

			// ---- clicks
			if (hovered >= 0 && g_m.pressed && !g_uiHit) {
				g_uiHit = true;
				OpenTile(g_rows[tiles[hovered].row], g_rows[tiles[hovered].row].tiles[tiles[hovered].tile]);
			} else if (confirm && g_libSel >= 0 && g_libSel < static_cast<int>(tiles.size())) {
				OpenTile(g_rows[tiles[g_libSel].row], g_rows[tiles[g_libSel].row].tiles[tiles[g_libSel].tile]);
			}
			if (g_m.rightPressed && g_screen == Screen::Library) {
				CloseAll();
				return;
			}

			// ---- footer: what to do, and what the marks mean
			if (g_screen == Screen::Library) {
				const float fy = wb.y - footH;
				const float cy = fy + footH * 0.5f;
				const float px = 18.0f;
				float       rx = wb.x - U(10.0f);
				struct Legend
				{
					int         kind;
					std::string text;
				};
				const Legend legend[] = { { 3, T("library.legend.notfound") }, { 2, T("library.legend.nofile") }, { 1, T("library.legend.finished") }, { 0, T("library.legend.reading") } };
				for (const auto& l : legend) {
					const float tw = CapsWidth(px, true, l.text, 0.1f);
					rx -= tw;
					Caps(dl, px, true, ImVec2(rx, cy - LineH(px) * 0.5f), hud::kTextMuted, l.text, 0.1f);
					rx -= U(8.0f);
					if (l.kind == 0) {
						rx -= U(16.0f);
						dl->AddRectFilled(ImVec2(rx, cy - U(2.5f)), ImVec2(rx + U(16.0f), cy + U(2.5f)), Accent());
					} else if (l.kind == 3) {
						rx -= U(14.0f);
						dl->AddRectFilled(ImVec2(rx, cy - U(10.0f)), ImVec2(rx + U(14.0f), cy + U(10.0f)), IM_COL32(107, 127, 98, 102));
					} else {
						const std::string tag = T(l.kind == 1 ? "library.read" : "library.nofile");
						const float       w = CapsWidth(12.0f, true, tag, 0.08f) + U(10.0f);
						rx -= w;
						const ImVec2 ta(rx, cy - LineH(12.0f) * 0.5f - U(1.0f)), tb(rx + w, cy + LineH(12.0f) * 0.5f + U(1.0f));
						if (l.kind == 1) {
							dl->AddRectFilled(ta, tb, Accent());
						} else {
							dl->AddRect(ta, tb, Accent(), 0.0f, 0, U(1.0f));
						}
						Caps(dl, 12.0f, true, ImVec2(rx + U(5.0f), cy - LineH(12.0f) * 0.5f), l.kind == 1 ? IM_COL32(11, 26, 6, 255) : Accent(), tag, 0.08f);
					}
					rx -= U(22.0f);
				}
				Caps(dl, px, true, ImVec2(wa.x + U(10.0f), cy - LineH(px) * 0.5f), hud::kTextMuted, T("library.hint"), 0.1f, (std::max)(U(40.0f), rx - wa.x - U(20.0f)));
				DrawToast(dl, ImVec2((pa.x + pb.x) * 0.5f, pb.y - U(22.0f)));
			}
		}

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
			// pages are made to fit the page area at its biggest (the window at full size)
			const int fitW = static_cast<int>(g_displayW), fitH = static_cast<int>(g_displayH);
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
						const bool onScreen = !sp.empty() && (it->first == sp[s].first || it->first == sp[s].second);
						if (!onScreen) {
							Release(it->second);
							it = g_full.erase(it);
						} else {
							++it;
						}
					}
				}
			} else if (g_screen == Screen::Library) {
				// covers: made for the biggest the tiles get (a full-size window, text at its smallest)
				const int coverW = static_cast<int>((std::min)(512.0f, g_displayH * 0.28f)), coverH = coverW * 3 / 2;
				for (const auto& key : g_thumbWanted) {
					const auto src = g_thumbSource.find(key);
					if (src == g_thumbSource.end()) {
						continue;
					}
					Loader::Request r;
					r.kind = Loader::Kind::Thumb;
					r.volume = key;
					r.path = src->second.first;
					r.picture = src->second.second;
					if (r.picture) {
						std::copy(std::begin(kCoverCrop), std::end(kCoverCrop), std::begin(r.crop));
					}
					r.maxW = coverW;
					r.maxH = coverH;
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
			OpenVolume(copy, false, req->label);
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

		int           g_settingsSeen = -1;

		// Settings changed (the menu framework's page, the quick settings, a toggle): what follows from them
		void ApplySettings()
		{
			const int v = Settings::Version();
			if (v == g_settingsSeen) {
				return;
			}
			g_settingsSeen = v;
			const auto& c = Cfg();
			g_libraryDik = VirtualKeyToDIK(c.libraryVk);
			g_openFromPipBoy = c.openFromPipBoy;
			g_rowsFrom = -1;  // "show volumes not found yet" may have changed
		}
	}

	// ==================================================================== public
	void LoadSettings()
	{
		Settings::Load();
		const auto& c = Settings::Get();
		g_dbg.hookPresent = c.hookPresent;
		g_dbg.blockInput = c.blockInput;
		g_dbg.logInput = c.logInput;
		g_dbg.lowLevelHooks = c.lowLevelHooks;
		g_libraryDik = VirtualKeyToDIK(c.libraryVk);
		g_openFromPipBoy = c.openFromPipBoy;
		std::error_code ec;
		spdlog::info("INI: {} ({})", Settings::IniPath(), fs::exists(fs::path(FromUtf8(Settings::IniPath())), ec) ? "found" : "NOT FOUND - using defaults");
		spdlog::info("Library key: {} ({}), open from the Pip-Boy: {}, two pages: {}, right to left: {}, reader window {}% (text {}%), library window {}% (text {}%)",
			KeyName(c.libraryVk), c.libraryVk, c.openFromPipBoy, c.twoPages, c.rightToLeft, c.reader.sizePct, c.reader.textPct, c.library.sizePct, c.library.textPct);
	}

	const DebugSwitches& GetDebugSwitches() { return g_dbg; }

	bool InstallInput()
	{
		return Input::Install(&OnInputEvent, g_dbg.lowLevelHooks);
	}

	void OnDataLoaded()
	{
		mr::lang::Load(Settings::Get().language);
		g_progress.Load(kProgressFile);
		Loader::Start();
		Rescan();
		Settings::RegisterMenu();

		Fenced(g_collectionBroken, []() {
			BuildCollectionRaw();
			g_collectionReady = true;
			return true;
		}, "Collection");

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

		ApplySettings();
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
			bool openLib = false;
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
				if (!Cfg().allowInCombat && PlayerInCombat()) {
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
			} else if (!Cfg().allowInCombat && PlayerInCombat()) {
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
			g_popupOpen = false;
			g_moving = false;
			g_libBarHeld = false;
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
		} else {
			if (sizeChanged) {
				ReleaseAll(g_fit);  // made for the old screen size
			}
			// text size changed (or the screen): fonts made for the new size, once the slider is let go
			const float want = WantedFontUnit();
			if (g_sliderHeld < 0 && (g_fontsNeedRebuild || std::fabs(want - g_fontBuiltFor) > g_fontBuiltFor * 0.03f)) {
				ApplyFonts();
			}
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
