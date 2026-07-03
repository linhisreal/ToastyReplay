#include "conversion/macro_converter.hpp"

#include <cassert>
#include <cmath>

using namespace toasty::conversion;

static void test_conditional_source_signatures_allow_ttr3() {
    {
        TTR3InspectionFacts facts;
        facts.hasTcbotV2VersionByte = true;
        auto eligibility = inspectTTR3Eligibility(ReplayFormat::TCBot, facts);
        assert(eligibility.lossless);
        assert(eligibility.route == TTR3Route::LosslessTTR3);
    }
    {
        TTR3InspectionFacts facts;
        facts.hasFractionalPlaintextFrames = true;
        auto eligibility = inspectTTR3Eligibility(ReplayFormat::Plaintext, facts);
        assert(eligibility.lossless);
        assert(eligibility.route == TTR3Route::LosslessTTR3);
    }
    {
        TTR3InspectionFacts facts;
        facts.ybot2SourceTpsHighEnough = true;
        auto eligibility = inspectTTR3Eligibility(ReplayFormat::YBot2, facts);
        assert(eligibility.lossless);
        assert(eligibility.route == TTR3Route::LosslessTTR3);
    }
    {
        TTR3InspectionFacts facts;
        facts.hasUvBotPhysicsAnchors = true;
        auto eligibility = inspectTTR3Eligibility(ReplayFormat::UvBot, facts);
        assert(eligibility.lossless);
        assert(eligibility.route == TTR3Route::LosslessTTR3);
    }
}

