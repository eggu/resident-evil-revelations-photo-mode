#include "../src/modes.h"
#include <cstdio>
#include <cstdlib>

static void check(bool passed, const char *name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(1);
    }
    std::printf("PASS %s\n", name);
}

int main() {
    using namespace photo;
    using C = CameraCommand;
    check(camera_command(View::Native, C::Free) == View::Free && captures_input(View::Free),
          "free camera takes input");
    check(camera_command(View::Free, C::Free) == View::Fixed && !captures_input(View::Fixed),
          "turning the free camera off keeps its framing as the fixed camera");
    check(camera_command(View::Free, C::Fixed) == View::Fixed && camera_command(View::Fixed, C::Free) == View::Free,
          "free and fixed switch both ways with the same pose");
    check(camera_command(View::Fixed, C::Fixed) == View::Native && camera_command(View::Free, C::Release) == View::Native &&
          camera_command(View::Fixed, C::Release) == View::Native, "only release (or unchecking fixed) returns to the game camera");
    check(camera_command(View::Native, C::Cycle) == View::Free && camera_command(View::Free, C::Cycle) == View::Fixed &&
          camera_command(View::Fixed, C::Cycle) == View::Free, "the cycle key toggles free and fixed and never releases");
    check(camera_command(View::Native, C::RightDrag) == View::Free && camera_command(View::Fixed, C::RightDrag) == View::Free &&
          camera_command(View::Free, C::RightDrag) == View::Free, "a right drag outside the panel enters the free camera from the current pose");
    check(camera_command(View::Free, C::FocusLost) == View::Fixed && camera_command(View::Fixed, C::FocusLost) == View::Fixed &&
          camera_command(View::Native, C::FocusLost) == View::Native, "losing focus keeps the framing");
    check(camera_command_for(true, true, true, false, true) == C::Release && camera_command_for(false, false, false, false, true) == C::RightDrag &&
          camera_command_for(false, false, false, false, false) == C::None, "release wins over the other camera inputs");
    check(accepts_gameplay_pose(true, true, 0) &&
          accepts_gameplay_pose(true, true, nativePauseSimulation | sceneTransition),
          "normal camera eligibility is independent of simulation and transient scene flags");
    check(!accepts_gameplay_pose(false, true, 0) && !accepts_gameplay_pose(true, false, 0) &&
          !accepts_gameplay_pose(true, true, nativePauseMenu),
          "normal camera still requires QFPS, a local pawn and a closed pause menu");
    check(local_camera_pawn(1, 0, 1, 0, 1, 0, -1),
          "the only controller player is eligible regardless of the keyboard or save slot");
    check(local_camera_pawn(1, 0, 3, 0xff, 1, 3, -1),
          "the keyboard assignment supports a different network and manager slot");
    check(local_camera_pawn(1, 0, 1, 1, 2, 0, 1) &&
          !local_camera_pawn(1, 0, 1, 1, 2, 0, 0),
          "multiple local pawns must match an active input route");
    check(!local_camera_pawn(1, 1, 1, 0xff, 1, 1, 0) &&
          !local_camera_pawn(1, 2, 1, 0, 1, 1, 0) &&
          !local_camera_pawn(-1, 0, 1, 0, 1, 1, 0),
          "an AI, network or unmanaged pawn cannot acquire the camera");

    check(can_freeze(true, true, 0) && can_freeze(true, true, 0x8), "freeze accepts live solo gameplay");
    check(!can_freeze(false, true, 0) && !can_freeze(true, false, 0), "freeze rejects stale gameplay and co-op");
    check(!can_freeze(true, true, nativePauseMenu) && !can_freeze(true, true, nativePauseSimulation),
          "freeze leaves the native pause state alone");
    check(update_freeze(true, false, false, true, 0, 0),
          "a frozen world stays frozen after camera ticks stop");
    check(!update_freeze(true, false, false, true, nativePauseMenu, 0),
          "native pause releases a frozen world");
    check(!update_freeze(true, false, false, true, 0, loading) &&
          !update_freeze(true, false, false, true, 0x10000000, 0) &&
          !update_freeze(true, false, true, false, 0, 0),
          "loading, cutscenes and loss of solo gameplay release a frozen world");
    check(!update_freeze(true, true, false, true, 0, 0) &&
          !update_freeze(false, true, false, true, 0, 0) &&
          update_freeze(false, true, true, true, 0, 0),
          "the toggle releases a frozen world and starts only in recent gameplay");
    check((photoWorldStop | cameraStop | hudStop) == nativeWorldStop &&
          !(photoWorldStop & (cameraStop | hudStop)), "freeze preserves camera and HUD updates");
    check(world_stop_mask(0xffe0a000, true) == 0xfbe0a000,
          "clear an already-set native camera stop while retaining the entire world stop");
    check(world_stop_mask(0xffe0a000, false) == 0xffe0a000 &&
          world_stop_mask(0, true) == photoWorldStop,
          "keep the native mask outside freeze and apply gameplay stops during freeze");

    check(hud_layout("id\\cockpit\\cp_life_360") && hud_layout("id/cockpit/ACT_BTN_360"),
          "hide health and action prompts");
    check(hud_layout("id\\jpn\\cockpit\\cp_save_360"), "hide the native saving indicator");
    check(hud_layout("id\\cockpit\\cp_map_360"), "hide the minimap frame and markers");
    check(!hud_layout("id\\cockpit\\cp_load_360") && !hud_layout("id\\slot\\cp_bukislot") && !hud_layout("id\\menu\\cp_pause"),
          "preserve loading and menus");
    using Reason = Unavailable;
    check(unavailable(Reason::Signature, true, false, true, 0, 0) == Reason::Signature &&
          unavailable(Reason::Hooks, true, false, true, 0, 0) == Reason::Hooks,
          "compatibility and hook failures take precedence");
    check(unavailable(Reason::None, false, false, true, nativePauseMenu, 0) == Reason::PauseMenu &&
          unavailable(Reason::None, false, false, true, 0, 0) == Reason::NoCamera,
          "distinguish native pause from an unavailable camera");
    check(unavailable(Reason::None, true, true, false, 0, 0) == Reason::SoloOnly &&
          unavailable(Reason::None, true, false, false, 0, 0) == Reason::None,
          "solo restrictions apply to world freeze only");
    check(unavailable(Reason::None, true, true, true, 0, loading) == Reason::Scene &&
          unavailable(Reason::None, true, true, true, sceneTransition, 0) == Reason::Scene &&
          unavailable(Reason::None, true, true, true, 0, 0) == Reason::None,
          "world freeze reasons match loading and scene gates");
    check(chord_edge(0, 0x1000, true) == 0x1000 &&
          chord_edge(0x1000, 0x1000, true) == 0 &&
          chord_edge(0, 0x1000, false) == 0, "controller chords toggle once and respect input scope");
    using End = SessionEnd;
    check(session_end(0, 0, true, false, true, true, false, true) == End::Shutdown &&
          session_end(0, loading, false, false, true, true, false, true) == End::Loading,
          "shutdown and loading end the photo session immediately");
    check(session_end(0x10000, 0, false, false, true, true, false, true) == End::Transition &&
          session_end(0x4000, 0, false, false, true, true, false, true) == End::Transition &&
          session_end(0x08000000, 0, false, false, true, true, false, true) == End::Transition,
          "title return, restart, and events clear the photo session");
    // 0.22.15 cutscene probe: in-engine cutscenes run with status 10000002 / 90000006 on one uMotionCamera.
    check(session_end(0x10000002, 0, false, false, true, true, false, true) == End::None &&
          session_end(0x90000006, 0, false, false, true, true, false, true) == End::None &&
          session_end(0x10000400, 0, false, false, true, true, false, true) == End::Transition,
          "a cutscene keeps the photo camera; other transition bits still end it");
    check(cutscene_changed(0x00000000, 0x10000001) && cutscene_changed(0x10000800, 0x00000800) &&
          !cutscene_changed(0x10000002, 0x90000006),
          "entering or leaving a cutscene ends the session once, at the boundary");
    check(!can_freeze(true, true, 0x10000002) && can_freeze(true, true, 0x10000002, true) &&
          !can_freeze(true, true, 0x10000400, true) &&
          update_freeze(false, true, true, true, 0x90000006, 0, true) &&
          !update_freeze(false, true, true, true, 0x90000006, 0),
          "a cutscene freezes only with [Debug] CutsceneFreeze");
    check(unavailable(Reason::None, true, false, true, 0x10000002, 0) == Reason::None &&
          unavailable(Reason::None, true, true, true, 0x10000002, 0) == Reason::Scene &&
          unavailable(Reason::None, true, true, true, 0x10000002, 0, true) == Reason::None,
          "the photo camera is available in cutscenes; the freeze only with the debug option");
    check(session_end(0, 0, false, true, true, true, false, true) == End::CameraChanged &&
          session_end(0, 0, false, false, false, true, false, true) == End::PawnDied,
          "pawn or camera replacement and pawn death clear the photo session");
    check(session_end(0, 0, false, false, true, false, false, true) == End::CameraLost &&
          session_end(0, 0, false, false, true, false, true, true) == End::None &&
          session_end(0, 0, false, false, true, false, true, false) == End::CameraLost,
          "freeze tolerates a stale tick only while the local camera remains valid");
    check(hud_drawn(false, false) && !hud_drawn(true, false) && !hud_drawn(false, true),
          "the HUD is drawn unless hidden, and never into photos");
    check(cockpit_visible_for_draw(true, false, true) && !cockpit_visible_for_draw(true, true, false) &&
          cockpit_visible_for_draw(false, true, false), "a frozen world keeps the HUD it showed before the freeze");
    check(!hud_hidden(true, false, false, false) && hud_hidden(true, true, false, false) &&
          !hud_hidden(true, true, false, true), "world freeze hides HUD unless Show HUD is enabled");
    check(hud_hidden(true, false, true, true) && !hud_hidden(true, false, false, true) &&
          !hud_hidden(false, true, true, false), "live HUD visibility is independent of the frozen preference");
    CockpitLatch latch;
    latch.unfrozen(0x100, true, 1000);   // your cockpit, visible
    latch.unfrozen(0x200, false, 1000);  // the partner's cockpit, hidden
    latch.unfrozen(0x100, false, 1016);  // a one-frame drop just before the freeze
    check(latch.frozen(0x100, false, true) && !latch.frozen(0x200, false, false),
          "each cockpit keeps its own pre-freeze visibility, also across a one-frame drop");
    latch.unfrozen(0x100, false, 2000);
    check(!latch.frozen(0x100, false, true), "a cockpit hidden by the game (cutscene, menu) stays hidden through the freeze");
    CockpitLatch pulse;
    pulse.unfrozen(0x100, false, 1000);
    pulse.unfrozen(0x200, false, 1000);
    check(pulse.frozen(0x100, false, true) && !pulse.frozen(0x200, false, false),
          "if the byte never reads visible while drawn, only the local player's HUD is shown");
    check(hud_unit_name("uCockpit") && hud_unit_name("uGUILayout") && !hud_unit_name("uEm10") && !hud_unit_name("uModel"),
          "HUD units are recognised by name, world units are not");
    check(hud_line_to_keep(22, true) == 0x400000 && hud_line_to_keep(22, false) == 0 && hud_line_to_keep(-1, true) == 0 &&
          hud_line_to_keep(26, true) == 0, "only a line with HUD units alone keeps running during the freeze");
    const auto masks = freeze_masks(0x400000);
    check(!(masks.orMask & 0x400000) && !(masks.andMask & 0x400000) && !(masks.andMask & cameraStop) &&
          (masks.orMask & 0x00200000) && freeze_masks(0).orMask == (photoWorldStop | sceneryStop) &&
          freeze_masks(0, true).orMask == (photoWorldStop | sceneryStop | chainEffectStop) && freeze_masks(0).andMask == ~cameraStop,
          "the HUD line is left out of the freeze while every other world line still stops");
    {
        // The units on the cockpit's line 27 in the 0.12.6 log (story mode, solo).
        const char *line27[] = {"uIdCockpit00", "uIdScope00", "uIdWpSlot00", "uIdSubScreen00", "uIdMap00", "uIdCockpit00",
                                "uIdScope00", "uIdWpSlot00", "uIdSubScreen00", "uIdMap00", "uIdMerce00"};
        bool allHud = true;
        for (const char *name : line27) allHud &= hud_unit_name(name);
        check(allHud && hud_line_to_keep(27, allHud) == 0x08000000, "the interface line 27 (uId* units) keeps running in a freeze");
        check(!hud_line_to_keep(27, allHud, true), "in The Mercenaries the interface line freezes (its timer stays still)");
        bool mixed = true;
        for (const char *name : {"uIdCockpit00", "uEm10", "uPl00"}) mixed &= hud_unit_name(name);
        check(!mixed && !hud_unit_name("uCoord") && !hud_unit_name("uPlChris"), "a line with world units still freezes");
    }
    {
        bool all = true;
        for (const char *name : {"uIdCockpit00", "uIdScope00", "uIdWpSlot00", "uIdSubScreen00", "uIdMap00", "uIdMerce00"})
            all &= hud_hidden_unit(name);
        check(all && !hud_hidden_unit("uEm10") && !hud_hidden_unit("uPl00") && !hud_hidden_unit("uModel"),
              "Hide HUD covers every interface unit (minimap, weapon slots, sub screen, scope, Mercenaries) and no world unit");
    }
    check(cockpit_visibility_stop(0xf3e0a000, true, 0xf1e02000) == 0xf3e02000 &&
          cockpit_visibility_stop(0xf3e0a000, true, 0x8000) == 0xf3e0a000,
          "the photo freeze alone does not hide the cockpit; a line 15 stop from before the freeze still does");
    check(cockpit_visibility_stop(0xffe0a000, false, 0) == 0xffe0a000, "outside the photo freeze the stop is untouched");
    {
        unsigned run = 0;
        bool shown = true;
        shown = debounced_visible(true, shown, false, run);
        const bool blink = shown;
        shown = debounced_visible(true, shown, true, run);
        check(blink && shown && run == 0, "a one-frame hide during the photo freeze does not blink the HUD");
        for (int i = 0; i < 3; ++i) shown = debounced_visible(true, shown, false, run);
        check(!shown && !debounced_visible(true, shown, false, run), "a lasting hide during the freeze still hides the HUD");
        run = 0;
        check(!debounced_visible(false, true, false, run), "outside the freeze the game's hide applies at once");
    }
    {
        using namespace pad;
        const auto single = [](unsigned v) { return v && !(v & (v - 1)); };
        // One mapping: every bare button acts alone in the free camera and with Back in every camera; the LB layer
        // acts with LB (free camera) and Back+LB (every camera).
        unsigned seen = 0;
        for (const auto &e : bare) {
            check(single(e.action) && !(seen & e.action), "each bare button has its own action");
            seen |= e.action;
            check(pad_actions(0, e.button, true, true) == e.action, "a bare button acts alone in the free camera");
            check(pad_actions(back, uint16_t(back | e.button), true, true) == e.action &&
                  pad_actions(back, uint16_t(back | e.button), true, false) == e.action,
                  "Back + the same button acts in every camera");
            check(pad_actions(0, e.button, true, false) == 0, "outside the free camera bare buttons stay the game's");
            check(!(e.button & movement) && e.button != lb && e.button != rb, "bare actions leave movement, LB and RB free");
        }
        for (const auto &e : layer) {
            check(single(e.action) && !(seen & e.action), "each LB-layer button has its own action, none shared with the bare layer");
            seen |= e.action;
            check(pad_actions(lb, uint16_t(lb | e.button), true, true) == e.action, "LB + button acts in the free camera");
            check(pad_actions(back | lb, uint16_t(back | lb | e.button), true, false) == e.action &&
                  pad_actions(back | lb, uint16_t(back | lb | e.button), true, true) == e.action,
                  "Back + LB + the same button acts in every camera");
            check(pad_actions(lb, uint16_t(lb | e.button), true, false) == 0, "LB alone stays the game's outside the free camera");
        }
        for (uint16_t m : {up, down, left, right, lt, rt, l3})
            check(pad_actions(0, m, true, true) == 0 && pad_actions(back, uint16_t(back | m), true, true) == 0,
                  "free camera movement (d-pad, triggers, L3) never acts without LB");
        check(pad_actions(lb, lb | l3, true, true) == PadCameraSave && pad_actions(back | lb, back | lb | l3, true, false) == PadCameraSave &&
              pad_actions(0, l3, true, true) == 0, "LB+L3 (Back+LB+L3) saves the camera; L3 alone stays fast movement");
        check(pad_actions(back, a, true, true) == 0 && pad_actions(back | a, back | a, true, true) == 0,
              "releasing Back over a held button and holding a chord fire nothing");
        check(pad_actions(0, a, false, true) == 0, "no pad actions without the pad");
        check(pad_rise(up) == 1 && pad_rise(down) == -1 && pad_roll(right) == 1 && pad_roll(left) == -1 && pad_rise(up | down) == 0,
              "d-pad up/down rise and fall, left/right roll");
        check(pad_preview(rb, true, true) && pad_preview(back | rb, true, false) && !pad_preview(rb, true, false) &&
              !pad_preview(lb | rb, true, true) && !pad_preview(back | lb | rb, true, false) && !pad_preview(back | rb, false, true),
              "preview is held with RB (Back+RB), not in the LB layer (lighting lock)");
        check(with_triggers(back | lt | rt, 0, 31) == (back | rt) && with_triggers(0, 31, 30) == lt,
              "the triggers count as pressed past the XInput threshold and overwrite stray bits");
        check(pad_chord_active(false, back | rb, pad_preview(back | rb, true, false)) &&
              pad_chord_active(false, back | lb, pad_layer_held(back | lb)) && !pad_layer_held(lb),
              "a held Back+RB preview and a held Back+LB keep the game's pad locked");
    }
    check(photo::pad_map_only(false, photo::pad::back) &&
          !photo::pad_chord_active(false, photo::pad::back, 0),
          "standalone Back stays available to the native map");
    check(photo::pad_chord_active(false, photo::pad::back | photo::pad::x, photo::PadFreeze) &&
          photo::pad_chord_active(true, photo::pad::back, 0) &&
          !photo::pad_map_only(true, photo::pad::back) && !photo::pad_chord_active(true, 0, 0),
          "a photo chord stays consumed until Back is released");
    check(local_boat_input(1, 1, 255, 0, 1, 0, false) &&
          !local_boat_input(0, 0, 255, 0, 1, 0, false),
          "Sheva's keyboard route admits her but never the unassigned Chris slot");
    check(local_boat_input(1, 1, 255, 1, 1, 0, true) &&
          !local_boat_input(1, 1, 255, 1, 1, 0, false) &&
          local_boat_input(0, 0, 0, 0, 1, 0, false),
          "a verified rider can keep control and an independently assigned active pad is eligible");
    // 0.21.7 log: Sheva (slot 1, keyboard=1, pad 255, configured owner 0) sits at 8099674 with action 00ff2518,
    // status 00000000, every controller rejected (valid=0). The 5-3 opening event (status 00000420) stays blocked.
    check(joke_chair_ride(12, 0x00ff2518) && local_boat_input(1, 1, 255, 0, 1, 0, false) &&
          !joke_chair_ride(12, 0x00fbc4dc) && !joke_chair_ride(12, 0x01043fe8) && !joke_chair_ride(5, 0x00ff2518),
          "the 5-3 joke chair action is a local ride; its approach, normal actions and other chapters are not");
    check(!can_freeze(true, true, 0x420) && unavailable(Reason::None, true, true, true, 0x420, 0x00200000) == Reason::Scene &&
          session_end(0x420, 0x00200000, false, false, true, true, false, true) == SessionEnd::Transition,
          "the 5-3 opening event with status 0x400 stays blocked");
    check(camera_handoff(true, true, true, true) && !camera_handoff(false, true, true, true) &&
          !camera_handoff(true, false, true, true) && !camera_handoff(true, true, false, true) &&
          !camera_handoff(true, true, true, false),
          "world freeze and photo framing follow a primary viewport switch for the same local player");
    {
        PanelAuto s;
        auto r = panel_auto(true, true, true, false, View::Native, s);
        check(r.freeze && r.free && !r.release, "opening the panel freezes the world and starts the free camera");
        r = panel_auto(false, true, true, true, View::Free, s);
        check(r.freeze && r.release && !r.free && !s.froze && !s.freed, "closing the panel undoes both");
        r = panel_auto(true, true, true, true, View::Fixed, s);
        check(!r.freeze && !r.free, "an existing freeze or photo camera is left alone on open");
        r = panel_auto(false, true, true, true, View::Fixed, s);
        check(!r.freeze && !r.release, "and is kept on close");
        panel_auto(true, true, false, false, View::Native, s);
        r = panel_auto(false, true, false, false, View::Native, s);
        check(!r.freeze && !r.release, "a world unfrozen by hand while open is not toggled back on close");
        r = panel_auto(true, false, false, false, View::Native, s);
        check(!r.freeze && !r.free && !r.release, "both options off change nothing");
    }
    {
        using H = HoldStep;
        check(cutscene_hold_step(false, true, true, 4, 0) == H::Start && cutscene_hold_step(false, true, true, 0xa, 0) == H::None &&
              cutscene_hold_step(false, false, true, 4, 0) == H::None,
              "a cutscene freeze pauses the event stream only while it plays");
        check(cutscene_hold_step(true, true, true, 5, 0) == H::Keep && cutscene_hold_step(true, true, true, 6, 0) == H::Keep,
              "the event time is held while frozen");
        check(cutscene_hold_step(true, false, true, 6, 0) == H::Resume && cutscene_hold_step(true, false, true, 5, 100) == H::Wait &&
              cutscene_hold_step(true, false, true, 5, 2500) == H::Drop && cutscene_hold_step(true, false, true, 4, 0) == H::Drop,
              "unfreezing resumes a paused stream, waits for one still pausing, and gives up after 2 s");
        check(cutscene_hold_step(true, true, false, 0, 0) == H::Drop && cutscene_hold_step(false, true, false, 0, 0) == H::None,
              "a cutscene that ended or was skipped drops the hold");
    }
    check(cutscene_seek(100, 30, 500) == 130 && cutscene_seek(10, -30, 500) == 0 && cutscene_seek(490, 30, 500) == 500 &&
              cutscene_seek(100, 30, 0) == 130,
          "cutscene seeking stays inside the scene (an unknown length leaves the end open)");
    check(cutscene_time(0) == 0 && cutscene_time(45) == 1.5f, "cutscene frames run at 30 per second");
    check(cutscene_audio(true, 1) == CutsceneAudio::Pause && cutscene_audio(false, .5f) == CutsceneAudio::Pause &&
              cutscene_audio(false, 1) == CutsceneAudio::Play,
          "the voices stop while the cutscene is frozen or slowed");
    std::puts("86 checks passed");
}
