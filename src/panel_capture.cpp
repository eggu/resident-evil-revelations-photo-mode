#include "panel_internal.h"
#include "shutter.h"
#include <mmsystem.h>

// Capture state machine: PNG, tiles, lens samples, focus probe and the projection hook.
namespace panel {
float zoom_fov_limit(const photo::Settings &settings) {
    const float aspect = cameraAspect.load();
    return aspect > 0 ? std::min(settings.maxFov, photo::vertical_fov_for_focal_length(150.f, aspect)) : settings.minFov;
}

// Every frame of a capture comes through here. The first one decides whether the scene is pillarboxed (a 2.35:1
// cutscene on a wider screen); the bars are then cut off every frame of that capture, so the tiles, seams and photo
// use the rendered area only (tiles render inside the same narrower viewport).
unsigned screen_width() { return nativeWidth; }
unsigned screen_height() { return nativeHeight; }

HRESULT read_scene(IDirect3DDevice9 *device, photo::Image &image) {
    const HRESULT hr = photo::read_frame(device, image, {nativeWidth, nativeHeight});
    if (FAILED(hr)) return hr;
    if (!pillarChecked) {
        pillarChecked = true;
        // In a cutscene the bars follow from the screen size (bloom and the grade can blur them in the pixels).
        const unsigned measured = photo::pillarbox_width(image.pixels.data(), image.width, image.height);
        // Only when the outermost columns are dark (a mod that removes the bars leaves picture there).
        const unsigned expected = scene_in_cutscene() && photo::edge_columns_mean(image.pixels.data(), image.width, image.height) <= 40
                                      ? photo::cutscene_pillarbox(image.width, image.height) : 0;
        capturePillar = expected ? expected : measured;
        if (capturePillar) {
            char line[160];
            snprintf(line, sizeof line, "Capture: %u px black bars at both sides (pillarboxed %s, measured %u), photo uses %ux%u",
                     capturePillar, expected ? "cutscene" : "scene", measured, image.width - 2 * capturePillar, image.height);
            log_line(line);
        }
    }
    photo::crop_columns(image.pixels, image.width, image.height, capturePillar);
    // A widened cutscene can leave a thin black line from its bar sprites (hidden, this is the safety net).
    if (cutscene_widened()) {
        const unsigned filled = photo::fill_black_bands(image.pixels.data(), image.width, image.height);
        static unsigned reported;
        if (filled && filled != reported) {
            reported = filled;
            char line[100];
            snprintf(line, sizeof line, "Capture: %u black line rows of the widened cutscene filled", filled);
            log_line(line);
        }
    }
    return hr;
}

void set_overlays(bool off) {
    if (!off) {
        for (void *unit : overlaysOff) set_unit_drawn(unit, true);
        overlaysOff.clear();
        return;
    }
    if (!overlaysOff.empty()) return;
    EngineFilter found[64];
    const unsigned count = engine_filters(found, std::size(found));
    for (unsigned i = 0; i < count; ++i)
        // uTVNoiseFilter: the cutscene film border and noise, drawn at every tile's own edges (the vertical seams of
        // tiled cutscene photos); its border comes back through the fitted plane layer, its per-frame noise does not.
        if ((!strcmp(found[i].name, "uImagePlaneFilter") || !strcmp(found[i].name, "uTVNoiseFilter")) &&
            set_unit_drawn(found[i].unit, false)) {
            overlaysOff.push_back(found[i].unit);
            log_line((std::string("Tile capture: screen overlay ") + found[i].name + " off").c_str());
        }
}

// The shutter through winmm, which mixes beside the game's own audio: the recorded Olympus E-1 (CC0,
// assets/shutter-olympus-e1.wav) or the synthesized click (shutter.h).
const std::uint8_t recordedShutter[] = {
#include "shutter_olympus.inc"
};

void play_shutter() {
    static std::vector<std::uint8_t> wav;
    static int volume = -1, kind = -1;
    if (!layout.shutter) return;
    if (volume != layout.shutterVolume || kind != layout.shutterKind) {
        PlaySoundA(nullptr, nullptr, 0); // the playing buffer must stay valid until it is replaced
        wav = layout.shutterKind == 1 ? photo::shutter_wav(layout.shutterVolume) :
              photo::scaled_wav(recordedShutter, sizeof recordedShutter, layout.shutterVolume);
        volume = layout.shutterVolume;
        kind = layout.shutterKind;
    }
    static bool reported;
    if ((wav.empty() || !PlaySoundA(reinterpret_cast<LPCSTR>(wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT)) &&
        !reported) {
        reported = true;
        log_line("Shutter sound could not play (winmm PlaySound)");
    }
}

void end_jitter() {
    set_overlays(false);
    jitterCode.store(0);
    sampleRun.store(0);
    pathOn.store(false);
    markTick.store(0);
    preview.active = false;
    lensActive.store(false);
    focusProbe.store(false);
    filters::set_capture_lock(false, false);
}

void save_capture_preview(IDirect3DDevice9 *device) {
    if (capturePreview) return;
    IDirect3DSurface9 *back = nullptr, *target = nullptr;
    D3DSURFACE_DESC desc{};
    HRESULT result = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(result)) result = back->GetDesc(&desc);
    if (SUCCEEDED(result)) {
        result = device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET,
                                       desc.Format, D3DPOOL_DEFAULT, &capturePreview, nullptr);
    }
    if (SUCCEEDED(result)) result = capturePreview->GetSurfaceLevel(0, &target);
    if (SUCCEEDED(result)) result = device->StretchRect(back, nullptr, target, nullptr, D3DTEXF_NONE);
    if (target) target->Release();
    if (back) back->Release();
    if (FAILED(result)) {
        if (capturePreview) capturePreview->Release();
        capturePreview = nullptr;
        log_line("Capture preview snapshot unavailable");
    }
}

void clear_capture() {
    if (capturePreview) {
        capturePreview->Release();
        capturePreview = nullptr;
    }
    end_jitter();
    skipBlur.store(false);
    probe = Probe::None;
    probeFrame = {};

    if (tiles) tiles->cancel.store(true);
    tiles.reset();
    encoding = false;
    captureHud.store(false);
    captureHidesHud.store(true);
    stillCapture.store(false);
    hudFrame = {};
    hudDelay = 0;
    seamRetried = false;
    stageArm = stageTiles = stageEncode = 0;
    holdPose.store(false);
    currentShot = requestedShot = Shot::None;
    firstFrame = {};
    focusLeft = {};
    focusStage = 0;
    apertureSession = false;
    if (lab.active) apply_variant(lab.variants[lab.current], false);
    lab = {};
    extraShiftY.store(0);
    extraFlipY.store(false);
    gpuSample = 0;
    fastLens = runLens = synced = false;
    syncStep = 0;
    captureWarmup = 0;
    pillarChecked = false;
    capturePillar = 0;
}

void queue_frame(const photo::TileLayout &tileLayout, unsigned index, unsigned samples, unsigned sample, unsigned warmup) {
    jitterCamera.store(firstCamera);
    jitterHits.store(0);
    jitterCaller.store(0);
    for (auto &counter : projectionConsumers) counter.store(0);
    blurDrawn.store(0);
    blurSkipped.store(0);
    jitterLayout = tileLayout;
    jitterTile.store(index | samples << 8);
    jitterSample.store(sample);
    jitterCode.store(1u << 28);
    captureWarmup = warmup + kEngineSettle;
}

