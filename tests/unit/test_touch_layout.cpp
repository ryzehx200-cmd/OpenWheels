// Unit tests for engine-free custom mobile touch control layout math, validation & serialization.
#include <cmath>
#include <limits>
#include <string>

#include "check.h"
#include "qol/TouchLayoutCore.h"

using namespace qol;

TEST(touch_layout_roundtrip_and_defaults) {
    TouchButtonConfig def;
    CHECK(isDefaultTouchConfig(TouchButtonId::Forward, def));
    CHECK_EQ(resolveActionBit(TouchButtonId::Forward, def), 0x01u);
    CHECK_EQ(resolveActionBit(TouchButtonId::Eject, def), 0x80u);
    CHECK_EQ(resolveActionBit(TouchButtonId::Grab, def), 0x10u);
    CHECK_EQ(resolveActionBit(TouchButtonId::Pause, def), 0x00u);

    TouchButtonConfig custom;
    custom.hasCustomPos = true;
    custom.normX = 0.25f;
    custom.normY = 0.72f;
    custom.scale = 1.4f;
    custom.stateBit = 0x10;
    const std::string saved = serializeTouchConfig(custom);
    TouchButtonConfig loaded;
    CHECK(parseTouchConfig(TouchButtonId::Forward, saved, loaded));
    CHECK(loaded.hasCustomPos);
    CHECK(std::fabs(loaded.normX - 0.25f) < 0.0001f);
    CHECK(std::fabs(loaded.normY - 0.72f) < 0.0001f);
    CHECK(std::fabs(loaded.scale - 1.4f) < 0.001f);
    CHECK_EQ(loaded.stateBit, 0x10u);
    CHECK_EQ(resolveActionBit(TouchButtonId::Forward, loaded), 0x10u);
    CHECK(!isDefaultTouchConfig(TouchButtonId::Forward, loaded));
}

TEST(touch_layout_clamps_and_sanitizes) {
    TouchButtonConfig bad;
    bad.hasCustomPos = true;
    bad.normX = -5.0f;
    bad.normY = 9.0f;
    bad.scale = 10.0f;
    bad.stateBit = 0xFF;  // invalid action bit
    const TouchButtonConfig norm = normalizeTouchConfig(TouchButtonId::Forward, bad);
    CHECK(std::fabs(norm.normX - kTouchMinNorm) < 0.0001f);
    CHECK(std::fabs(norm.normY - kTouchMaxNorm) < 0.0001f);
    CHECK(std::fabs(norm.scale - kTouchMaxScale) < 0.0001f);
    CHECK_EQ(norm.stateBit, 0u);

    // NaN coordinates fall back to default position.
    bad.normX = std::numeric_limits<float>::quiet_NaN();
    bad.scale = std::numeric_limits<float>::infinity();
    const TouchButtonConfig nanSafe = normalizeTouchConfig(TouchButtonId::Special, bad);
    CHECK(!nanSafe.hasCustomPos);
    CHECK(std::fabs(nanSafe.scale - 1.0f) < 0.0001f);

    // Utility buttons never accept remapped state bits.
    TouchButtonConfig pauseCfg;
    pauseCfg.stateBit = 0x01;
    CHECK_EQ(normalizeTouchConfig(TouchButtonId::Pause, pauseCfg).stateBit, 0u);
    CHECK_EQ(resolveActionBit(TouchButtonId::Reset, pauseCfg), 0u);

    // Eject bit (0x80) is not valid in Ejected mode.
    TouchButtonConfig ejectedCfg;
    ejectedCfg.stateBit = 0x80;
    CHECK_EQ(normalizeTouchConfig(TouchButtonId::Grab, ejectedCfg).stateBit, 0u);

    // Default bit stored explicitly normalizes back to 0 so default detection works.
    TouchButtonConfig sameBit;
    sameBit.stateBit = defaultStateBit(TouchButtonId::Forward);
    CHECK(isDefaultTouchConfig(TouchButtonId::Forward, sameBit));
}

TEST(touch_layout_action_cycling_and_parse_errors) {
    unsigned int b = 0x01;
    b = nextActionBit(TouchLayoutMode::Riding, b);
    CHECK_EQ(b, 0x02u);
    b = nextActionBit(TouchLayoutMode::Riding, 0x10);
    CHECK_EQ(b, 0x80u);
    b = nextActionBit(TouchLayoutMode::Riding, 0x80);
    CHECK_EQ(b, 0x01u);

    CHECK_EQ(nextActionBit(TouchLayoutMode::Ejected, 0x10), 0x01u);
    CHECK(std::string(actionBitName(TouchLayoutMode::Riding, 0x80)) == "Eject");
    CHECK(std::string(actionBitName(TouchLayoutMode::Ejected, 0x01)) == "Superman");

    TouchButtonConfig out;
    CHECK(!parseTouchConfig(TouchButtonId::Forward, "", out));
    CHECK(!parseTouchConfig(TouchButtonId::Forward, "garbage", out));
    CHECK(!parseTouchConfig(TouchButtonId::Forward, "2;0.5;0.5;1.0;0", out));
    CHECK(!parseTouchConfig(TouchButtonId::Forward, "1,0.5,0.5,1.0,0", out));
}