static void test_vanilla_ttr3_conversion_strips_playback_fixups_but_keeps_source_signature() {
    ImportedReplay replay;
    replay.format = ReplayFormat::Amethyst;
    replay.sourceName = "vanilla-anchor-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.duration = 0.2;
    replay.sourceLosslessVerified = true;
    replay.convertedForTTR3 = true;
    replay.inputs.push_back({ .time = 0.1, .sourceFrame = 24.0, .sequence = 0, .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 0.2, .sourceFrame = 48.0, .sequence = 1, .button = 1, .player2 = false, .pressed = false });
    PlaybackAnchor anchor;
    anchor.tick = 24;
    replay.anchors.push_back(anchor);

    auto macro = buildTTR3FromImported(replay, "vanilla-anchor-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::Vanilla);
    assert(macro.macroConverted);
    assert(macro.sourceFormatId == static_cast<uint64_t>(ReplayFormat::Amethyst));
    assert(macro.losslessVerified);
    assert(macro.anchors.empty());
    assert(macro.checkpoints.empty());
    for (auto const& input : macro.inputs) {
        assert(input.stepOffset == 0.0f);
        assert(input.cbsTimeOffset < 0.0);
        assert(!input.hasAbsoluteTime());
        assert(!input.swiftPairAnchor);
    }
}

static void test_cbs_ttr3_conversion_keeps_authoritative_anchors() {
    ImportedReplay replay;
    replay.format = ReplayFormat::Amethyst;
    replay.sourceName = "timed-anchor-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.duration = 0.2;
    replay.sourceLosslessVerified = true;
    replay.convertedForTTR3 = true;
    replay.inputs.push_back({ .time = 0.1005, .sourceFrame = 24.0, .sequence = 0, .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 0.2005, .sourceFrame = 48.0, .sequence = 1, .button = 1, .player2 = false, .pressed = false });
    PlaybackAnchor anchor;
    anchor.tick = 24;
    replay.anchors.push_back(anchor);

    auto macro = buildTTR3FromImported(replay, "timed-anchor-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::CBS);
    assert(macro.exactCbsTiming);
    assert(macro.macroConverted);
    assert(macro.anchors.size() == 1);
    assert(macro.inputs[0].hasAbsoluteTime());
    assert(macro.inputs[0].cbsTimeOffset >= 0.0);
}

static void test_vanilla_ttr3_swift_clicks_keep_every_edge() {
    ImportedReplay replay;
    replay.format = ReplayFormat::Silicate3;
    replay.sourceName = "swift-vanilla-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.duration = 0.5;
    replay.sourceLosslessVerified = true;

    replay.inputs.push_back({ .time = 0.1, .sourceFrame = 24.0, .sequence = 0,
        .button = 1, .player2 = false, .pressed = true,  .swift = true });
    replay.inputs.push_back({ .time = 0.1, .sourceFrame = 24.0, .sequence = 1,
        .button = 1, .player2 = false, .pressed = false, .swift = true });
    replay.inputs.push_back({ .time = 0.1, .sourceFrame = 24.0, .sequence = 2,
        .button = 1, .player2 = true, .pressed = true,  .swift = true });
    replay.inputs.push_back({ .time = 0.1, .sourceFrame = 24.0, .sequence = 3,
        .button = 1, .player2 = true, .pressed = false, .swift = true });

    finishImportForTarget(replay, ConversionTarget::TTR3);

    assert(replay.inputs.size() == 4);
    assert(replay.inputs[0].pressed);
    assert(!replay.inputs[1].pressed);
    assert(replay.inputs[2].pressed);
    assert(!replay.inputs[3].pressed);
    for (auto const& input : replay.inputs) {
        assert(input.swift);
        assert(input.tick == 25);
        assert(input.stepOffset == 0.0f);
        assert(std::abs(input.time - (0.1 + 1.0 / 240.0)) < 0.000001);
    }

    auto macro = buildTTR3FromImported(replay, "swift-vanilla-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::Vanilla);
    assert(macro.inputs.size() == 4);
    assert(macro.inputs[0].isPressed());
    assert(!macro.inputs[1].isPressed());
    assert(macro.inputs[2].isPressed());
    assert(!macro.inputs[3].isPressed());
    assert(!macro.inputs[0].isPlayer2());
    assert(macro.inputs[2].isPlayer2());
    for (auto const& input : macro.inputs) {
        assert(input.actionType == 1);
        assert(input.stepOffset == 0.0f);
        assert(input.cbsTimeOffset < 0.0);
        assert(!input.hasAbsoluteTime());
        assert(!input.swiftPairAnchor);
    }
}

static void test_ttr3_same_tick_non_swift_taps_preserve_edges_with_cbs_offsets() {
    ImportedReplay replay;
    replay.format = ReplayFormat::Amethyst;
    replay.sourceName = "same-tick-tap-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.duration = 0.5;
    replay.sourceLosslessVerified = true;

    replay.inputs.push_back({ .time = 50.0 / 240.0, .sourceFrame = 50.0, .sequence = 0,
        .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 50.0 / 240.0, .sourceFrame = 50.0, .sequence = 1,
        .button = 1, .player2 = false, .pressed = false });
    replay.inputs.push_back({ .time = 50.0 / 240.0, .sourceFrame = 50.0, .sequence = 2,
        .button = 1, .player2 = false, .pressed = true });

    finishImportForTarget(replay, ConversionTarget::TTR3);

    assert(replay.inputs.size() == 3);
    assert(replay.needsCbsTiming);
    assert(replay.inputs[0].pressed);
    assert(!replay.inputs[1].pressed);
    assert(replay.inputs[2].pressed);
    assert(replay.inputs[0].time < replay.inputs[1].time);
    assert(replay.inputs[1].time < replay.inputs[2].time);
    assert(replay.inputs[1].stepOffset > 0.0f);
    assert(replay.inputs[2].stepOffset > replay.inputs[1].stepOffset);

    auto macro = buildTTR3FromImported(replay, "same-tick-tap-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::CBS);
    assert(macro.inputs.size() == 3);
    assert(macro.inputs[0].isPressed());
    assert(!macro.inputs[1].isPressed());
    assert(macro.inputs[2].isPressed());
    assert(macro.inputs[1].stepOffset > 0.0f);
    assert(macro.inputs[2].stepOffset > macro.inputs[1].stepOffset);
}

static void test_ttr3_integer_frame_360tps_source_stays_vanilla() {
    ImportedReplay replay;
    replay.format = ReplayFormat::TCBot;
    replay.sourceName = "tcm-360-source";
    replay.levelName = "test-level";
    replay.fps = 360.0;
    replay.sourceLosslessVerified = true;
    replay.hasTcbotV2VersionByte = true;

    for (int frame : {400, 424, 1510, 1866, 3115, 3162}) {
        double time = static_cast<double>(frame) / 360.0;
        bool pressed = (frame % 2) == 0;
        replay.inputs.push_back({ .time = time, .sourceFrame = static_cast<double>(frame),
            .sequence = static_cast<uint64_t>(replay.inputs.size()),
            .button = 1, .player2 = false, .pressed = pressed });
    }

    finishImportForTarget(replay, ConversionTarget::TTR3);

    for (auto const& input : replay.inputs) {
        assert(input.stepOffset == 0.0f);
    }

    auto macro = buildTTR3FromImported(replay, "tcm-360-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::Vanilla);
    assert(!macro.exactCbsTiming);
    assert(macro.inputs.front().tick == 401);
    for (auto const& input : macro.inputs) {
        assert(input.stepOffset == 0.0f);
        assert(input.cbsTimeOffset < 0.0);
    }
}

static void test_ttr3_same_frame_tap_stays_vanilla() {
    ImportedReplay replay;
    replay.format = ReplayFormat::GDR2;
    replay.sourceName = "gdr-tap-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.sourceLosslessVerified = true;
    replay.hasDecodedGdr2Extensions = true;

    replay.inputs.push_back({ .time = 50.0 / 240.0, .sourceFrame = 50.0, .sequence = 0,
        .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 60.0 / 240.0, .sourceFrame = 60.0, .sequence = 1,
        .button = 1, .player2 = false, .pressed = false });
    replay.inputs.push_back({ .time = 100.0 / 240.0, .sourceFrame = 100.0, .sequence = 2,
        .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 100.0 / 240.0, .sourceFrame = 100.0, .sequence = 3,
        .button = 1, .player2 = false, .pressed = false });

    finishImportForTarget(replay, ConversionTarget::TTR3);

    // The same-frame tap must not be spread to a sub-tick offset.
    for (auto const& input : replay.inputs) {
        assert(input.stepOffset == 0.0f);
    }

    auto macro = buildTTR3FromImported(replay, "gdr-tap-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::Vanilla);
    assert(!macro.exactCbsTiming);
    // Both edges of the same-frame tap survive, on the same (1-based) tick.
    int taps = 0;
    for (auto const& input : macro.inputs) {
        assert(input.stepOffset == 0.0f);
        assert(input.cbsTimeOffset < 0.0);
        if (input.tick == 101) ++taps;
    }
    assert(taps == 2);
}

// FrameFix: a vanilla-timed GDR source that carries authoritative position-only
// anchors (xdBot frameFixes). It must classify as Vanilla (no sub-tick timing) but
// KEEP its anchors so the position-only playback path can apply them. Stripping them
// (the old behavior) makes the run drift and die -- the ORBIT case.
static void test_ttr3_framefix_gdr_keeps_position_anchors_vanilla() {
    ImportedReplay replay;
    replay.format = ReplayFormat::GDR2;
    replay.sourceName = "gdr-framefix-source";
    replay.levelName = "test-level";
    replay.fps = 240.0;
    replay.sourceLosslessVerified = true;
    replay.hasDecodedGdr2Extensions = true;

    replay.inputs.push_back({ .time = 50.0 / 240.0, .sourceFrame = 50.0, .sequence = 0,
        .button = 1, .player2 = false, .pressed = true });
    replay.inputs.push_back({ .time = 60.0 / 240.0, .sourceFrame = 60.0, .sequence = 1,
        .button = 1, .player2 = false, .pressed = false });

    for (int tick : {40, 50, 60}) {
        PlaybackAnchor anchor;
        anchor.tick = tick;
        anchor.positionOnly = true;
        anchor.hasRotation = true;
        replay.anchors.push_back(anchor);
    }

    finishImportForTarget(replay, ConversionTarget::TTR3);

    auto macro = buildTTR3FromImported(replay, "gdr-framefix-source", "Toast");
    assert(macro.accuracyMode == AccuracyMode::Vanilla);
    assert(!macro.exactCbsTiming);
    assert(!macro.anchors.empty());              // frameFix anchors kept, not stripped
    assert(macro.anchors.front().positionOnly);
    for (auto const& input : macro.inputs) {
        assert(input.stepOffset == 0.0f);        // still vanilla input timing
        assert(input.cbsTimeOffset < 0.0);
    }
}

int main() {
    test_conditional_source_signatures_allow_ttr3();
    test_vanilla_ttr3_conversion_strips_playback_fixups_but_keeps_source_signature();
    test_cbs_ttr3_conversion_keeps_authoritative_anchors();
    test_vanilla_ttr3_swift_clicks_keep_every_edge();
    test_ttr3_same_tick_non_swift_taps_preserve_edges_with_cbs_offsets();
    test_ttr3_integer_frame_360tps_source_stays_vanilla();
    test_ttr3_same_frame_tap_stays_vanilla();
    test_ttr3_framefix_gdr_keeps_position_anchors_vanilla();
    return 0;
}