// The unshifted native frame (identity and bloom probes).
void queue_native(unsigned warmup) { queue_frame(photo::grid_layout(tiles->width, tiles->height, 1), 0, 1, 0, warmup); }

void queue_tile() {
    if (!stageTiles) stageTiles = GetTickCount64();
    const bool weighted = apertureSession && runLens && photo::sample_weighted(lens_bokeh());
    pathOn.store(weighted);
    sampleRun.store(apertureSession && runLens && (!weighted || synced) ? sessionSamples : 0);
    queue_frame(tiles->layout, tiles->tile(), tiles->samples, tiles->sample(), 2);
    runTick = gameFrames.load(); // the frames after this one surely render the new tile and run
}

// What the photo's EXIF says: the lens and focus of the running shot, distances in metres (the game counts centimetres).
void describe_photo(const photo::Image &picture, bool lensShot) {
    static const char *const shapes[] = {"Circle", "Bubble", "Blades", "Cat eye", "Smooth", "Onion", "Star", "Heart"};
    photo::PhotoInfo info;
    info.camera = "Resident Evil Revelations";
    info.software = std::string("RE Revelations Photo Mode ") + versionText;
    info.focal35 = photo::focal_length_35mm(cameraP00.load());
    if (lensShot) {
        const auto b = lens_bokeh();
        info.fNumber = lensFNumber.load();
        info.subjectMetres = lensFocus.load() / 100;
        info.lens = std::string(shapes[std::clamp(b.shape, 0, int(std::size(shapes)) - 1)]) + " bokeh";
        char text[200];
        int n = snprintf(text, sizeof text, "%u lens samples, blur x%.1f", sessionSamples, lensBoost.load());
        const auto add = [&](const char *name, float value) { n += snprintf(text + n, sizeof text - n, ", %s %.2f", name, value); };
        if (b.swirl > 0) add("swirl", b.swirl);
        if (b.fringe != 0) add("colour fringe", b.fringe);
        if (b.squeeze > 1.01f) add("anamorphic", b.squeeze);
        if (b.highlight > 0) add("highlight boost", b.highlight);
        info.description = text;
    }
    // Everything in focus is a stopped-down lens.
    if (!lensShot) info.fNumber = 8, info.description = "no depth of field";
    static const photo::LinearSamples lut;
    double light = 0;
    size_t count = 0;
    for (size_t i = 0; i + 2 < picture.pixels.size(); i += 4 * 101, ++count)
        light += .0722 * lut.decode[picture.pixels[i]] + .7152 * lut.decode[picture.pixels[i + 1]] + .2126 * lut.decode[picture.pixels[i + 2]];
    const auto exposure = photo::camera_exposure(info.focal35, info.fNumber, count ? float(light / count / 8191) : .18f);
    info.shutter = exposure.shutter, info.iso = exposure.iso;
    if (grade.enabled) info.exposureBias = grade.ev;
    info.description += ", shutter and ISO estimated";
    photo::set_photo_info(std::move(info));
}

void publish_png(const photo::Image &image, const wchar_t *label) {
    describe_photo(image, false);
    std::wstring file;
    const auto effects = photo_effects();
    const auto frame = photo::frame_rect(image.width, image.height, photo::Aspect(layout.aspect), layout.frameOffset / 100.f);
    // The quick photo is the screen as is: with the HUD in it the glow would spread over the HUD, so it is skipped then.
    photo::GlowFields glow;
    if (effects.glow() && !captureHidesHud.load()) log_line("Quick photo: HUD shown, highlight diffusion and halation skipped");
    else if (effects.glow()) {
        try {
            glow = photo::glow_fields(image.pixels.data(), image.width, image.height, effects);
        } catch (const std::bad_alloc &) {
            log_line("Quick photo: out of memory for the glow, saved without it");
        }
    }
    static const photo::LinearSamples lut;
    const std::uint32_t seed = GetTickCount() * 2654435761u; // one grain field for this photo
    captureResult = photo::save_png_rows(unsigned(frame.w), unsigned(frame.h), captureDirectory, file, label,
        [&](unsigned y, std::uint8_t *row) -> HRESULT {
            photo::bgr_row(row, image.pixels.data() + (std::size_t(frame.y + y) * image.width + frame.x) * 4, unsigned(frame.w));
            photo::apply_glow_row(glow, effects, row, unsigned(frame.w), float(frame.x), float(frame.y + y), 1,
                                  [&](std::uint8_t v) { return lut.decode[v] / 8191.f; },
                                  [&](float v) { return lut.encode[std::size_t(std::lround(std::clamp(v, 0.f, 1.f) * 8191))]; });
            photo::apply_positional_row(effects, row, y, unsigned(frame.w), unsigned(frame.h), seed);
            return S_OK;
        });
    if (SUCCEEDED(captureResult)) {
        log_line(("PNG saved: " + photo::path_utf8(file)).c_str());
        lastPhoto = std::move(file);
        lastPhotoTick = GetTickCount();
    }
}

bool same_capture_view(const State &state, const photo::Image &image) {
    return firstCamera == state.camera && firstView == state.view && memcmp(&firstPose, &state.pose, sizeof firstPose) == 0 &&
           (tiles ? tiles->width == image.width && tiles->height == image.height :
            firstFrame.width == image.width && firstFrame.height == image.height);
}

void abort_capture(HRESULT status, const char *reason) {
    char detail[190];
    snprintf(detail, sizeof detail, "Capture failed (%s) HRESULT=0x%08lx", reason, static_cast<unsigned long>(status));
    log_line(detail);
    captureResult = status;
    clear_capture();
}

void start_encoding(photo::TileFallback fallback, const char *reason) {
    // A finished seam lab must not see its own E_PENDING again while the fallback is written.
    tiles->result.store(S_FALSE);
    // Another guard band does not change the lens-sample residue: lens tiles never render twice for a seam.
    tiles->lensSamples.store(apertureSession);
    tiles->retryOnSeam.store(!seamRetried && tiles->layout.count() > 1 && (!apertureSession || captureSettings.diagnostics));
    if (!stageEncode) stageEncode = GetTickCount64();
    if (apertureSession && stageTiles) {
        char line[220];
        snprintf(line, sizeof line, "Depth of field shot (%s): %u lens samples x %u tile(s), %u frame(s) each, renders %llu ms, "
                 "projections off the game thread %u", fastLens && runLens ? "fast" : tiles->layout.count() > 1 ? "tiles" : "slow", sessionSamples, tiles->layout.count(), runLens ? 1 : 2 + kEngineSettle,
                 stageEncode - stageTiles, foreignProjections.load());
        log_line(line);
    }
    end_jitter();
    skipBlur.store(false);
    describe_photo(tiles->reference, apertureSession && fallback == photo::TileFallback::None);
    if (reason) log_line(reason);
    try {
        std::thread([job = tiles, folder = captureDirectory, fallback] {
            if (fallback != photo::TileFallback::None) job->save_fallback(folder, fallback);
            else job->encode(folder);
        }).detach();
        encoding = true;
    } catch (const std::system_error &) {
        abort_capture(E_FAIL, "PNG worker could not start");
    } catch (const std::bad_alloc &) {
        abort_capture(E_OUTOFMEMORY, "PNG worker allocation");
    }
}

void projection_evidence(const char *stage) {
    if (!verbose_log()) return;
    char line[250];
    snprintf(line, sizeof line, "%s calls [836300=%u 6398C6=%u 600E5F=%u other=%u] last=%08lx motionBlur pass=%u bypass=%u",
             stage, projectionConsumers[0].load(), projectionConsumers[1].load(), projectionConsumers[2].load(),
             projectionConsumers[3].load(), static_cast<unsigned long>(jitterCaller.load()),
             blurDrawn.load(), blurSkipped.load());
    log_line(line);
}

