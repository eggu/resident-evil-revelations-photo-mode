// Photo capture: screen-resolution photos at any time, and frozen free-camera photos rendered as several frames
// (aperture samples for depth of field, tiles of a 2x2 or 3x3 grid) through the projection getter (game.cpp).
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>
#include "accum_dx9.h"
#include "capture.h"
#include "capture_dx9.h"
#include "game.h"
#include "grade_dx9.h"
#include "lens.h"
#include "panel.h"
#include "shoot.h"
#include "view_math.h"

namespace shoot {
namespace {
enum class Phase { Idle, Prepare, Reference, Probe, Render, Encoding };

struct TileFile {
    HANDLE file = INVALID_HANDLE_VALUE;
    std::wstring path;
};

Phase phase = Phase::Idle;
Request job;
constexpr unsigned kShotTimeout = 120; // frames without the getter using the shot
unsigned framesSinceShot, waitFrames, shotId, tile, sample, samples, width, height;
float radius, focusW;
bool quality, restoreHud, flipY;
std::string fallbackReason; // prefixed to the save message
photo::Image reference, graded; // raw for the projection probe, graded for its fallback
std::vector<TileFile> tiles;
std::atomic<bool> encoding{};
std::atomic<float> encodeProgress{};
SRWLOCK messageLock = SRWLOCK_INIT;
std::string lastMessage;

void say(const std::string &text) {
    AcquireSRWLockExclusive(&messageLock);
    lastMessage = text;
    ReleaseSRWLockExclusive(&messageLock);
    panel::log_line(text.c_str());
}
std::string hresult(const char *what, HRESULT hr) {
    char line[160];
    snprintf(line, sizeof line, "%s (0x%08lx)", what, (unsigned long)hr);
    return line;
}

void close_tiles(bool remove) {
    for (auto &t : tiles) {
        if (t.file != INVALID_HANDLE_VALUE) CloseHandle(t.file);
        if (remove && !t.path.empty()) DeleteFileW(t.path.c_str());
    }
    tiles.clear();
}
void finish() {
    game::set_shot({});
    if (restoreHud) game::set_hud_hidden(false);
    restoreHud = false;
    phase = Phase::Idle;
}
void fail(const std::string &text) {
    close_tiles(true);
    finish();
    say(text);
}

void save_async(photo::Image image, photo::Grade grade, bool positional, std::wstring folder, const wchar_t *label) {
    encoding.store(true);
    std::string prefix = std::move(fallbackReason);
    fallbackReason.clear();
    std::thread([image = std::move(image), grade, positional, folder = std::move(folder), label, prefix]() {
        try {
        std::wstring file;
        const auto seed = std::uint32_t(GetTickCount64() * 2654435761ull);
        const HRESULT hr = photo::save_png_rows(image.width, image.height, folder, file, label, [&](unsigned y, std::uint8_t *row) {
            photo::bgr_row(row, image.pixels.data() + std::size_t(y) * image.width * 4, image.width);
            if (positional) photo::apply_positional_row(grade, row, y, image.width, image.height, seed);
            return S_OK;
        });
        say(prefix + (SUCCEEDED(hr) ? std::string(panel::tr("Saved ", "저장함: ")) + photo::path_utf8(file)
                                    : hresult(panel::tr("Saving the photo failed", "사진 저장 실패"), hr)));
        } catch (...) {
            say(panel::tr("Saving the photo failed", "사진 저장 실패"));
        }
        encoding.store(false);
    }).detach();
}

// Rows of the grid photo read back from the tile files (BGRA, row-major per tile).
void encode_tiles_async() {
    encoding.store(true);
    encodeProgress.store(0);
    auto files = std::make_shared<std::vector<TileFile>>(std::move(tiles));
    tiles.clear();
    const unsigned grid = job.grid, w = width, h = height;
    const photo::Grade grade = job.grade;
    std::wstring folder = job.folder;
    const bool dof = samples > 1;
    std::thread([files, grid, w, h, grade, folder, dof]() {
        try {
        std::vector<std::uint8_t> strip(std::size_t(w) * 4);
        std::wstring file;
        const auto seed = std::uint32_t(GetTickCount64() * 2654435761ull);
        wchar_t label[32];
        swprintf(label, 32, L"-%ux%ls", grid, dof ? L"-dof" : L"");
        const HRESULT hr = photo::save_png_rows(w * grid, h * grid, folder, file, label, [&](unsigned y, std::uint8_t *row) {
            const unsigned ty = y / h, py = y % h;
            for (unsigned tx = 0; tx < grid; ++tx) {
                TileFile &t = (*files)[ty * grid + tx];
                LARGE_INTEGER offset;
                offset.QuadPart = LONGLONG(py) * w * 4;
                DWORD read = 0;
                if (!SetFilePointerEx(t.file, offset, nullptr, FILE_BEGIN) ||
                    !ReadFile(t.file, strip.data(), DWORD(strip.size()), &read, nullptr) || read != strip.size())
                    return HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_HANDLE_EOF);
                photo::bgr_row(row + std::size_t(tx) * w * 3, strip.data(), w);
            }
            photo::apply_positional_row(grade, row, y, w * grid, h * grid, seed);
            encodeProgress.store(float(y + 1) / (h * grid));
            return S_OK;
        });
        say(SUCCEEDED(hr) ? std::string(panel::tr("Saved ", "저장함: ")) + photo::path_utf8(file)
                          : hresult(panel::tr("Saving the photo failed", "사진 저장 실패"), hr));
        } catch (...) {
            say(panel::tr("Saving the photo failed", "사진 저장 실패"));
        }
        for (auto &t : *files)
            if (t.file != INVALID_HANDLE_VALUE) CloseHandle(t.file); // delete-on-close removes the file
        encoding.store(false);
    }).detach();
}

bool write_tile(const photo::Image &image) {
    wchar_t folder[MAX_PATH], path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, folder) || !GetTempFileNameW(folder, L"rph", 0, path)) return false;
    TileFile t;
    t.path = path;
    t.file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr); // gone even if the game exits
    if (t.file == INVALID_HANDLE_VALUE) {
        DeleteFileW(path);
        return false;
    }
    tiles.push_back(t);
    DWORD written = 0;
    return WriteFile(t.file, image.pixels.data(), DWORD(image.pixels.size()), &written, nullptr) && written == image.pixels.size();
}

