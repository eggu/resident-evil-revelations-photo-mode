#include "panel_internal.h"
#include "tracking.h"

// Depth of field: mode, lens plan, native override and the frozen progressive preview.
namespace panel {
bool photo_active(const State &state) {
    return state.view != photo::View::Native || state.frozen || state.hudHidden;
}

// Background (infinity) blur circle on an output `width` pixels wide decides the lens samples.
LensPlan lens_plan(unsigned width) {
    const float p00 = cameraP00.load() ? cameraP00.load() : 1.f;
    const float radius = photo::lens_radius(p00, dof.fNumber, dof.boost);
    const float coc = photo::coc_pixels(radius, p00, width, dof.focus, 0);
    return {photo::focal_length_35mm(p00), radius, coc,
            std::min(photo::photo_lens_samples(coc, dof.bokeh, captureSettings.lensHighQuality), photo::accumulation_sample_limit())};
}

unsigned shot_lens_samples(unsigned width, const photo::TileLayout &shot, bool fast) {
    const unsigned samples = lens_plan(unsigned(width * shot.magnification())).samples;
    return fast && captureSettings.lens_replaces_downsample() ? std::max(samples, photo::lensAntialiasSamples) : samples;
}

photo::LensWeights lens_weights(unsigned index, unsigned count, const photo::BokehSettings &bokeh, const photo::TileWindow &window,
                                const photo::TileWindow &frame) {
    photo::LensWeights weights;
    count = std::max(count, 1u);
    const auto sample = photo::lens_sample(index % count, count, 1, bokeh);
    weights.fringeSide = bokeh.fringe > 0 ? 1.f : bokeh.fringe < 0 ? -1.f : 0.f, weights.fringeLimit = photo::fringe_limit(bokeh.fringe);
    weights.lensX = sample.ux, weights.lensY = sample.uy, weights.reach = photo::swirl_reach(bokeh.swirl), weights.swirl = std::clamp(bokeh.swirl, 0.f, 1.f);
    weights.highlight = photo::highlight_strength(bokeh.highlight);
    weights.catEye = photo::Bokeh(bokeh.shape) == photo::Bokeh::CatEye ? 1.f : 0.f;
    weights.karis = photo::Bokeh(bokeh.shape) == photo::Bokeh::Circle && weights.highlight == 0 ? 1.f : 0.f;
    weights.window[0] = window.x, weights.window[1] = window.y, weights.window[2] = window.w, weights.window[3] = window.h;
    weights.frame[0] = frame.x, weights.frame[1] = frame.y, weights.frame[2] = frame.w, weights.frame[3] = frame.h;
    weights.aspect = nativeHeight && frame.h > 0 ? float(nativeWidth) * frame.w / (float(nativeHeight) * frame.h) : 1.f;
    return weights;
}

photo::DofMode current_dof_mode(const State &state) {
    return photo::dof_mode(dof, photo_active(state), filters::native_dof().ready);
}

// The Preview button (panel open) or the preview key / pad (panel open or closed) is held.
bool half_preview() {
    return ((halfShutter && capturing()) || heldPreview.load()) && game_in_front();
}

bool preview_available(const State &state) {
    return state.cameraReason == photo::Unavailable::None &&
           !(current_dof_mode(state) == photo::DofMode::Aperture && (!state.frozen || !state.camera));
}

void update_dof(const State &state, Shot shot) {
    if (dof.enabled && !photo_active(state)) {
        dof.enabled = false;
        pickArmed.store(false);
        log_line("Depth of field OFF (photo features off)");
    }
    // The engine's uDOFFilter units stay in the unit list after cutscenes with their draw bit
    // cleared; while depth of field is on they are drawn again, and restored afterwards.
    static bool unitsWanted;
    static DWORD unitRetry;
    const DWORD now = GetTickCount();
    const bool wantUnits = current_dof_mode(state) == photo::DofMode::Native;
    if (wantUnits != unitsWanted || (wantUnits && !filters::native_dof().ready && now - unitRetry >= 2000)) {
        set_native_dof_units(wantUnits);
        unitsWanted = wantUnits;
        unitRetry = now;
    }
    // Lock-On: the focus follows the chosen character's head or body joint.
    if (dof.enabled && photo::FocusMode(dof.focusMode) == photo::FocusMode::Track && state.camera) {
        const auto point = photo::TrackPoint(dof.trackPoint);
        const bool partner = point == photo::TrackPoint::PartnerEyes || point == photo::TrackPoint::PartnerBody;
        const bool eyes = point == photo::TrackPoint::SelfEyes || point == photo::TrackPoint::PartnerEyes;
        float world[3];
        trackingFound = character_point(partner, eyes, world);
        if (trackingFound) {
            const float poseDepth = photo::view_depth(state.pose, {world[0], world[1], world[2]});
            float viewDepth = 0;
            const bool rendered = rendered_view_depth(world, viewDepth);
            static DWORD lastTrackLog;
            if (verbose_log() && now - lastTrackLog >= 3000) {
                lastTrackLog = now;
                char line[200];
                snprintf(line, sizeof line, "Lock-On focus: point %.1f %.1f %.1f, pose depth %.1f, rendered view depth %.1f%s",
                         world[0], world[1], world[2], poseDepth, viewDepth, rendered ? "" : " (no view yet)");
                log_line(line);
            }
            const float depth = std::clamp(rendered ? viewDepth : poseDepth, photo::minFocus, photo::maxFocus);
            if (photo::focus_changed(dof.focus, depth)) dof.focus = depth;
        }
    }
    const auto mode = current_dof_mode(state);
    static photo::DofSettings observed;
    if (dof.enabled != observed.enabled || dof.focus != observed.focus || dof.fNumber != observed.fNumber ||
        dof.boost != observed.boost || dof.bokeh != observed.bokeh) {
        observed = dof;
        dofEditedAt = now;
    }
    const bool half = half_preview();
    const bool editing = dofSliderActive && capturing();
    if (half || (!editing && now - dofEditedAt >= DWORD(layout.dofDelayMs))) previewDof = dof;
    const bool takingPhoto = shot == Shot::Quality || shot == Shot::Png;
    // The engine filter is real time: its blur always uses the photo values (live preview is for lens samples).
    const bool showLive = previewDof.enabled;
    filters::set_dof_override(mode == photo::DofMode::Native && (takingPhoto || (shot == Shot::None && showLive)),
                              takingPhoto ? dof : previewDof, cameraP00.load());
    if (dof.enabled && now - lastDofReport >= 2000) {
        filters::report_native_dof(mode == photo::DofMode::Native ? "native preview" : "aperture capture only");
        lastDofReport = now;
    }
}

void stop_preview(const char *reason) {
    if (!preview.active) return;
    preview.active = false;
    jitterCode.store(0);
    lensActive.store(false);
    skipBlur.store(false);
    filters::set_capture_lock(false, false);
    char line[120];
    snprintf(line, sizeof line, "Depth of field preview stopped (%s) after %u/%u samples", reason, preview.samples, preview.target);
    log_line(line);
}

// Frozen aperture preview: one lens sample per frame summed on the GPU and shown in place of the
// frame, so the blur sharpens progressively. Any change of pose or lens restarts it; while the
// camera moves the plain view is shown.
void update_preview(IDirect3DDevice9 *device, const State &state) {
    PERF_SCOPE(perf::parts.lens);
    const bool available = dof.enabled && state.frozen && state.camera && nativeWidth && nativeHeight && !pickArmed.load();
    if (!available) return stop_preview("conditions");
    const DWORD now = GetTickCount();
    const bool half = half_preview();
    const bool moved = memcmp(&preview.pose, &state.pose, sizeof preview.pose) != 0;
    if (moved) {
        preview.pose = state.pose;
        preview.changed = now;
        if (photo::FocusMode(dof.focusMode) == photo::FocusMode::AutoOnce) afPending = true;
        stop_preview("camera moved");
    }
    const DWORD delay = half ? 0 : DWORD(layout.dofDelayMs);
    if (afPending && !(dofSliderActive && capturing()) && now - preview.changed >= delay) {
        afPending = false;
        const auto frame = photo::frame_rect(nativeWidth, nativeHeight, photo::Aspect(layout.aspect), layout.frameOffset / 100.f);
        focusX.store((frame.x + frame.w * .5f) / nativeWidth);
        focusY.store((frame.y + frame.h * .5f) / nativeHeight);
        focusRequested.store(true);
        return;
    }
    if (current_dof_mode(state) != photo::DofMode::Aperture || !previewDof.enabled || (!layout.liveDof && !half))
        return stop_preview("conditions");
    const float p00 = cameraP00.load() ? cameraP00.load() : 1.f;
    const unsigned width = half ? unsigned(nativeWidth * photo_layout(nativeWidth, nativeHeight, lens_shot_settings(true, captureSettings.lensMode != photo::TileSettings::Tiles).render_grid()).magnification()) : nativeWidth;
    const float radius = photo::lens_radius(p00, previewDof.fNumber, previewDof.boost);
    const unsigned samples = std::min(photo::bokeh_samples(photo::lens_samples_for(photo::coc_pixels(radius, p00, width, previewDof.focus, 0)),
                                                           previewDof.bokeh), photo::accumulation_sample_limit());
    const unsigned target = half ? samples : std::min(samples, 96u);
    if (preview.focus != previewDof.focus || preview.fNumber != previewDof.fNumber ||
        preview.boost != previewDof.boost || preview.bokeh != previewDof.bokeh || preview.target != target) {
        preview.focus = previewDof.focus;
        preview.fNumber = previewDof.fNumber;
        preview.boost = previewDof.boost;
        preview.bokeh = previewDof.bokeh;
        preview.target = target;
        stop_preview("lens changed");
    }
    if (now - preview.changed < delay) return;
    if (!preview.active) {
        preview.active = true;
        preview.discard = 2;
        preview.samples = 0;
        lensCount.store(preview.target);
        lensFNumber.store(previewDof.fNumber);
        lensBoost.store(previewDof.boost);
        store_lens_bokeh(previewDof.bokeh);
        lensFocus.store(previewDof.focus);
        filters::set_capture_lock(true, false);
        skipBlur.store(true);
        lensActive.store(true);
        jitterCamera.store(state.camera);
        jitterSample.store(0);
        jitterLayout = photo::grid_layout(nativeWidth, nativeHeight, 1);
        jitterTile.store(0 | 1u << 8);
        jitterCode.store(1u << 28);
        return;
    }
    if (preview.discard) --preview.discard;
    else if (preview.samples < preview.target) {
        const HRESULT added = photo::accumulate_back_buffer(device, preview.samples == 0,
                                                            lens_weights(preview.samples, preview.target, previewDof.bokeh, {0, 0, 1, 1},
                                                                         photo::photo_frame(photo_layout(nativeWidth, nativeHeight, 1))));
        if (FAILED(added)) {
            char line[100];
            snprintf(line, sizeof line, "Depth of field preview accumulation failed HRESULT=0x%08lx", static_cast<unsigned long>(added));
            log_line(line);
            dof.enabled = false;
            return stop_preview("GPU error");
        }
        ++preview.samples;
        // The swirl, fringe and cat eye weights belong to one lens position: skip the frames that may still show the
        // previous one (the capture does the same with its warm-up). RE Revelations applies the projection at its camera
        // tick, kEngineSettle frames later than RE5. Plain bokeh averages the same either way.
        if (photo::sample_weighted(previewDof.bokeh))
            preview.discard = 1 + kEngineSettle;
    }
    // The next frame renders the next lens position; after the target the last one is kept.
    jitterSample.store(std::min(preview.samples, preview.target - 1));
    if (preview.samples) photo::show_accumulation(device);
}
}