void accept_tile(photo::Image &image) {
    const auto hits = jitterHits.load();
    if (verbose_log()) {
        char line[200];
        snprintf(line, sizeof line, "Tile render %u/%u sample=%u/%u projection matches=%u",
                 tiles->tile() + 1, tiles->layout.count(), tiles->sample() + 1, tiles->samples, hits);
        log_line(line);
    }
    projection_evidence("Tile projection");
    if (!hits) return start_encoding(photo::TileFallback::Projection,
                                     "Tile quality rejected: gameplay projection did not run; writing native fallback");
    if (tiles->sample() == 0) tiles->raw(image, captureDirectory, L"render");
    const auto status = tiles->accept(image);
    if (FAILED(status)) return abort_capture(status, "tile accumulation or temporary file");
    if (tiles->frames < tiles->total()) queue_tile();
    else start_encoding();
}

// Tiles without lens samples. The motion blur warmup comparison (three extra renders) runs only in the
// diagnostic mode; tiles always render with the motion blur bypassed.
void start_plain_tiles() {
    if (captureSettings.diagnostics) {
        probe = Probe::Early;
        return queue_frame(tiles->layout, 0, tiles->samples, 0, 1);
    }
    probe = Probe::None;
    skipBlur.store(true);
    queue_tile();
}

// Depth of field photos: motion blur is bypassed (the projection changes every sample) and every
// tile renders the same lens sequence, summed on the GPU.
void start_lens_tiles() {
    probe = Probe::None;
    skipBlur.store(true);
    lensActive.store(true);
    gpuSample = 0;
    queue_tile();
}

void apply_variant(const SeamVariant &v, bool on) {
    extraShiftY.store(on && v.kind == SeamVariant::Shift ? v.shiftY : 0.f);
    extraFlipY.store(on && v.kind == SeamVariant::FlipY);
    if (v.kind == SeamVariant::FilterOff) {
        if (on) lab.unitWasDrawn = set_unit_drawn(v.unit, false);
        else if (lab.unitWasDrawn) set_unit_drawn(v.unit, true);
    }
}

photo::TileLayout variant_layout(const SeamVariant &v) {
    return v.kind == SeamVariant::EqualGuards ? photo::with_guards(lab.layout, photo::GuardMode::Equal) : lab.layout;
}

void queue_lab_tile() {
    const auto &v = lab.variants[lab.current];
    queue_frame(variant_layout(v), lab.phase == 0 ? lab.upperIndex : lab.lowerIndex, 1, 0, 3);
}

// A rejected seam renders the tiles once more with equal guard bands (the seam lab's best variant at
// 3440x1440 in 0.13.0); a second rejection writes the native fallback. The full lab is a diagnostic.
void retry_seam_once() {
    encoding = false;
    seamRetried = true;
    const auto next = photo::with_guards(tiles->layout, photo::GuardMode::Equal);
    if (!tiles->restart(&next)) return abort_capture(E_FAIL, "tile spool restart");
    char line[120];
    snprintf(line, sizeof line, "Tile seam rejected: rendering once more with equal guard bands %dx%d", next.guardX, next.guardY);
    log_line(line);
    if (!tiles->plane.empty()) set_overlays(true);
    filters::set_capture_lock(true, !tiles->bloomLayer.empty());
    stageTiles = stageEncode = 0;
    if (apertureSession) return start_lens_tiles();
    probe = Probe::None;
    skipBlur.store(true);
    queue_tile();
}

// Stage times of a quality capture; the measured total also corrects the next estimate.
void report_stages() {
    if (!stageArm) return;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG tilesAt = stageTiles ? stageTiles : now, encodeAt = stageEncode ? stageEncode : now;
    char line[220];
    if (verbose_log()) {
        snprintf(line, sizeof line, "Quality capture stages: probes %llu ms, renders %llu ms, encode %llu ms, total %llu ms "
                 "(estimate %.0f ms%s)", tilesAt - stageArm, encodeAt - tilesAt, now - encodeAt, now - stageArm, captureEstimateMs,
                 seamRetried ? ", seam retried" : "");
        log_line(line);
    }
    if (captureEstimateMs > 0) {
        lastEstimateMs = captureEstimateMs;
        lastActualMs = double(now - stageArm);
    }
}

#ifdef PHOTO_MODE_DEVELOPER
// One capture, no user steps: the upper and lower tile of the first column are rendered under each
// variant and their overlap compared; a projection variant that passes is used for the photo.
void start_seam_lab() {
    encoding = false;
    lab = {};
    lab.active = lab.ran = true;
    seamRetried = true;
    lab.layout = tiles->layout;
    // The pair of the rejected seam: the first two tiles of the top row for a left-right seam, else the first column.
    const unsigned worst = tiles->worstSeam.load();
    const bool leftRight = tiles->leftRightSeam.load() && lab.layout.nx > 1;
    lab.upperIndex = 0;
    lab.lowerIndex = leftRight ? 1 : lab.layout.nx;
    if (worst && (worst >> 8) < lab.layout.count()) { // the worst visible seam (0.22.61: the lower pair)
        lab.upperIndex = worst & 255;
        lab.lowerIndex = worst >> 8;
    }
    using K = SeamVariant;
    lab.variants = {{K::Baseline, 0, nullptr, "baseline", -1}, {K::EqualGuards, 0, nullptr, "equal guard bands", -1},
                    {K::Shift, .5f, nullptr, "vertical shift +0.5 px", -1}, {K::Shift, -.5f, nullptr, "vertical shift -0.5 px", -1},
                    {K::FlipY, 0, nullptr, "flipped vertical offset", -1}};
    EngineFilter found[64];
    const unsigned count = engine_filters(found, std::size(found));
    for (unsigned i = 0; i < count; ++i) lab.variants.push_back({K::FilterOff, 0, found[i].unit, found[i].name, -1});
    char line[120];
    snprintf(line, sizeof line, "Seam lab: %u variants, %u engine filters, tiles %u/%u",
             unsigned(lab.variants.size()), count, lab.upperIndex + 1, lab.lowerIndex + 1);
    log_line(line);
    filters::set_capture_lock(true, !tiles->bloomLayer.empty());
    if (!tiles->plane.empty()) set_overlays(true);
    lensActive.store(false);
    skipBlur.store(true);
    apply_variant(lab.variants[0], true);
    queue_lab_tile();
}

void finish_seam_lab() {
    lab.active = false;
    extraShiftY.store(0);
    extraFlipY.store(false);
    const SeamVariant *best = nullptr, *bestFilter = nullptr;
    for (const auto &v : lab.variants) {
        if (v.error < 0) continue;
        if (v.kind == SeamVariant::FilterOff) {
            if (!bestFilter || v.error < bestFilter->error) bestFilter = &v;
        } else if (v.kind != SeamVariant::Baseline && v.error <= 1.0 && (!best || v.error < best->error)) best = &v;
    }
    char line[200];
    snprintf(line, sizeof line, "Seam lab result: baseline %.3f; best correction %s %.3f; best filter off %s %.3f",
             lab.variants[0].error, best ? best->name : "none", best ? best->error : -1.0,
             bestFilter ? bestFilter->name : "none", bestFilter ? bestFilter->error : -1.0);
    log_line(line);
    if (!best) return start_encoding(photo::TileFallback::Overlap, "Seam lab: no projection correction passed; writing native fallback");
    if (best->kind == SeamVariant::Shift) extraShiftY.store(best->shiftY);
    if (best->kind == SeamVariant::FlipY) extraFlipY.store(true);
    const auto corrected = variant_layout(*best);
    if (!tiles->restart(&corrected)) return abort_capture(E_FAIL, "tile spool restart");
    if (!tiles->plane.empty()) set_overlays(true);
    snprintf(line, sizeof line, "Seam lab: rendering the photo again with %s", best->name);
    log_line(line);
    filters::set_capture_lock(true, !tiles->bloomLayer.empty());
    if (apertureSession) return start_lens_tiles();
    probe = Probe::None;
    skipBlur.store(true);
    queue_tile();
}

