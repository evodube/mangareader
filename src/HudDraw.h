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

// The Wasteland HUD look: angled panels and line icons, drawn straight into an ImGui draw list.
// Include after <imgui.h> (with IMGUI_DEFINE_MATH_OPERATORS).

#include <cmath>

namespace hud
{
	// colours (ImGui packs them 0xAABBGGRR)
	inline constexpr ImU32 kLine = IM_COL32(63, 90, 51, 255);         // panel outlines and dividers
	inline constexpr ImU32 kLineSoft = IM_COL32(44, 63, 36, 255);     // under series names
	inline constexpr ImU32 kPanel = IM_COL32(10, 15, 10, 240);        // panel fill
	inline constexpr ImU32 kText = IM_COL32(215, 228, 205, 255);      // titles, icons
	inline constexpr ImU32 kTextDim = IM_COL32(169, 191, 156, 255);   // page count
	inline constexpr ImU32 kTextMuted = IM_COL32(143, 168, 131, 255); // second line, notes
	inline constexpr ImU32 kTextFaint = IM_COL32(127, 152, 115, 255); // labels of volumes not found yet
	inline constexpr ImU32 kHover = IM_COL32(124, 211, 74, 36);       // under a button the mouse is on

	inline ImU32 Fade(ImU32 a_c, float a_a)
	{
		const auto a = static_cast<ImU32>(std::clamp(((a_c >> IM_COL32_A_SHIFT) & 0xFF) * a_a, 0.0f, 255.0f));
		return (a_c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
	}

	// A panel with its four corners cut off at 45 degrees
	inline void Chamfer(ImDrawList* a_dl, ImVec2 a_a, ImVec2 a_b, float a_cut, ImU32 a_fill, ImU32 a_border, float a_thick)
	{
		const float  c = (std::min)(a_cut, (std::min)(a_b.x - a_a.x, a_b.y - a_a.y) * 0.5f);
		const ImVec2 p[8] = { { a_a.x + c, a_a.y }, { a_b.x - c, a_a.y }, { a_b.x, a_a.y + c }, { a_b.x, a_b.y - c }, { a_b.x - c, a_b.y }, { a_a.x + c, a_b.y },
			{ a_a.x, a_b.y - c }, { a_a.x, a_a.y + c } };
		a_dl->AddConvexPolyFilled(p, 8, a_fill);
		if (a_thick > 0.0f) {
			a_dl->AddPolyline(p, 8, a_border, ImDrawFlags_Closed, a_thick);
		}
	}

	// ---- icons: centred on a_c, drawn in a box a_s wide, lines a_t thick
	inline void Minus(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		dl->AddLine(c - ImVec2(s * 0.32f, 0), c + ImVec2(s * 0.32f, 0), col, t);
	}

	inline void ZoomIn(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		const ImVec2 g = c - ImVec2(s * 0.08f, s * 0.08f);
		dl->AddCircle(g, s * 0.28f, col, 28, t);
		dl->AddLine(g + ImVec2(s * 0.2f, s * 0.2f), c + ImVec2(s * 0.4f, s * 0.4f), col, t);
		dl->AddLine(g - ImVec2(s * 0.13f, 0), g + ImVec2(s * 0.13f, 0), col, t);
		dl->AddLine(g - ImVec2(0, s * 0.13f), g + ImVec2(0, s * 0.13f), col, t);
	}

	inline void Fit(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		const float a = s * 0.36f, k = s * 0.16f;
		for (const ImVec2 d : { ImVec2(-1, -1), ImVec2(1, -1), ImVec2(1, 1), ImVec2(-1, 1) }) {
			const ImVec2 corner = c + ImVec2(d.x * a, d.y * a);
			dl->AddLine(corner, corner - ImVec2(d.x * k, 0), col, t);
			dl->AddLine(corner, corner - ImVec2(0, d.y * k), col, t);
			dl->AddLine(corner - ImVec2(d.x * k * 0.2f, d.y * k * 0.2f), c + ImVec2(d.x * s * 0.08f, d.y * s * 0.08f), col, t);
		}
	}

	inline void Chevron(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t, bool a_left)
	{
		const float  dx = s * 0.2f * (a_left ? 1.0f : -1.0f);
		const ImVec2 p[3] = { c + ImVec2(dx, -s * 0.4f), c - ImVec2(dx, 0), c + ImVec2(dx, s * 0.4f) };
		dl->AddPolyline(p, 3, col, ImDrawFlags_None, t);
	}

	inline void Pages(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t, bool a_two)
	{
		const float h = s * 0.36f;
		if (a_two) {
			dl->AddRect(c + ImVec2(-s * 0.42f, -h), c + ImVec2(-s * 0.04f, h), col, s * 0.04f, 0, t);
			dl->AddRect(c + ImVec2(s * 0.04f, -h), c + ImVec2(s * 0.42f, h), col, s * 0.04f, 0, t);
		} else {
			dl->AddRect(c + ImVec2(-s * 0.2f, -h), c + ImVec2(s * 0.2f, h), col, s * 0.04f, 0, t);
		}
	}

	// An open book, with an arrow over it pointing the way the pages are read
	inline void Direction(ImDrawList* dl, ImVec2 c, float s, ImU32 col, ImU32 arrow, float t, bool a_rtl)
	{
		const ImVec2 o = c + ImVec2(0, s * 0.12f);
		const float  w = s * 0.42f, top = -s * 0.08f, bot = s * 0.3f, dip = s * 0.06f;
		const ImVec2 l[5] = { o + ImVec2(0, top + dip), o + ImVec2(-w * 0.5f, top - dip * 0.4f), o + ImVec2(-w, top), o + ImVec2(-w, bot), o + ImVec2(0, bot + dip) };
		const ImVec2 r[5] = { o + ImVec2(0, top + dip), o + ImVec2(w * 0.5f, top - dip * 0.4f), o + ImVec2(w, top), o + ImVec2(w, bot), o + ImVec2(0, bot + dip) };
		dl->AddPolyline(l, 5, col, ImDrawFlags_Closed, t);
		dl->AddPolyline(r, 5, col, ImDrawFlags_Closed, t);
		const float  y = c.y - s * 0.3f, x0 = c.x - s * 0.3f, x1 = c.x + s * 0.3f;
		const float  tip = a_rtl ? x0 : x1, tail = a_rtl ? x1 : x0, d = a_rtl ? 1.0f : -1.0f;
		dl->AddLine(ImVec2(tail, y), ImVec2(tip, y), arrow, t * 1.2f);
		dl->AddLine(ImVec2(tip, y), ImVec2(tip + d * s * 0.12f, y - s * 0.12f), arrow, t * 1.2f);
		dl->AddLine(ImVec2(tip, y), ImVec2(tip + d * s * 0.12f, y + s * 0.12f), arrow, t * 1.2f);
	}

	inline void Cross(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		const float a = s * 0.3f;
		dl->AddLine(c - ImVec2(a, a), c + ImVec2(a, a), col, t);
		dl->AddLine(c + ImVec2(a, -a), c + ImVec2(-a, a), col, t);
	}

	// An eye (a_slashed: with a line through it, "hide")
	inline void Eye(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t, bool a_slashed)
	{
		constexpr int n = 14;
		ImVec2        p[n * 2];
		const float   w = s * 0.42f, h = s * 0.27f;
		for (int i = 0; i < n; ++i) {
			const float u = static_cast<float>(i) / (n - 1);
			const float x = c.x - w + 2.0f * w * u;
			const float y = h * std::sin(u * 3.1415927f);
			p[i] = ImVec2(x, c.y - y);              // the top lid, left to right
			p[n * 2 - 1 - i] = ImVec2(x, c.y + y);  // the bottom lid, back from right to left
		}
		dl->AddPolyline(p, n * 2, col, ImDrawFlags_Closed, t);
		dl->AddCircle(c, s * 0.13f, col, 20, t);
		if (a_slashed) {
			const float a = s * 0.34f;
			dl->AddLine(ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y - a), col, t);
		}
	}

