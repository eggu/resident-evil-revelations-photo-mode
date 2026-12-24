#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <shlobj.h>
#include <psapi.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <new>
#include "capture.h"
#include "capture_dx9.h"
#include "panel.h"

namespace photo {
namespace {
template<class T> struct Com {
    T *ptr{};
    ~Com() { if (ptr) ptr->Release(); }
    T *operator->() const { return ptr; }
};

double elapsed(LARGE_INTEGER start, LARGE_INTEGER end) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return 1000.0 * (end.QuadPart - start.QuadPart) / frequency.QuadPart;
}

HRESULT log_timing(const char *label, HRESULT status, double ms) {
    if (SUCCEEDED(status) && !panel::verbose_log()) return status; // failures always, timings with the verbose log
    char line[160];
    snprintf(line, sizeof line, "Capture %s %.2f ms HRESULT=0x%08lx", label, ms, static_cast<unsigned long>(status));
    panel::log_line(line);
    return status;
}

HRESULT encode(unsigned width, unsigned height, const std::wstring &file, const PngRow &writeRow) {
    Com<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWICImagingFactory, reinterpret_cast<void **>(&factory.ptr));
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> frame;
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream.ptr);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder.ptr);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.ptr, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame.ptr, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && !IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    if (SUCCEEDED(hr)) {
        Com<IWICMetadataQueryWriter> metadata;
        if (SUCCEEDED(frame->GetMetadataQueryWriter(&metadata.ptr))) {
            PROPVARIANT srgb{};
            srgb.vt = VT_UI1;
            srgb.bVal = 0;
            metadata->SetMetadataByName(L"/sRGB/RenderingIntent", &srgb);
        }
        std::vector<BYTE> row(width * 3);
        for (unsigned y = 0; y < height && SUCCEEDED(hr); ++y) {
            hr = writeRow(y, row.data());
            if (SUCCEEDED(hr)) hr = frame->WritePixels(1, row.size(), row.size(), row.data());
        }
    }
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    return hr;
}
}

void report_capture_cost(ULONGLONG start, std::size_t pixelBytes, std::size_t accumulationBytes) {
    if (!panel::verbose_log()) return;
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof counters;
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    char line[190];
    snprintf(line, sizeof line, "Quality capture total %llu ms CPU buffers pixels=%zu accumulation=%zu process workingSet=%zu peak=%zu",
             GetTickCount64() - start, pixelBytes, accumulationBytes, std::size_t(counters.WorkingSetSize),
             std::size_t(counters.PeakWorkingSetSize));
    panel::log_line(line);
}

std::wstring capture_folder(const wchar_t *configured) {
    if (*configured) {
        wchar_t expanded[32768];
        DWORD len = ExpandEnvironmentStringsW(configured, expanded, std::size(expanded));
        return len && len <= std::size(expanded) ? expanded : configured;
    }
    // Under Wine the prefix's Pictures folder may be a plain folder inside the prefix rather than a link to the
    // host's; Wine names the host home folder in WINEHOMEDIR (\??\Z:\Users\name), so photos go to its Pictures.
    wchar_t home[MAX_PATH];
    const DWORD homeLength = GetEnvironmentVariableW(L"WINEHOMEDIR", home, MAX_PATH);
    if (homeLength && homeLength < MAX_PATH) {
        std::wstring pictures = home;
        if (pictures.rfind(L"\\??\\", 0) == 0) pictures.erase(0, 4);
        pictures += L"\\Pictures";
        const DWORD attributes = GetFileAttributesW(pictures.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return pictures + L"\\RE Revelations Photo Mode";
    }
    PWSTR pictures = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_DONT_VERIFY, nullptr, &pictures))) {
        std::wstring path = pictures;
        CoTaskMemFree(pictures);
        return path + L"\\RE Revelations Photo Mode";
    }
    wchar_t fallback[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, SHGFP_TYPE_CURRENT, fallback)))
        return std::wstring(fallback) + L"\\RE Revelations Photo Mode";
    return {};
}