void seam_lab_frame(photo::Image &image) {
    if (!jitterHits.load()) {
        apply_variant(lab.variants[lab.current], false);
        lab.active = false;
        return start_encoding(photo::TileFallback::Projection, "Seam lab: projection did not run; writing native fallback");
    }
    if (lab.phase == 0) {
        lab.upper = std::move(image);
        lab.phase = 1;
        return queue_lab_tile();
    }
    auto &v = lab.variants[lab.current];
    v.error = photo::vertical_seam_error(variant_layout(v), lab.upperIndex, lab.upper.pixels.data(), lab.lowerIndex,
                                         image.pixels.data());
    char line[160];
    snprintf(line, sizeof line, "Seam lab %u/%u %s: tile %u/%u overlap mean abs RGB=%.3f", lab.current + 1,
             unsigned(lab.variants.size()), v.name, lab.upperIndex + 1, lab.lowerIndex + 1, v.error);
    log_line(line);
    apply_variant(v, false);
    lab.phase = 0;
    if (++lab.current >= lab.variants.size()) return finish_seam_lab();
    apply_variant(lab.variants[lab.current], true);
    queue_lab_tile();
}

#endif

// Shutter button, photo key and pad: a quick screen PNG when nothing needs several renders,
// otherwise the frozen quality capture (2x/3x, samples, depth of field).
bool request_photo(const State &state) {
    const unsigned grid = captureSettings.render_grid();
    const bool aperture = current_dof_mode(state) == photo::DofMode::Aperture;
    const bool quick = !aperture && !photo::portrait_aspect(photo::Aspect(layout.aspect)) && grid == 1 && captureSettings.samples == 1;
    const bool frozenCamera = state.frozen && state.camera;
    const bool tooLarge = nativeWidth && (!photo::capture_size(nativeWidth, nativeHeight) ||
                                        !photo::layout_valid(photo_layout(nativeWidth, nativeHeight, grid)));
    if (state.cameraReason != photo::Unavailable::None || tooLarge || (!quick && !frozenCamera)) {
        log_line("Photo request ignored: needs gameplay, world freeze and the free or fixed camera, or a smaller output");
        return false;
    }
    requestedShot = quick && !frozenCamera ? Shot::Png : Shot::Quality;
    return true;
}

// Renders one game frame shifted by half a picture and finds the picture that shows it, so every later picture's lens
// sample is known however many frames the renderer lags. The lens stands still meanwhile.
void sync_lens_run(IDirect3DDevice9 *device) {
    constexpr int pictures = 6 + kEngineSettle;
    static photo::Image before;
    static float change[pictures];
    static unsigned shown[pictures];
    photo::Image image;
    if (const HRESULT hr = read_scene(device, image); FAILED(hr)) return abort_capture(hr, "lens sync readback");
    if (!syncStep) {
        before = std::move(image);
        markTick.store(gameFrames.load() + 2);
        syncStep = 1;
        return;
    }
    const size_t bytes = std::min(before.pixels.size(), image.pixels.size());
    double sum = 0;
    size_t count = 0;
    for (size_t i = 0; i < bytes; i += 401, ++count) sum += std::abs(int(before.pixels[i]) - int(image.pixels[i]));
    change[syncStep - 1] = count ? float(sum / count) : 0;
    shown[syncStep - 1] = presents;
    if (++syncStep <= unsigned(pictures)) return;
    const int found = photo::marked_picture(change, pictures);
    char line[200];
    if (found >= 0) {
        pictureOffset = markTick.load() - shown[found];
        synced = true;
        snprintf(line, sizeof line, "Lens sync: pictures are %d game frame(s) behind (change %.1f)", int(gameFrames.load() - picture_tick()), change[found]);
    } else {
        runLens = false;
        snprintf(line, sizeof line, "Lens sync: the shifted frame was not found (%.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f); %u frames per sample",
                 change[0], change[1], change[2], change[3], change[4], change[5], change[6], change[7], 2 + kEngineSettle);
    }
    log_line(line);
    markTick.store(0);
    syncStep = 0;
    before = {};
    queue_tile();
}

void lens_capture_frame(IDirect3DDevice9 *device, const State &state) {
    const bool weightedRun = runLens && pathOn.load();
    if (weightedRun && !synced) return sync_lens_run(device);
    if (weightedRun && int(picture_tick() - runTick) <= 0) return; // still a picture from before this run
    if (!jitterHits.load())
        return start_encoding(photo::TileFallback::Projection, "Lens sample: gameplay projection did not run; writing native fallback");
    if (gpuSample == 0) runStart = gameFrames.load();
    const unsigned shownSample = weightedRun ? lensPath[picture_tick() % sessionSamples].load() : gpuSample;
    const HRESULT added = photo::accumulate_back_buffer(
        device, gpuSample == 0, lens_weights(shownSample, sessionSamples, lens_bokeh(), photo::tile_window(jitterLayout, jitterTile.load() & 255),
                                         photo::photo_frame(jitterLayout)));
    if (FAILED(added)) return abort_capture(added, "GPU lens accumulation");
    if (++gpuSample < sessionSamples) {
        if (runLens) return; // the game thread moves on by itself
        jitterSample.store(gpuSample);
        jitterHits.store(0);
        captureWarmup = 1 + kEngineSettle;
        return;
    }
    // The lag may differ by one with the threads' phase; more means that a game frame was not shown or shown twice.
    if (const unsigned ticks = gameFrames.load() - runStart; runLens && !photo::sample_run_complete(sessionSamples, ticks)) {
        char line[160];
        snprintf(line, sizeof line, "Fast lens samples: %u game frames for %u pictures; this photo goes on with %u frames per sample",
                 ticks, sessionSamples, 2 + kEngineSettle);
        log_line(line);
        runLens = false;
        gpuSample = 0;
        return queue_tile();
    }
    photo::Image image;
    HRESULT hr = photo::show_accumulation(device);
    // The colour grade applies once to the lens average, as on screen.
    if (SUCCEEDED(hr)) preview_grade(device, state);
    if (SUCCEEDED(hr)) hr = read_scene(device, image);
    if (FAILED(hr)) return abort_capture(hr, "lens average readback");
    gpuSample = 0;
    accept_tile(image);
}

