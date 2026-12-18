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

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include "Loader.h"

#include "Archive.h"

#include <spdlog/spdlog.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace Loader
{
	namespace
	{
		std::mutex              g_mtx;
		std::condition_variable g_cv;
		std::deque<Request>     g_wanted;
		std::deque<Result>      g_done;
		std::optional<Request>  g_working;  // being done right now (Want() leaves it out)
		std::atomic<bool>       g_stop{ false };
		std::thread             g_thread;

		// the volume being read stays open between pages
		std::unique_ptr<mr::Archive> g_archive;
		std::string                  g_archiveId;
		std::string                  g_archiveError;

		mr::Archive* OpenVolume(const Request& a_r, std::string& a_error)
		{
			if (g_archiveId != a_r.volume || (!g_archive && g_archiveError.empty())) {
				g_archive.reset();
				g_archiveError.clear();
				g_archiveId = a_r.volume;
				g_archive = mr::Archive::Open(a_r.path, g_archiveError);
				if (g_archive) {
					spdlog::info("Opened {} ({} pages)", a_r.volume, g_archive->PageCount());
				} else {
					spdlog::warn("Can't open {}: {}", a_r.volume, g_archiveError);
				}
			}
			a_error = g_archiveError;
			return g_archive.get();
		}

		void Do(const Request& a_r, Result& a_out)
		{
			a_out.request = a_r;
			std::vector<std::uint8_t> bytes;
			switch (a_r.kind) {
			case Kind::Open:
				if (auto* a = OpenVolume(a_r, a_out.error)) {
					a_out.ok = true;
					a_out.pageCount = static_cast<int>(a->PageCount());
				}
				return;
			case Kind::Probe:
			case Kind::Page:
				{
					auto* a = OpenVolume(a_r, a_out.error);
					if (!a) {
						return;
					}
					if (a_r.page < 0 || static_cast<std::size_t>(a_r.page) >= a->PageCount() || !a->Read(static_cast<std::size_t>(a_r.page), bytes)) {
						a_out.error = "the page can't be read from the file";
						return;
					}
					if (a_r.kind == Kind::Probe) {
						a_out.ok = Decode::Size(bytes.data(), bytes.size(), a_out.w, a_out.h);
						if (!a_out.ok) {
							a_out.error = "unreadable picture: " + a->PageName(static_cast<std::size_t>(a_r.page));
						}
						return;
					}
					a_out.ok = Decode::Pixels(bytes.data(), bytes.size(), a_r.maxW, a_r.maxH, a_out.image, a_out.error);
					a_out.w = a_out.image.fullW;
					a_out.h = a_out.image.fullH;
					if (!a_out.ok) {
						spdlog::warn("{} page {} ({}): {}", a_r.volume, a_r.page + 1, a->PageName(static_cast<std::size_t>(a_r.page)), a_out.error);
					}
					return;
				}
			case Kind::Thumb:
				{
					if (a_r.picture) {  // a cover texture (Manga Collector's): read, cut out, shrink
						std::ifstream in(a_r.path, std::ios::binary | std::ios::ate);
						const auto    size = in ? static_cast<std::size_t>(in.tellg()) : 0;
						if (!in || size == 0 || size > 64ull * 1024 * 1024) {
							a_out.error = "the cover texture can't be read";
							return;
						}
						bytes.resize(size);
						in.seekg(0);
						in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
						a_out.ok = Decode::Pixels(bytes.data(), bytes.size(), a_r.maxW, a_r.maxH, a_out.image, a_out.error, a_r.crop);
						a_out.w = a_out.image.fullW;
						a_out.h = a_out.image.fullH;
						return;
					}
					// its own archive: the one being read stays open
					auto a = mr::Archive::Open(a_r.path, a_out.error);
					if (!a || !a->Read(0, bytes)) {
						if (a_out.error.empty()) {
							a_out.error = "the cover can't be read";
						}
						return;
					}
					a_out.ok = Decode::Pixels(bytes.data(), bytes.size(), a_r.maxW, a_r.maxH, a_out.image, a_out.error);
					a_out.w = a_out.image.fullW;
					a_out.h = a_out.image.fullH;
					return;
				}
			}
		}

		void Run()
		{
			::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);  // the game's own threads come first
			if (!Decode::ThreadInit()) {
				spdlog::error("Loader: Windows' picture decoders (WIC) couldn't be started - no pages can be shown");
			}
			while (true) {
				Request r;
				{
					std::unique_lock lk(g_mtx);
					g_cv.wait(lk, [] { return g_stop || !g_wanted.empty(); });
					if (g_stop) {
						break;
					}
					r = std::move(g_wanted.front());
					g_wanted.pop_front();
					g_working = r;
				}
				Result res;
				try {
					Do(r, res);
				} catch (const std::exception& e) {
					res.ok = false;
					res.error = e.what();
				} catch (...) {
					res.ok = false;
					res.error = "unknown error";
				}
				{
					std::lock_guard lk(g_mtx);
					g_working.reset();
					g_done.push_back(std::move(res));
				}
			}
			g_archive.reset();
			Decode::ThreadShutdown();
		}
	}

	void Start()
	{
		if (g_thread.joinable()) {
			return;
		}
		g_stop = false;
		g_thread = std::thread(Run);
	}

	void Stop()
	{
		{
			std::lock_guard lk(g_mtx);
			g_stop = true;
		}
		g_cv.notify_all();
		if (g_thread.joinable()) {
			g_thread.detach();  // never wait on it while the game shuts down
		}
	}

	void Want(std::vector<Request> a_requests)
	{
		{
			std::lock_guard lk(g_mtx);
			g_wanted.clear();
			for (auto& r : a_requests) {
				if (g_working && g_working->Same(r)) {
					continue;  // already on it
				}
				g_wanted.push_back(std::move(r));
			}
		}
		g_cv.notify_one();
	}

	bool Take(Result& a_out)
	{
		std::lock_guard lk(g_mtx);
		if (g_done.empty()) {
			return false;
		}
		a_out = std::move(g_done.front());
		g_done.pop_front();
		return true;
	}
}