std::string path_utf8(const std::wstring &path) {
    int length = WideCharToMultiByte(CP_UTF8, 0, path.data(), path.size(), nullptr, 0, nullptr, nullptr);
    std::string result(length, '\0');
    if (length) WideCharToMultiByte(CP_UTF8, 0, path.data(), path.size(), result.data(), length, nullptr, nullptr);
    return result;
}

FrameExtent capture_extent(IDirect3DDevice9 *device) {
    Com<IDirect3DSurface9> back;
    D3DSURFACE_DESC desc{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back.ptr)) ||
        FAILED(back->GetDesc(&desc))) return {};
    return {desc.Width, desc.Height};
}

HRESULT read_frame(IDirect3DDevice9 *device, Image &image, FrameExtent extent) {
    Com<IDirect3DSurface9> back, resolved, system;
    D3DSURFACE_DESC desc{};
    HRESULT hr = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back.ptr);
    if (SUCCEEDED(hr)) hr = back->GetDesc(&desc);
    if (FAILED(hr)) return log_timing("backbuffer", hr, 0);
    if (!extent.width || !extent.height) extent = {desc.Width, desc.Height};
    if (extent.width > desc.Width || extent.height > desc.Height)
        return log_timing("scene extent changed", E_ABORT, 0);
    if (!capture_size(desc.Width, desc.Height)) return log_timing("dimensions", E_OUTOFMEMORY, 0);
    if (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8)
        return log_timing("unsupported backbuffer format", D3DERR_NOTAVAILABLE, 0);

    LARGE_INTEGER start, stop;
    QueryPerformanceCounter(&start);
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        hr = device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved.ptr, nullptr);
        if (SUCCEEDED(hr)) hr = device->StretchRect(back.ptr, nullptr, resolved.ptr, nullptr, D3DTEXF_NONE);
    }
    QueryPerformanceCounter(&stop);
    log_timing(resolved.ptr || FAILED(hr) ? "MSAA resolve" : "resolve skipped", hr, elapsed(start, stop));
    if (FAILED(hr)) return hr;

    QueryPerformanceCounter(&start);
    hr = device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &system.ptr, nullptr);
    if (SUCCEEDED(hr)) hr = device->GetRenderTargetData(resolved.ptr ? resolved.ptr : back.ptr, system.ptr);
    D3DLOCKED_RECT locked{};
    if (SUCCEEDED(hr)) hr = system->LockRect(&locked, nullptr, D3DLOCK_READONLY);
    if (SUCCEEDED(hr)) {
        try {
            const std::size_t stride = std::size_t(extent.width) * 4;
            if (locked.Pitch < 0 || std::size_t(locked.Pitch) < stride) hr = D3DERR_INVALIDCALL;
            if (SUCCEEDED(hr)) {
                image.pixels.resize(stride * extent.height);
                const auto *bits = static_cast<const BYTE *>(locked.pBits);
                for (unsigned y = 0; y < extent.height; ++y)
                    memcpy(image.pixels.data() + y * stride, bits + std::size_t(y) * locked.Pitch, stride);
                image.width = extent.width;
                image.height = extent.height;
            }
        } catch (const std::bad_alloc &) {
            hr = E_OUTOFMEMORY;
        }
        system->UnlockRect();
    }
    QueryPerformanceCounter(&stop);
    return log_timing("GetRenderTargetData and copy", hr, elapsed(start, stop));
}

