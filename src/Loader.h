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

// One thread of our own that does all the slow work: opening a volume, unzipping pages and turning them into pixels.
// The game's render thread only asks for things and picks up what's ready, so turning a page never stalls a frame.
// Compiled without the precompiled header.

#include "Decode.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Loader
{
	enum class Kind : std::uint8_t
	{
		Open,   // open a volume: its page count
		Probe,  // a page's size only (is it a double page?)
		Page,   // a page's pixels, made to fit maxW x maxH (0 x 0: full size)
		Thumb   // a volume's cover (its first page), small, for the library
	};

	struct Request
	{
		Kind                  kind = Kind::Open;
		std::string           volume;  // the volume's id
		std::filesystem::path path;
		int                   page = 0;
		int                   maxW = 0, maxH = 0;
		int                   level = 0;  // Page: 0 = fit to the screen, 1 = full size (for zooming in)
		bool                  picture = false;  // Thumb: path is a picture file (a game texture), not a volume
		float                 crop[4]{ 0, 0, 1, 1 };  // Thumb with picture: the part to show

		[[nodiscard]] bool Same(const Request& a_o) const
		{
			return kind == a_o.kind && page == a_o.page && level == a_o.level && maxW == a_o.maxW && maxH == a_o.maxH && picture == a_o.picture && volume == a_o.volume;
		}
	};

	struct Result
	{
		Request       request;
		bool          ok = false;
		std::string   error;
		int           pageCount = 0;  // Open
		int           w = 0, h = 0;   // Probe / Page / Thumb: the picture's own size
		Decode::Image image;          // Page / Thumb
	};

	void Start();
	void Stop();

	// Everything wanted right now, most wanted first. Replaces whatever was still waiting.
	void Want(std::vector<Request> a_requests);

	// Done work, oldest first
	bool Take(Result& a_out);
}