	inline void Gear(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		constexpr int teeth = 8;
		ImVec2        p[teeth * 4];
		const float   r0 = s * 0.31f, r1 = s * 0.42f;
		for (int i = 0; i < teeth; ++i) {
			const float a = (static_cast<float>(i) / teeth) * 6.2831853f;
			const float w = 6.2831853f / teeth;
			const float angles[4] = { a - w * 0.22f, a - w * 0.14f, a + w * 0.14f, a + w * 0.22f };
			const float radii[4] = { r0, r1, r1, r0 };
			for (int k = 0; k < 4; ++k) {
				p[i * 4 + k] = c + ImVec2(std::cos(angles[k]) * radii[k], std::sin(angles[k]) * radii[k]);
			}
		}
		dl->AddPolyline(p, teeth * 4, col, ImDrawFlags_Closed, t);
		dl->AddCircle(c, s * 0.13f, col, 20, t);
	}

	// Books standing on a shelf (the library)
	inline void Shelf(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		const float base = c.y + s * 0.36f;
		dl->AddLine(ImVec2(c.x - s * 0.44f, base), ImVec2(c.x + s * 0.44f, base), col, t);
		dl->AddRect(ImVec2(c.x - s * 0.36f, base - s * 0.62f), ImVec2(c.x - s * 0.2f, base), col, 0, 0, t);
		dl->AddRect(ImVec2(c.x - s * 0.2f, base - s * 0.52f), ImVec2(c.x - s * 0.04f, base), col, 0, 0, t);
		dl->AddRect(ImVec2(c.x - s * 0.04f, base - s * 0.7f), ImVec2(c.x + s * 0.12f, base), col, 0, 0, t);
		const ImVec2 lean[4] = { ImVec2(c.x + s * 0.16f, base), ImVec2(c.x + s * 0.3f, base), ImVec2(c.x + s * 0.44f, base - s * 0.52f),
			ImVec2(c.x + s * 0.3f, base - s * 0.56f) };
		dl->AddPolyline(lean, 4, col, ImDrawFlags_Closed, t);
	}

	inline void Refresh(ImDrawList* dl, ImVec2 c, float s, ImU32 col, float t)
	{
		const float r = s * 0.3f;
		dl->PathArcTo(c, r, -2.6f, 0.2f, 18);
		dl->PathStroke(col, ImDrawFlags_None, t);
		dl->PathArcTo(c, r, 0.54f, 3.34f, 18);
		dl->PathStroke(col, ImDrawFlags_None, t);
		const auto head = [&](float a_ang, float a_dir) {
			const ImVec2 p = c + ImVec2(std::cos(a_ang) * r, std::sin(a_ang) * r);
			const ImVec2 tangent(-std::sin(a_ang) * a_dir, std::cos(a_ang) * a_dir);
			const ImVec2 normal(std::cos(a_ang), std::sin(a_ang));
			dl->AddLine(p, p - tangent * (s * 0.14f) + normal * (s * 0.1f), col, t);
			dl->AddLine(p, p - tangent * (s * 0.14f) - normal * (s * 0.1f), col, t);
		};
		head(0.2f, 1.0f);
		head(3.34f, 1.0f);
	}
}