void next_shot() {
    game::Shot s{};
    s.id = ++shotId;
    if (phase == Phase::Probe) {
        s.grid = 2, s.tile = 0; // a 2x enlargement of the top-left quarter: unmistakable when the renderer uses it
    } else {
        s.grid = job.grid, s.tile = tile, s.flipY = flipY;
        if (samples > 1) {
            const auto lens = photo::lens_sample(sample, samples, radius);
            s.lensX = lens.x, s.lensY = lens.y, s.jitterX = lens.jitterX, s.jitterY = lens.jitterY;
        }
        s.focusW = focusW;
    }
    s.width = width, s.height = height;
    game::set_shot(s);
    waitFrames = framesSinceShot = 0;
}
// True once the getter has used the current shot and `settleFrames` frames have been presented since.
bool shot_timed_out() { return framesSinceShot > kShotTimeout; }
bool shot_ready() {
    ++framesSinceShot;
    if (game::applied_shot() != shotId) return false;
    return ++waitFrames > job.settleFrames;
}

void render_frame(IDirect3DDevice9 *device) {
    if (!shot_ready()) {
        if (shot_timed_out()) fail(panel::tr("The game camera stopped answering; photo cancelled", "게임 카메라가 응답하지 않아 촬영을 취소함"));
        return;
    }
    HRESULT hr = S_OK;
    if (samples > 1) {
        hr = photo::accumulate_back_buffer(device, sample == 0);
        if (FAILED(hr)) return fail(hresult(panel::tr("Lens sum failed", "렌즈 합성 실패"), hr));
        if (++sample < samples) return next_shot();
        hr = photo::show_accumulation(device);
    }
    const float full[4] = {0, 0, 1, 1};
    if (SUCCEEDED(hr) && job.grade.applies(true)) photo::draw_grade(device, job.grade, full, false); // vignette, grain: once, whole photo
    photo::Image image;
    if (SUCCEEDED(hr)) hr = photo::read_frame(device, image, {width, height});
    if (FAILED(hr)) return fail(hresult(panel::tr("Reading the frame failed", "화면 읽기 실패"), hr));
    if (!write_tile(image)) return fail(panel::tr("Writing a tile to the temp folder failed", "임시 폴더에 타일을 쓰지 못함"));
    sample = 0;
    if (++tile < job.grid * job.grid) return next_shot();
    game::set_shot({});
    if (restoreHud) game::set_hud_hidden(false);
    restoreHud = false;
    phase = Phase::Encoding;
    encode_tiles_async();
}
}

bool needs_free_camera(const Request &r) { return r.grid > 1 || r.dof; }

bool start(const Request &r, bool frozenFreeCamera) {
    if (phase != Phase::Idle || encoding.load()) return false;
    job = r;
    job.grid = std::clamp(job.grid, 1u, 3u);
    if (!job.grade.applies(true)) job.grade = photo::Grade{}; // off or neutral: no colour, vignette or grain
    flipY = false;
    fallbackReason.clear();
    quality = needs_free_camera(job);
    if (quality && !frozenFreeCamera) {
        say(panel::tr("High resolution and depth of field need the world frozen and the free camera on",
                      "고해상도와 피사계 심도는 월드 정지와 자유 카메라를 켠 상태에서만 찍을 수 있음"));
        return false;
    }
    restoreHud = (job.hideHud || quality) && !game::hud_hidden();
    if (restoreHud) game::set_hud_hidden(true);
    phase = Phase::Prepare;
    waitFrames = 0;
    say(panel::tr("Taking a photo...", "촬영 중..."));
    return true;
}

