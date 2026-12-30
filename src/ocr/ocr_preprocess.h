#pragma once
#include "frame.h"
#include <winrt/Windows.Graphics.Imaging.h>

namespace md::ocr_detail {
bool writePlane(const Frame&,Rect,double scale,bool contrast,std::span<uint8_t>,
                winrt::Windows::Graphics::Imaging::BitmapPlaneDescription);
// An unsupported lock, byte-access interface or layout returns a null bitmap.
winrt::Windows::Graphics::Imaging::SoftwareBitmap tryDirect(const Frame&,Rect,double scale,bool contrast);
winrt::Windows::Graphics::Imaging::SoftwareBitmap copied(const Frame&,Rect,double scale,bool contrast);
}
