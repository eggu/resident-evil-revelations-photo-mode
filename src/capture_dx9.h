#pragma once
#include <d3d9.h>
#include "capture.h"
#include "photo_exif.h"
#include <cstdint>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace photo {
struct Image {
    unsigned width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
};

std::wstring capture_folder(const wchar_t *configured);
std::string path_utf8(const std::wstring &path);
FrameExtent capture_extent(IDirect3DDevice9 *device);
HRESULT read_frame(IDirect3DDevice9 *device, Image &image, FrameExtent extent);
HRESULT save_png(const Image &image, const std::wstring &folder, std::wstring &file, const wchar_t *label = L"");
using PngRow = std::function<HRESULT(unsigned, std::uint8_t *)>;
HRESULT save_png_rows(unsigned width, unsigned height, const std::wstring &folder, std::wstring &file,
                      const wchar_t *label, const PngRow &writeRow, const std::atomic<bool> *cancel = nullptr);
// The camera data written into the photos saved from now on.
void set_photo_info(PhotoInfo info);
void report_capture_cost(ULONGLONG start, std::size_t pixelBytes, std::size_t accumulationBytes);
}
