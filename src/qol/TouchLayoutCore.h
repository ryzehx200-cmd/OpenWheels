#pragma once
// Engine-free data model, validation, clamping, and serialization for custom mobile touch control
// layouts (positions, sizes, and remapped actions). Persisted via UserDefault in qol/TouchLayout.*.

#include <string>

namespace qol {

enum class TouchLayoutMode
{
    Riding = 0,
    Ejected = 1,
};

enum class TouchButtonId
{
    // Riding controls
    Forward = 0,
    Backward,
    LeanForward,
    LeanBackward,
    Special,
    Eject,
    Pause,
    Reset,
    // Ejected controls
    Superman,
    Tuck,
    Arch,
    Pushup,
    Grab,

    Count
};

struct TouchButtonConfig
{
    bool hasCustomPos = false;
    float normX = 0.0f;         // 0..1 fraction of visible width (from visibleOrigin.x)
    float normY = 0.0f;         // 0..1 fraction of visible height (from visibleOrigin.y)
    float scale = 1.0f;         // multiplier on top of the game's base _userScale (0.5..2.0)
    unsigned int stateBit = 0;  // 0 = default bit for this button
};

constexpr float kTouchMinNorm = 0.03f;
constexpr float kTouchMaxNorm = 0.97f;
constexpr float kTouchMinScale = 0.5f;
constexpr float kTouchMaxScale = 2.0f;

const char* touchButtonKey(TouchButtonId id);
const char* touchButtonLabel(TouchButtonId id);
TouchLayoutMode touchButtonMode(TouchButtonId id);
bool touchButtonIsUtility(TouchButtonId id);
unsigned int defaultStateBit(TouchButtonId id);

const char* actionBitName(TouchLayoutMode mode, unsigned int bit);
bool isValidActionBit(TouchLayoutMode mode, unsigned int bit);
unsigned int nextActionBit(TouchLayoutMode mode, unsigned int currentBit);

float clampTouchNorm(float v);
float clampTouchScale(float s);
TouchButtonConfig normalizeTouchConfig(TouchButtonId id, TouchButtonConfig cfg);
unsigned int resolveActionBit(TouchButtonId id, const TouchButtonConfig& cfg);
bool isDefaultTouchConfig(TouchButtonId id, const TouchButtonConfig& cfg);

// Compact locale-independent format: "hasPos;normX;normY;scale;bit"
std::string serializeTouchConfig(const TouchButtonConfig& cfg);
bool parseTouchConfig(TouchButtonId id, const std::string& text, TouchButtonConfig& out);

}  // namespace qol