void capture_tile_frame(photo::Image &image) {
    if (probe == Probe::None) return accept_tile(image);
    if (!jitterHits.load()) return start_encoding(photo::TileFallback::Projection,
                                                  "Tile diagnostic: verified projection hook did not run; writing native fallback");
    projection_evidence("Tile diagnostic projection");
    switch (probe) {
        case Probe::Identity: {
            const auto d = photo::frame_difference(tiles->reference.pixels.data(), image.pixels.data(), image.width * image.height);
            char line[180];
            snprintf(line, sizeof line, "Native vs 1x1 zero-offset projection pixels=%u changed=%u over12=%u mean abs RGB=%.5f max=%u",
                     image.width * image.height, d.changed, d.large, d.meanError, d.maximum);
            log_line(line);
            {
                // Where the difference is: a local one (HUD, overlay) or the whole frame (frame noise, projection).
                const auto cells = photo::grid_errors(tiles->reference.pixels.data(), image.pixels.data(), image.width, image.height);
                char grid[260];
                int n = snprintf(grid, sizeof grid, "Identity difference by 4x4 region (rows top to bottom):");
                for (unsigned i = 0; i < 16 && n < int(sizeof grid) - 8; ++i) n += snprintf(grid + n, sizeof grid - n, "%s%.2f", i % 4 ? " " : " | ", cells[i]);
                log_line(grid);
                if (!tiles->hudLayer.empty()) {
                    photo::RGBDifference inHud, outside;
                    for (unsigned i = 0; i < image.width * image.height; ++i) {
                        const auto *l = &tiles->hudLayer[std::size_t(i) * 3];
                        (l[0] || l[1] || l[2] ? inHud : outside).add(tiles->reference.pixels.data() + i * 4, image.pixels.data() + i * 4);
                    }
                    snprintf(line, sizeof line, "Identity difference inside the HUD area %.3f (%llu px), outside %.3f", inHud.mean(),
                             static_cast<unsigned long long>(inHud.count), outside.mean());
                    log_line(line);
                }
                snprintf(line, sizeof line, "Identity allowance from the frozen two-frame noise: mean %.3f, large %u",
                         captureNoise.meanError, captureNoise.large);
                log_line(line);
            }
            if (!photo::identity_matches(d, captureNoise, image.width * image.height))
                return start_encoding(photo::TileFallback::Identity,
                                      "Tile quality rejected: 1x1 identity differs from native; writing native fallback");
            const bool singleRender = tiles->layout.count() == 1 && tiles->layout.magnification() == 1;
            if (!apertureSession && singleRender && tiles->samples == 1) return accept_tile(image);
            // Hold the reference frame's exposure for every later render; tiles also render without bloom.
            filters::set_capture_lock(true, !singleRender);
            if (singleRender) {
                if (apertureSession) start_lens_tiles();
                else {
                    probe = Probe::None;
                    queue_tile();
                }
                break;
            }
            probe = Probe::BloomOff;
            queue_native(2);
            break;
        }
        case Probe::BloomOff:
            tiles->raw(image, captureDirectory, L"native-bloom-off");
            if (!tiles->measure_bloom(image)) {
                filters::set_capture_lock(true, false);
                log_line("Tile bloom: native layer unavailable, tiles keep their own bloom");
            }
            // A screen-space colour overlay is drawn whole into every tile (it made the vertical seams):
            // tiles render without it and its effect is refitted from this frame and one without it.
            set_overlays(true);
            if (!overlaysOff.empty()) {
                probeFrame = std::move(image);
                probe = Probe::PlaneOff;
                queue_native(2);
                break;
            }
            // The native bloom frame is unshifted; lens samples start with the tiles.
            if (apertureSession) {
                start_lens_tiles();
                break;
            }
            start_plain_tiles();
            break;
        case Probe::PlaneOff: {
            tiles->raw(image, captureDirectory, L"native-overlay-off");
            tiles->plane = photo::fit_plane_layer(probeFrame.pixels.data(), image.pixels.data(), image.width, image.height);
            const auto diff = photo::frame_difference(probeFrame.pixels.data(), image.pixels.data(), image.width * image.height);
            char line[160];
            if (verbose_log()) {
                snprintf(line, sizeof line, "Screen overlay layer: %u overlay unit(s) off, native on vs off mean abs RGB=%.3f max=%u",
                         unsigned(overlaysOff.size()), diff.meanError, diff.maximum);
                log_line(line);
            }
            probeFrame = {};
            if (apertureSession) {
                start_lens_tiles();
                break;
            }
            start_plain_tiles();
            break;
        }
        case Probe::Early:
            tiles->raw(image, captureDirectory, L"warmup-early");
            probeFrame = std::move(image);
            probe = Probe::Settled;
            captureWarmup = 2 + kEngineSettle;
            break;
        case Probe::Settled:
            report_region_comparison("Warmup early vs settled (native blur)", probeFrame, image, tiles->settings, tiles->layout, 0);
            onPasses = blurDrawn.load();
            tiles->raw(image, captureDirectory, L"motion-blur-on");
            probeFrame = std::move(image);
            skipBlur.store(true);
            probe = Probe::FilterOff;
            queue_tile();
            break;
        case Probe::FilterOff: {
            report_region_comparison("Settled native vs bypassed motion blur", probeFrame, image, tiles->settings, tiles->layout, 0);
            char passes[110];
            snprintf(passes, sizeof passes, "Motion blur controlled comparison: native calls=%u bypassed calls=%u", onPasses, blurSkipped.load());
            log_line(passes);
            probeFrame = {};
            probe = Probe::None;
            accept_tile(image);
            break;
        }
        case Probe::None: break;
    }
}

void focus_frame(const State &state, photo::Image &image) {
    if (focusStage == 0) {
        firstPose = state.pose;
        firstCamera = state.camera;
        firstView = state.view;
        firstFrame = std::move(image);
        focusProbe.store(true);
        lensActive.store(true);
        probeSign.store(-1);
        queue_frame(photo::grid_layout(firstFrame.width, firstFrame.height, 1), 0, 1, 0, 2);
        focusStage = 1;
        return;
    }
    if (!same_capture_view(state, image)) return abort_capture(E_ABORT, "camera or pose changed during the focus probe");
    if (!jitterHits.load()) {
        focusMessage = "projection";
        log_line("Focus probe failed: the gameplay projection did not run");
        return clear_capture();
    }
    if (focusStage == 1) {
        focusLeft = std::move(image);
        probeSign.store(1);
        queue_frame(photo::grid_layout(focusLeft.width, focusLeft.height, 1), 0, 1, 0, 2);
        focusStage = 2;
        return;
    }
    const unsigned px = std::min(unsigned(focusX.load() * image.width), image.width - 1);
    const unsigned py = std::min(unsigned(focusY.load() * image.height), image.height - 1);
    const int range = int(std::min(320u, image.width / 8));
    // The clicked spot first; then a wider window; then the best of eight nearby points.
    const char *how = "ok";
    auto measured = photo::measure_disparity(focusLeft.pixels.data(), image.pixels.data(), image.width, image.height, px, py, range);
    if (!measured) {
        how = "wide";
        measured = photo::measure_disparity(focusLeft.pixels.data(), image.pixels.data(), image.width, image.height, px, py, range, 28);
    }
    if (!measured) {
        how = "near";
        const int step = int(std::max(24u, image.width / 70));
        for (int i = 0; i < 8; ++i) {
            const int nx = int(px) + int(std::lround(step * std::cos(i * .785398f)));
            const int ny = int(py) + int(std::lround(step * std::sin(i * .785398f)));
            if (nx < 0 || ny < 0 || nx >= int(image.width) || ny >= int(image.height)) continue;
            const auto candidate = photo::measure_disparity(focusLeft.pixels.data(), image.pixels.data(), image.width,
                                                            image.height, unsigned(nx), unsigned(ny), range, 16);
            if (candidate && (!measured || candidate->confidence > measured->confidence)) measured = candidate;
        }
    }
    char line[220];
    if (measured) {
        const float distance = photo::distance_from_disparity(measured->disparity, probeBaseline.load(), probeP00.load(), image.width);
        dof.focus = std::clamp(distance, photo::minFocus, photo::maxFocus);
        focusMeasured = dof.focus;
        focusMessage = how;
        snprintf(line, sizeof line, "Focus probe (%s) at %u,%u: disparity=%.2f px confidence=%.2f baseline=%.3f P00=%.4f -> focus %.1f",
                 how, px, py, measured->disparity, measured->confidence, probeBaseline.load(), probeP00.load(), dof.focus);
    } else {
        focusMessage = "flat";
        snprintf(line, sizeof line, "Focus probe at %u,%u: no reliable match (flat detail or outside %d px); focus kept at %.1f",
                 px, py, range, dof.focus);
    }
    log_line(line);
    clear_capture();
}

