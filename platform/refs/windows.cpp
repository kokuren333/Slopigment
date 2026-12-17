// SPDX-License-Identifier: Apache-2.0
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "product/generation/refs/detail.hpp"
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <stdexcept>
#include <vector>

namespace slopigment::studio::creative::refs_detail {
namespace {
void check(HRESULT result) {
    if (FAILED(result)) throw std::invalid_argument("JPEG decode failed");
}

struct Apartment {
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Apartment() {
        // A host thread may already be in a single-threaded apartment.
        if (status != RPC_E_CHANGED_MODE) check(status);
    }
    Apartment(const Apartment&) = delete;
    ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
};

template<class T> struct Object {
    T* ptr{};
    Object() = default;
    Object(const Object&) = delete;
    ~Object() { if (ptr) ptr->Release(); }
    T* operator->() const { return ptr; }
};
} // namespace

gui::RgbaImage decode_jpeg(Data bytes, unsigned width, unsigned height) {
    const auto count = pixels(width, height);
    if (bytes.empty() || bytes.size() > reference_max_bytes)
        throw std::invalid_argument("invalid JPEG size");

    Apartment apartment;
    // IWICStream borrows mutable storage. Keep a private buffer alive until
    // every decoder object has been released, including on failure.
    std::vector<BYTE> storage(bytes.begin(), bytes.end());
    Object<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&factory.ptr)));
    Object<IWICStream> stream;
    check(factory->CreateStream(&stream.ptr));
    check(stream->InitializeFromMemory(storage.data(), static_cast<DWORD>(storage.size())));

    // Select the Windows JPEG decoder explicitly. No extension guessing,
    // file system, URI resolution, thumbnail or metadata export.
    Object<IWICBitmapDecoder> decoder;
    check(CoCreateInstance(CLSID_WICJpegDecoder, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&decoder.ptr)));
    check(decoder->Initialize(stream.ptr, WICDecodeMetadataCacheOnDemand));
    UINT frames{};
    check(decoder->GetFrameCount(&frames));
    if (frames != 1) throw std::invalid_argument("invalid JPEG frame count");
    Object<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0, &frame.ptr));
    UINT w{}, h{};
    check(frame->GetSize(&w, &h));
    if (w != width || h != height) throw std::invalid_argument("invalid JPEG dimensions");
    Object<IWICFormatConverter> rgba;
    check(factory->CreateFormatConverter(&rgba.ptr));
    check(rgba->Initialize(frame.ptr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                           nullptr, 0, WICBitmapPaletteTypeCustom));
    gui::RgbaImage image{static_cast<int>(w), static_cast<int>(h), {}};
    image.rgba.resize(count * 4);
    check(rgba->CopyPixels(nullptr, 4 * w, static_cast<UINT>(image.rgba.size()), image.rgba.data()));
    return image;
}
} // namespace slopigment::studio::creative::refs_detail