namespace {
SRWLOCK infoLock = SRWLOCK_INIT;
PhotoInfo photoInfo;

// Copies the finished PNG to `file` with the camera data after its header, in pieces: a 3x photo is large for a 32-bit game.
bool copy_with_info(const std::wstring &png, const std::wstring &file, const SYSTEMTIME &taken, unsigned width, unsigned height) {
    AcquireSRWLockShared(&infoLock);
    const PhotoInfo info = photoInfo;
    ReleaseSRWLockShared(&infoLock);
    char when[24];
    snprintf(when, sizeof when, "%04u:%02u:%02u %02u:%02u:%02u", unsigned(taken.wYear) % 10000, unsigned(taken.wMonth) % 100,
             unsigned(taken.wDay) % 100, unsigned(taken.wHour) % 100, unsigned(taken.wMinute) % 100, unsigned(taken.wSecond) % 100);
    const auto chunk = png_chunk("eXIf", exif_tiff(info, when, width, height));
    std::vector<BYTE> block(1 << 18);
    HANDLE in = CreateFileW(png.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return false;
    HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    const auto put = [&](const BYTE *data, size_t size) {
        DWORD written = 0;
        return WriteFile(out, data, DWORD(size), &written, nullptr) && written == size;
    };
    DWORD count = 0;
    bool ok = out != INVALID_HANDLE_VALUE && ReadFile(in, block.data(), DWORD(pngHeaderBytes), &count, nullptr) &&
              count == pngHeaderBytes && png_header(block.data()) && put(block.data(), count) && put(chunk.data(), chunk.size());
    while (ok && (ok = ReadFile(in, block.data(), DWORD(block.size()), &count, nullptr)) && count) ok = put(block.data(), count);
    CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) ok = CloseHandle(out) && ok;
    return ok;
}
}

void set_photo_info(PhotoInfo info) {
    AcquireSRWLockExclusive(&infoLock);
    photoInfo = std::move(info);
    ReleaseSRWLockExclusive(&infoLock);
}

HRESULT save_png_rows(unsigned width, unsigned height, const std::wstring &folder, std::wstring &file,
                      const wchar_t *label, const PngRow &writeRow, const std::atomic<bool> *cancel) {
    LARGE_INTEGER start, stop;
    QueryPerformanceCounter(&start);
    HRESULT hr = E_FAIL;
    std::wstring temp;
    try {
        std::error_code error;
        if (!folder.empty()) std::filesystem::create_directories(folder, error);
        if (folder.empty() || error) return log_timing("Pictures directory", E_FAIL, 0);
        SYSTEMTIME now;
        GetLocalTime(&now);
        static std::atomic<unsigned> index{};
        wchar_t name[128];
        swprintf(name, std::size(name), L"RERev-%04u%02u%02u-%02u%02u%02u-%03u-%lu-%u-%ux%u%ls.png",
                 unsigned(now.wYear), unsigned(now.wMonth), unsigned(now.wDay), unsigned(now.wHour), unsigned(now.wMinute),
                 unsigned(now.wSecond), unsigned(now.wMilliseconds), GetCurrentProcessId(), ++index, width, height, label);
        file = (std::filesystem::path(folder) / name).wstring();
        temp = file + L".tmp";
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) {
            try {
                hr = encode(width, height, temp, writeRow);
            } catch (const std::bad_alloc &) {
                hr = E_OUTOFMEMORY;
            }
            if (SUCCEEDED(com)) CoUninitialize();
        } else {
            hr = com;
        }
        if (cancel && cancel->load()) hr = E_ABORT;
        if (SUCCEEDED(hr)) { // without the camera data the photo itself is still saved
            const std::wstring tagged = file + L".exif.tmp";
            if (!copy_with_info(temp, tagged, now, width, height) || !MoveFileExW(tagged.c_str(), temp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                panel::log_line("Camera data could not be added to the photo");
                DeleteFileW(tagged.c_str());
            }
        }
        if (SUCCEEDED(hr) && !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH))
            hr = HRESULT_FROM_WIN32(GetLastError());
    } catch (const std::bad_alloc &) {
        hr = E_OUTOFMEMORY;
    } catch (const std::filesystem::filesystem_error &) {
        hr = E_FAIL;
    }
    if (FAILED(hr) && !temp.empty()) DeleteFileW(temp.c_str());
    QueryPerformanceCounter(&stop);
    return log_timing("PNG encode and publish", hr, elapsed(start, stop));
}

HRESULT save_png(const Image &image, const std::wstring &folder, std::wstring &file, const wchar_t *label) {
    return save_png_rows(image.width, image.height, folder, file, label, [&](unsigned y, std::uint8_t *row) {
        bgr_row(row, image.pixels.data() + std::size_t(y) * image.width * 4, image.width);
        return S_OK;
    });
}
}