void cancel() {
    if (phase == Phase::Idle || phase == Phase::Encoding) return;
    fail(panel::tr("Photo cancelled", "촬영 취소"));
}

void frame(IDirect3DDevice9 *device) {
    if (phase == Phase::Encoding && !encoding.load()) phase = Phase::Idle;
    if (phase == Phase::Idle || phase == Phase::Encoding) return;
    const auto extent = photo::capture_extent(device);
    if (phase == Phase::Prepare) {
        if (++waitFrames <= job.settleFrames) return; // the HUD disappears a frame or two later
        width = extent.width, height = extent.height;
        if (!width || !height) return fail(panel::tr("No back buffer to read", "읽을 화면이 없음"));
        if (!quality) {
            photo::Image image; // the colour preview is already on the back buffer
            const HRESULT hr = photo::read_frame(device, image, extent);
            if (FAILED(hr)) return fail(hresult(panel::tr("Reading the frame failed", "화면 읽기 실패"), hr));
            finish();
            phase = Phase::Encoding;
            save_async(std::move(image), job.grade, false, job.folder, L"");
            return;
        }
        phase = Phase::Reference;
    }
    if (extent.width != width || extent.height != height) return fail(panel::tr("The screen size changed", "화면 크기가 바뀜"));
    if (phase == Phase::Reference) {
        HRESULT hr = photo::read_frame(device, reference, extent);
        const float full[4] = {0, 0, 1, 1};
        if (SUCCEEDED(hr) && job.grade.applies(true)) photo::draw_grade(device, job.grade, full, false);
        if (SUCCEEDED(hr)) hr = photo::read_frame(device, graded, extent);
        if (FAILED(hr)) return fail(hresult(panel::tr("Reading the frame failed", "화면 읽기 실패"), hr));
        phase = Phase::Probe;
        return next_shot();
    }
    if (phase == Phase::Probe) {
        const bool timedOut = !shot_ready() && shot_timed_out();
        if (!timedOut && game::applied_shot() != shotId) return;
        if (!timedOut && waitFrames <= job.settleFrames) return;
        photo::Image probe;
        const HRESULT hr = photo::read_frame(device, probe, extent);
        if (FAILED(hr)) return fail(hresult(panel::tr("Reading the frame failed", "화면 읽기 실패"), hr));
        double errors[4] = {};
        photo::quadrant_errors(reference.pixels.data(), probe.pixels.data(), width, height, errors);
        const auto result = timedOut ? photo::ProbeResult::NoMatch : photo::probe_result(errors);
        char line[200];
        snprintf(line, sizeof line, "Projection probe%s: quarter errors %.1f %.1f %.1f %.1f -> %s", timedOut ? " timed out" : "",
                 errors[0], errors[1], errors[2], errors[3],
                 result == photo::ProbeResult::Expected ? "expected" : result == photo::ProbeResult::Mirrored ? "mirrored" : "no match");
        panel::log_line(line);
        if (result == photo::ProbeResult::NoMatch) {
            // The getter override does not reach the rendered frame as expected: keep the screen-resolution photo.
            game::set_shot({});
            phase = Phase::Encoding;
            if (restoreHud) game::set_hud_hidden(false);
            restoreHud = false;
            reference = {};
            fallbackReason = panel::tr("The camera change did not reach the picture as expected, so it was saved at screen resolution. ",
                                       "카메라 변경이 화면에 예상대로 반영되지 않아 화면 해상도로 저장함. ");
            save_async(std::move(graded), job.grade, true, job.folder, L"-fallback");
            return;
        }
        flipY = result == photo::ProbeResult::Mirrored;
        reference = graded = {};
        tile = sample = 0;
        samples = 1;
        radius = 0;
        focusW = 0;
        if (job.dof) {
            const float p00 = game::projection_p00();
            radius = photo::lens_radius(p00, job.fNumber, job.boost);
            const float coc = photo::coc_pixels(radius, p00, width * job.grid, job.focus, 0);
            samples = std::min(photo::lens_samples_for(coc), std::max(job.maxSamples, 2u));
            focusW = job.focus;
        }
        phase = Phase::Render;
        return next_shot();
    }
    if (phase == Phase::Render) render_frame(device);
}

bool busy() { return phase != Phase::Idle || encoding.load(); }
bool preview_allowed() { return phase == Phase::Idle || phase == Phase::Encoding || (phase == Phase::Prepare && !quality); }
float progress() {
    if (phase == Phase::Encoding || encoding.load()) return .9f + .1f * encodeProgress.load();
    if (phase != Phase::Render) return 0;
    const unsigned total = job.grid * job.grid * samples;
    return total ? .9f * float(tile * samples + sample) / total : 0;
}
std::string message() {
    AcquireSRWLockShared(&messageLock);
    std::string text = lastMessage;
    ReleaseSRWLockShared(&messageLock);
    return text;
}
}