// Black line probe: a widened cutscene can leave a thin full-width black line (rows 1084-1089 on 2560x1440,
// 0.22.61-0.22.64) drawn by something that kept the old cutscene area. Once per game run, on a frozen widened
// cutscene with no photo in progress, each drawn unit class (then all screen layouts) is left undrawn for two
// frames while the scene frame is read back before the colour preview; the first one whose absence removes the line
// stays undrawn while cutscenes are widened (by class name in later cutscenes too).
struct BlackLineProbe {
    int stage = 0;          // 0 waiting, 1 baseline, 2 testing, 3 done
    unsigned wait = 0, row = 0, rows = 0, index = 0, classCount = 0;
    ProbeClass classes[96];
    bool wasDrawn[96]{};
    std::string found;      // the class (or "layouts") that drew the line, kept for later cutscenes
    bool appliedFound = false;
} blackLine;

void probe_set(unsigned index, bool off) {
    auto &b = blackLine;
    if (index < b.classCount) {
        auto &c = b.classes[index];
        for (unsigned i = 0; i < c.count && i < std::size(b.wasDrawn); ++i) {
            if (off) b.wasDrawn[i] = set_unit_drawn(c.units[i], false);
            else if (b.wasDrawn[i]) set_unit_drawn(c.units[i], true);
        }
    } else set_probe_hide_layouts(off);
}

bool probe_line_present(IDirect3DDevice9 *device) {
    photo::Image image;
    if (FAILED(photo::read_frame(device, image, {nativeWidth, nativeHeight}))) return true;
    unsigned start = 0, count = 0;
    return photo::find_black_band(image.pixels.data(), image.width, image.height, start, count) &&
           start <= blackLine.row + 2 && start + count + 2 >= blackLine.row + blackLine.rows;
}

void keep_found(const char *how) {
    auto &b = blackLine;
    if (b.found == "layouts") {
        set_probe_hide_layouts(true, true);
    } else {
        ProbeClass classes[96];
        const unsigned count = probe_classes(classes, 96);
        for (unsigned i = 0; i < count; ++i)
            if (b.found == classes[i].name)
                for (unsigned u = 0; u < classes[i].count; ++u)
                    if (set_unit_drawn(classes[i].units[u], false)) keep_hidden_while_widened(classes[i].units[u]);
    }
    char line[160];
    snprintf(line, sizeof line, "Black line probe: %s kept undrawn while the cutscene is widened (%s)", b.found.c_str(), how);
    log_line(line);
}

void run_black_line_probe(IDirect3DDevice9 *device, const State &state) {
    auto &b = blackLine;
    const bool busy = currentShot != Shot::None || requestedShot != Shot::None || tiles || encoding || preview.active || hudDelay;
    if (!cutscene_widened() || !state.frozen || busy) {
        if (b.stage == 2) { // interrupted: give the candidate back and start over next time
            probe_set(b.index, false);
            b.stage = 0;
        }
        if (!cutscene_widened()) b.appliedFound = false, b.stage = b.stage == 3 ? 3 : 0, b.wait = 0;
        return;
    }
    if (!b.found.empty()) { // found in an earlier cutscene: hide it again
        if (!b.appliedFound) {
            b.appliedFound = true;
            keep_found("found earlier");
        }
        return;
    }
    if (b.stage == 3) return;
    if (b.stage == 0) {
        if (++b.wait < 30) return; // let the widened frame settle
        b.stage = 1;
    }
    char line[200];
    if (b.stage == 1) {
        photo::Image image;
        if (FAILED(photo::read_frame(device, image, {nativeWidth, nativeHeight}))) return;
        if (!photo::find_black_band(image.pixels.data(), image.width, image.height, b.row, b.rows)) {
            log_line("Black line probe: no thin black line in the widened scene frame (before the colour preview)");
            b.stage = 3;
            return;
        }
        b.classCount = probe_classes(b.classes, 96);
        snprintf(line, sizeof line, "Black line probe: line at rows %u-%u, testing %u drawn unit classes and the screen layouts",
                 b.row, b.row + b.rows - 1, b.classCount);
        log_line(line);
        b.index = 0;
        probe_set(b.index, true);
        b.wait = 2;
        b.stage = 2;
        return;
    }
    if (b.wait) {
        --b.wait;
        return;
    }
    const bool present = probe_line_present(device);
    const char *name = b.index < b.classCount ? b.classes[b.index].name : "layouts";
    probe_set(b.index, false);
    if (!present) {
        b.found = name;
        snprintf(line, sizeof line, "Black line probe: the line goes away without %s", name);
        log_line(line);
        keep_found("found now");
        b.stage = 3;
        return;
    }
    if (++b.index > b.classCount) {
        log_line("Black line probe: no unit class or layout draws the line (it stays with each one left out)");
        b.stage = 3;
        return;
    }
    probe_set(b.index, true);
    b.wait = 2;
}

