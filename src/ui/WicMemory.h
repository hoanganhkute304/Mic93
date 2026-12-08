#pragma once

#include <wincodec.h>
#include <algorithm>
#include <climits>
#include <cstdint>
#include <vector>

// Decode only the resolution that will be uploaded. WIC scales before CopyPixels,
// avoiding a full-resolution RGBA vector and a second downscaled vector in RAM.
// Callers provide an initialized COM apartment and retain ownership of source/factory.
static bool WicMemoryFitImageSize(UINT sourceW, UINT sourceH, UINT maxW, UINT maxH,
    UINT& width, UINT& height) {
    width = sourceW; height = sourceH;
    if (!sourceW || !sourceH || !maxW || !maxH) return false;
    if (width > maxW) {
        width = maxW;
        height = std::max<UINT>(1, static_cast<UINT>(static_cast<std::uint64_t>(sourceH) * maxW / sourceW));
    }
    if (height > maxH) {
        height = maxH;
        width = std::max<UINT>(1, static_cast<UINT>(static_cast<std::uint64_t>(sourceW) * maxH / sourceH));
    }
    return true;
}

static bool DecodeWicRgbaBounded(IWICImagingFactory* factory, IWICBitmapSource* source,
    UINT maxW, UINT maxH, UINT& width, UINT& height,
    std::vector<unsigned char>& rgba) {
    rgba.clear(); width = height = 0;
    if (!factory || !source) return false;
    UINT sourceW = 0, sourceH = 0;
    if (FAILED(source->GetSize(&sourceW, &sourceH)) || sourceW > 32768 || sourceH > 32768 ||
        !WicMemoryFitImageSize(sourceW, sourceH, maxW, maxH, width, height)) return false;
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    // CopyPixels and its stride accept UINT; reject sizes that cannot be expressed.
    if (bytes > 16u * 1024u * 1024u || bytes > UINT_MAX || width > UINT_MAX / 4) return false;
    IWICBitmapScaler* scaler = nullptr;
    IWICBitmapSource* input = source;
    if (width != sourceW || height != sourceH) {
        if (FAILED(factory->CreateBitmapScaler(&scaler)) || !scaler) return false;
        if (FAILED(scaler->Initialize(source, width, height, WICBitmapInterpolationModeFant))) {
            scaler->Release();
            return false;
        }
        input = scaler;
    }
    IWICFormatConverter* converter = nullptr;
    HRESULT result = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(result) && converter) {
        result = converter->Initialize(input, GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(result)) {
            rgba.resize(static_cast<std::size_t>(bytes));
            result = converter->CopyPixels(nullptr, width * 4,
                static_cast<UINT>(bytes), rgba.data());
        }
        converter->Release();
    } else result = E_FAIL;
    if (scaler) scaler->Release();
    if (FAILED(result)) { rgba.clear(); width = height = 0; return false; }
    return true;
}
