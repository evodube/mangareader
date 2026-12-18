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
#include <wincodec.h>

#include "Decode.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Decode
{
	namespace
	{
		thread_local IWICImagingFactory* t_factory = nullptr;
		thread_local bool                t_com = false;

		template <class T>
		struct Ptr
		{
			T* p = nullptr;
			~Ptr()
			{
				if (p) {
					p->Release();
				}
			}
			T** operator&() { return &p; }
			T*  operator->() const { return p; }
			explicit operator bool() const { return p != nullptr; }
		};

		bool Frame(const std::uint8_t* a_data, std::size_t a_size, Ptr<IWICStream>& a_stream, Ptr<IWICBitmapDecoder>& a_dec, Ptr<IWICBitmapFrameDecode>& a_frame, HRESULT& a_hr)
		{
			if (!t_factory || !a_data || a_size == 0 || a_size > 0xFFFFFFFFull) {
				a_hr = E_INVALIDARG;
				return false;
			}
			if (FAILED(a_hr = t_factory->CreateStream(&a_stream)) ||
				FAILED(a_hr = a_stream->InitializeFromMemory(const_cast<BYTE*>(a_data), static_cast<DWORD>(a_size))) ||
				FAILED(a_hr = t_factory->CreateDecoderFromStream(a_stream.p, nullptr, WICDecodeMetadataCacheOnDemand, &a_dec)) ||
				FAILED(a_hr = a_dec->GetFrame(0, &a_frame))) {
				return false;
			}
			return true;
		}
	}

	bool ThreadInit()
	{
		if (t_factory) {
			return true;
		}
		const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		t_com = SUCCEEDED(co);
		return SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&t_factory)));
	}

	void ThreadShutdown()
	{
		if (t_factory) {
			t_factory->Release();
			t_factory = nullptr;
		}
		if (t_com) {
			::CoUninitialize();
			t_com = false;
		}
	}

	bool Size(const std::uint8_t* a_data, std::size_t a_size, int& a_w, int& a_h)
	{
		Ptr<IWICStream>            stream;
		Ptr<IWICBitmapDecoder>     dec;
		Ptr<IWICBitmapFrameDecode> frame;
		HRESULT                    hr = S_OK;
		UINT                       w = 0, h = 0;
		if (!Frame(a_data, a_size, stream, dec, frame, hr) || FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
			return false;
		}
		a_w = static_cast<int>(w);
		a_h = static_cast<int>(h);
		return true;
	}

	bool Pixels(const std::uint8_t* a_data, std::size_t a_size, int a_maxW, int a_maxH, Image& a_out, std::string& a_error, const float* a_crop)
	{
		Ptr<IWICStream>            stream;
		Ptr<IWICBitmapDecoder>     dec;
		Ptr<IWICBitmapFrameDecode> frame;
		HRESULT                    hr = S_OK;
		if (!Frame(a_data, a_size, stream, dec, frame, hr)) {
			a_error = std::format("can't read the picture (0x{:08X}{})", static_cast<std::uint32_t>(hr),
				hr == static_cast<HRESULT>(0x88982F50) ? ": no decoder for this format - WEBP needs the Webp Image Extensions from the Microsoft Store" : "");
			return false;
		}
		UINT w = 0, h = 0;
		if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
			a_error = "the picture has no size";
			return false;
		}
		IWICBitmapSource*     source = frame.p;
		Ptr<IWICBitmapClipper> clipper;
		if (a_crop) {
			WICRect r{};
			r.X = std::clamp(static_cast<INT>(std::lround(a_crop[0] * w)), 0, static_cast<INT>(w) - 1);
			r.Y = std::clamp(static_cast<INT>(std::lround(a_crop[1] * h)), 0, static_cast<INT>(h) - 1);
			r.Width = std::clamp(static_cast<INT>(std::lround(a_crop[2] * w)) - r.X, 1, static_cast<INT>(w) - r.X);
			r.Height = std::clamp(static_cast<INT>(std::lround(a_crop[3] * h)) - r.Y, 1, static_cast<INT>(h) - r.Y);
			if (FAILED(hr = t_factory->CreateBitmapClipper(&clipper)) || FAILED(hr = clipper->Initialize(source, &r))) {
				a_error = std::format("can't cut out part of the picture (0x{:08X})", static_cast<std::uint32_t>(hr));
				return false;
			}
			source = clipper.p;
			w = static_cast<UINT>(r.Width);
			h = static_cast<UINT>(r.Height);
		}
		a_out.fullW = static_cast<int>(w);
		a_out.fullH = static_cast<int>(h);

		// fit inside the box, never larger; and never past what a texture can hold
		double scale = 1.0;
		if (a_maxW > 0) {
			scale = (std::min)(scale, static_cast<double>(a_maxW) / w);
		}
		if (a_maxH > 0) {
			scale = (std::min)(scale, static_cast<double>(a_maxH) / h);
		}
		scale = (std::min)(scale, 8192.0 / (std::max)(w, h));
		const UINT tw = (std::max)(1u, static_cast<UINT>(std::lround(w * scale)));
		const UINT th = (std::max)(1u, static_cast<UINT>(std::lround(h * scale)));

		Ptr<IWICBitmapScaler> scaler;
		if (tw != w || th != h) {
			// Fant: an area average when shrinking - screentone and fine lines don't turn into moire the way a plain
			// texture filter would
			if (FAILED(hr = t_factory->CreateBitmapScaler(&scaler)) || FAILED(hr = scaler->Initialize(source, tw, th, WICBitmapInterpolationModeFant))) {
				a_error = std::format("can't scale the picture (0x{:08X})", static_cast<std::uint32_t>(hr));
				return false;
			}
			source = scaler.p;
		}
		Ptr<IWICFormatConverter> conv;
		if (FAILED(hr = t_factory->CreateFormatConverter(&conv)) ||
			FAILED(hr = conv->Initialize(source, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
			a_error = std::format("can't convert the picture's colours (0x{:08X})", static_cast<std::uint32_t>(hr));
			return false;
		}
		a_out.w = static_cast<int>(tw);
		a_out.h = static_cast<int>(th);
		a_out.rgba.resize(static_cast<std::size_t>(tw) * th * 4);
		if (FAILED(hr = conv->CopyPixels(nullptr, tw * 4, static_cast<UINT>(a_out.rgba.size()), a_out.rgba.data()))) {
			a_error = std::format("can't decode the picture (0x{:08X})", static_cast<std::uint32_t>(hr));
			a_out.rgba.clear();
			return false;
		}
		return true;
	}
}