void before_present(IDirect3DDevice9 *device) {
    // Mod work at the engine's pre-Present; a frame of a photo in progress (shot, tiles or encoding) counts as capture.
    PERF_SCOPE(perf::enabled && (currentShot != Shot::None || requestedShot != Shot::None || tiles || encoding)
                   ? perf::parts.capture : perf::parts.beforePresent);
    photo::warm_grade(device); // the grade's shaders exist before it is first turned on
    const State state = snapshot();
    if (!nativeWidth || !nativeHeight) {
        const auto extent = photo::capture_extent(device);
        nativeWidth = extent.width;
        nativeHeight = extent.height;
    }
    ++presents;
    // The photo key (P by default, not while typing in the panel) and the pad's Back+RB take a photo
    // exactly like the shutter button.
    static bool held;
    shotKeys.next_frame();
    const bool down = key_down(shotKeys, captureKey);
    const bool typing = capturing() && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
    const bool pressed = !held && down && !typing && gameWindow && game_in_front();
    held = down;
    const bool previewDown = (key_down(shotKeys, previewKey) && !typing) || padPreviewHeld.load();
    heldPreview.store(previewDown && gameWindow && game_in_front() && preview_available(state));
    if ((pressed || (pendingShortcuts.fetch_and(~unsigned(Shutter)) & Shutter)) && requestedShot == Shot::None && currentShot == Shot::None)
        request_photo(state);
    run_black_line_probe(device, state);
    const bool rawProbe = currentShot == Shot::Stability;
    screenEffectsHeld = captureHud.load() || hudDelay || tiles || requestedShot == Shot::Quality || requestedShot == Shot::Png;
    filters::set_bloom_user(photo::bloom_user(grade, photo_active(state)));
    // Scene -> lens accumulation -> colour grade -> UI.
    const bool lensSampling = tiles && apertureSession && probe == Probe::None && !encoding;
    bool graded = false;
    if (!rawProbe && photo::grade_before_lens_sum(preview.active, lensSampling)) {
        preview_grade(device, state);
        graded = true;
    }
    lensCamera.store(state.camera);
    {
        static LARGE_INTEGER last{}, frequency{};
        LARGE_INTEGER now{};
        if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&now);
        const double ms = last.QuadPart ? 1000.0 * (now.QuadPart - last.QuadPart) / frequency.QuadPart : 0;
        if (ms > 1 && ms < 500) frameMs += (ms - frameMs) * .05;
        last = now;
    }
    if (focusRequested.exchange(false) && currentShot == Shot::None && requestedShot == Shot::None) requestedShot = Shot::Focus;
    Shot request = requestedShot;
    if (request == Shot::Png && current_dof_mode(state) == photo::DofMode::Aperture) {
        // Aperture blur needs several frozen renders; the quick shot stays a plain screen capture.
        if (state.frozen && state.camera) request = Shot::Quality;
        else log_line("Depth of field needs world freeze and the free or fixed camera; quick photo saved without it");
    }
    const Shot shot = currentShot != Shot::None ? currentShot : request;
    update_dof(state, shot);
    const bool invalidated = captureAbort.exchange(false);
    const bool gameplay = state.cameraReason == photo::Unavailable::None &&
                          (shot == Shot::Png || (state.frozen && state.camera)) && !invalidated;
    requestedShot = Shot::None;
    if (currentShot == Shot::Png && !firstFrame.pixels.empty()) {
        if (!gameplay) abort_capture(E_ABORT, "gameplay changed during encoding");
        else {
            publish_png(firstFrame, (aspect_label() + L"-tiles1x1-1s").c_str());
            clear_capture();
        }
        return;
    }
    if (encoding) {
        if (!gameplay) {
            abort_capture(E_ABORT, "gameplay changed during encoding");
        } else if (tiles->result.load() == E_PENDING) {
#ifdef PHOTO_MODE_DEVELOPER
            if (captureSettings.diagnostics) start_seam_lab();
            else
#endif
            retry_seam_once();
        } else if (tiles->result.load() != S_FALSE) {
            captureResult = tiles->result.load();
            report_stages();
            lastFallback = tiles->fallback.load();
            if (SUCCEEDED(captureResult)) {
                lastPhoto = tiles->file;
                lastPhotoTick = GetTickCount();
            }
            clear_capture();
        }
        return;
    }
    if (hudDelay && !gameplay) return clear_capture();
    const bool takingPhoto = currentShot == Shot::None && gameplay && !hudDelay &&
                             (request == Shot::Png || request == Shot::Quality);
    if (takingPhoto && preview.active && preview.samples) photo::show_accumulation(device);
    bool previewInterrupted = false;
    if (currentShot == Shot::None && request == Shot::None && !tiles) update_preview(device, state);
    else if (preview.active) {
        stop_preview("capture");
        previewInterrupted = true;
        // Keep the exposure the preview held so the stability check compares settled frames.
        filters::set_capture_lock(true, false);
    }
    if (!graded && !rawProbe && !lensSampling) preview_grade(device, state);
    // A quality photo renders without the HUD and adds it back from a native frame read here, with the HUD
    // on screen (a few frames later when the lens preview just stopped).
    if (takingPhoto) {
        save_capture_preview(device);
        captureEstimateMs = capture_estimate_ms(state);
    }
    if (request == Shot::Quality && currentShot == Shot::None && gameplay && !state.hudHidden) {
        if (previewInterrupted) hudDelay = 4;
        if (hudDelay && --hudDelay) {
            requestedShot = request;
            request = Shot::None;
        } else if (FAILED(read_scene(device, hudFrame))) {
            hudFrame = {};
            log_line("HUD frame readback failed; the photo is saved without the HUD");
        }
    }
    const auto action = photo::capture_frame(request != Shot::None, captureHud.load(), gameplay, !captureWarmup);
    if (captureWarmup) --captureWarmup;
    switch (action) {
        case photo::CaptureFrame::Idle: break;
        case photo::CaptureFrame::Arm:
            currentShot = request;
            // Let the renderer retire the command buffer queued before the HUD was hidden (and, after
            // the lens preview, the unshifted frame and motion blur settle).
            captureWarmup = photo::arm_warmup(previewInterrupted) + kEngineSettle;
            stageArm = GetTickCount64();
            stageTiles = stageEncode = 0;
            captureHidesHud.store(!photo::capture_draws_hud(state.hudHidden, request != Shot::Png)); // focus probes and quality renders run without it
            stillCapture.store(request == Shot::Quality);
            captureHud.store(true);
            holdPose.store(true);
            if (request == Shot::Png || request == Shot::Quality) play_shutter();

            captureResult = S_FALSE;
            lastFallback = photo::TileFallback::None;
            log_line(captureHidesHud.load() ? (state.hudHidden ? "Capture armed: HUD hidden (Show HUD is off)" :
                                                "Capture armed: rendering without the HUD, native HUD layer added afterwards") :
                                              "Capture armed: HUD kept as on screen");
            break;
        case photo::CaptureFrame::Read: {
            if (!rawProbe && FAILED(previousGradeResult)) {
                abort_capture(previousGradeResult, "requested color preview could not be rendered");
                break;
            }
#ifdef PHOTO_MODE_DEVELOPER
            if (lab.active) {
                photo::Image image;
                const auto hr = read_scene(device, image);
                if (FAILED(hr)) abort_capture(hr, "seam lab readback");
                else seam_lab_frame(image);
                break;
            }
#endif
            if (tiles && apertureSession && probe == Probe::None) {
                if (firstCamera != state.camera || firstView != state.view || memcmp(&firstPose, &state.pose, sizeof firstPose))
                    abort_capture(E_ABORT, "camera or pose changed during lens samples");
                else lens_capture_frame(device, state);
                break;
            }
            photo::Image image;
            const auto hr = read_scene(device, image);
            if (FAILED(hr)) {
                abort_capture(hr, "readback");
                break;
            }
            if (currentShot == Shot::Focus) {
                focus_frame(state, image);
                break;
            }
            if (currentShot == Shot::Png) {
                firstFrame = std::move(image); // Present the developing screen before encoding the quick PNG.
                break;
            }
            if (tiles) {
                if (same_capture_view(state, image)) capture_tile_frame(image);
                else abort_capture(E_ABORT, "camera, pose or dimensions changed");
                break;
            }
            if (firstFrame.pixels.empty()) {
                firstPose = state.pose;
                firstCamera = state.camera;
                firstView = state.view;
                firstFrame = std::move(image);
                break;
            }
            if (!same_capture_view(state, image)) {
                abort_capture(E_ABORT, "camera, pose or dimensions changed");
                break;
            }
            const unsigned count = image.width * image.height;
            const auto diff = photo::frame_difference(firstFrame.pixels.data(), image.pixels.data(), count);
            char line[180];
            if (verbose_log()) {
                snprintf(line, sizeof line, "Frozen two-frame probe (%s) %ux%u mean abs RGB %.4f changed %u/%u over12 %u max %u",
                         rawProbe ? "scene pixels" : "capture output",
                         image.width, image.height, diff.meanError, diff.changed, count, diff.large, diff.maximum);
                log_line(line);
            }
            captureNoise = diff;
            if (currentShot == Shot::Stability) {
                captureResult = S_OK;
                clear_capture();
                break;
            }

            apertureSession = current_dof_mode(state) == photo::DofMode::Aperture;
            fastLens = apertureSession && fast_lens_shot();
            const auto shotLayout = photo_layout(image.width, image.height, lens_shot_settings(apertureSession, fastLens).render_grid());
            if (!photo::layout_valid(shotLayout)) {
                abort_capture(E_OUTOFMEMORY, "output exceeds the 72 Mi-pixel streaming limit");
                break;
            }
            if ((shotLayout.count() > 1 || shotLayout.magnification() != 1 || captureSettings.samples > 1 || apertureSession) &&
                !photo::stable_for_aa(diff, count)) {
                // What moved and where (a local cell: an effect or overlay; every cell: the whole frame).
                const auto cells = photo::grid_errors(firstFrame.pixels.data(), image.pixels.data(), image.width, image.height);
                const bool noise = photo::frame_noise_only(diff, count, cells);
                char grid[340];
                int n = snprintf(grid, sizeof grid, "%s frozen scene: mean abs RGB %.3f over12 %u/%u max %u; by 4x4 region:",
                                 noise ? "Noisy (frame noise, capture continues)" : "Unstable", diff.meanError, diff.large, count, diff.maximum);
                for (unsigned i = 0; i < 16 && n < int(sizeof grid) - 8; ++i) n += snprintf(grid + n, sizeof grid - n, "%s%.2f", i % 4 ? " " : " | ", cells[i]);
                log_line(grid);
                if (!noise) {
                    abort_capture(E_ABORT, "frozen scene exceeded the stability threshold");
                    break;
                }
            }
            try {
                auto settings = lens_shot_settings(apertureSession, fastLens);
                if (apertureSession) {
                    runLens = fastLens;
                    foreignProjections.store(0);
                    // Lens samples replace the jitter samples and are averaged on the GPU (one readback per tile).
                    settings.samples = 1;
                    sessionSamples = shot_lens_samples(image.width, shotLayout, fastLens);
                    lensCount.store(sessionSamples);
                    lensFNumber.store(dof.fNumber);
                    lensBoost.store(dof.boost);
                    store_lens_bokeh(dof.bokeh);
                    lensFocus.store(dof.focus);
                    if (runLens && photo::sample_weighted(dof.bokeh)) {
                        const auto path = photo::lens_path(std::min(sessionSamples, photo::maxLensSamples), dof.bokeh);
                        for (size_t i = 0; i < path.size(); ++i) lensPath[i].store(path[i]);
                    }
                    char line[200];
                    if (verbose_log()) {
                        snprintf(line, sizeof line, "Depth of field aperture capture: samples=%u focus=%.1f f/%.2f x%.1f P00=%.4f "
                                 "background CoC=%.1f px grid=%u",
                                 sessionSamples, dof.focus, dof.fNumber, dof.boost, cameraP00.load(),
                                 lens_plan(unsigned(image.width * shotLayout.magnification())).coc, shotLayout.scale);
                        log_line(line);
                    }
                }
                tiles = std::make_shared<photo::TileCapture>(shotLayout, settings, aspect_label());
                tiles->effects = photo_effects();
            } catch (const std::bad_alloc &) {
                abort_capture(E_OUTOFMEMORY, "tile session allocation");
                break;
            }
            if (!tiles->ready()) {
                auto status = HRESULT_FROM_WIN32(tiles->failure);
                abort_capture(FAILED(status) ? status : E_FAIL, "temporary tile spool");
                break;
            }
            tiles->reference = std::move(firstFrame);
            if (!hudFrame.pixels.empty() && hudFrame.width == tiles->reference.width && hudFrame.height == tiles->reference.height) {
                // Changes above the frame noise (0.12.9: max 11) are the HUD.
                const unsigned kept = photo::hud_layer(hudFrame.pixels.data(), tiles->reference.pixels.data(),
                                                       hudFrame.width * hudFrame.height, 12, tiles->hudLayer);
                if (verbose_log()) {
                    snprintf(line, sizeof line, "HUD layer: %u pixels (%.2f%% of the frame)", kept,
                             100.0 * kept / (hudFrame.width * hudFrame.height));
                    log_line(line);
                }
            }
            hudFrame = {};
            probe = Probe::Identity;
            queue_native(2);
            break;
        }
        case photo::CaptureFrame::Cancel:
            abort_capture(E_ABORT, "gameplay or frozen camera unavailable");
            break;
    }
    if (rawProbe) preview_grade(device, state);
}

void game_frame() {
    gameThread.store(GetCurrentThreadId());
    const unsigned frame = ++gameFrames, run = sampleRun.load();
    if (run) jitterSample.store(frame % run);
    markNow.store(frame == markTick.load());
}

void jitter_projection(const void *camera, float *matrix, uintptr_t caller) {
    if (camera && camera == lensCamera.load() && std::isfinite(matrix[0]) && matrix[0] > 0 && matrix[5] > 0 &&
        std::isfinite(matrix[5])) {
        cameraP00.store(matrix[0]);
        cameraAspect.store(matrix[5] / matrix[0]);
    }
    const auto code = jitterCode.load();
    if (!code || camera != jitterCamera.load()) return;
    const auto selection = jitterTile.load();
    const auto &tileLayout = jitterLayout;
    const unsigned width = tileLayout.width, height = tileLayout.height;
    const unsigned index = selection & 255, samples = selection >> 8, sample = jitterSample.load();
    const bool flipY = extraFlipY.load();
    bool applied;
    if (lensActive.load()) {
        float shaped[16];
        std::copy(matrix, matrix + 16, shaped);
        photo::LensSample lens{};
        float focusW = lensFocus.load();
        if (focusProbe.load()) {
            const float baseline = photo::probe_baseline(matrix[0]);
            probeBaseline.store(baseline);
            probeP00.store(matrix[0]);
            lens.x = probeSign.load() * baseline;
            focusW = 0;
        } else {
            const float radius = photo::lens_radius(matrix[0], lensFNumber.load(), lensBoost.load());
            const unsigned count = std::clamp(lensCount.load(), 1u, photo::maxLensSamples);
            lens = photo::lens_sample(pathOn.load() ? lensPath[sample % count].load() : sample % count, std::max(lensCount.load(), 1u), radius, lens_bokeh());
        }
        applied = photo::aperture_projection(shaped, lens.x, lens.y, focusW) &&
                  photo::tile_projection(shaped, tileLayout, index, 0, 1, flipY);
        if (applied) {
            photo::pixel_jitter(shaped, lens.jitterX, lens.jitterY, width, height);
            if (markNow.load())
                for (unsigned row = 0; row < 4; ++row) shaped[row * 4] += shaped[row * 4 + 3]; // half a picture aside
            std::copy(shaped, shaped + 16, matrix);
        }
    } else applied = photo::tile_projection(matrix, tileLayout, index, sample, samples, flipY);
    if (applied && extraShiftY.load() != 0)
        for (unsigned row = 0; row < 4; ++row) matrix[row * 4 + 1] += 2.f * extraShiftY.load() / height * matrix[row * 4 + 3];
    if (applied) {
        ++projectionConsumers[0]; // RE Revelations: every consumer reads the camera's projection getter
        jitterCaller.store(caller);
        ++jitterHits;
        if (gameThread.load() != GetCurrentThreadId()) ++foreignProjections;
    }
}

bool capture_skips_motion_blur() {
    if (!jitterCode.load()) return false;
    if (skipBlur.load()) {
        ++blurSkipped;
        return true;
    }
    ++blurDrawn;
    return false;
}
}
