#include "qol/TouchLayoutCore.h"

#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace qol {
namespace {

struct ButtonMeta
{
    const char* key;
    const char* label;
    TouchLayoutMode mode;
    bool utility;
    unsigned int defaultBit;
};

const ButtonMeta kMeta[(int)TouchButtonId::Count] = {
    {"forward", "Drive Forward", TouchLayoutMode::Riding, false, 0x01},
    {"backward", "Drive Back", TouchLayoutMode::Riding, false, 0x02},
    {"lean_forward", "Lean Forward", TouchLayoutMode::Riding, false, 0x04},
    {"lean_backward", "Lean Back", TouchLayoutMode::Riding, false, 0x08},
    {"special", "Special", TouchLayoutMode::Riding, false, 0x10},
    {"eject", "Eject", TouchLayoutMode::Riding, false, 0x80},
    {"pause", "Pause", TouchLayoutMode::Riding, true, 0x00},
    {"reset", "Restart", TouchLayoutMode::Riding, true, 0x00},
    {"superman", "Superman", TouchLayoutMode::Ejected, false, 0x01},
    {"tuck", "Tuck", TouchLayoutMode::Ejected, false, 0x02},
    {"arch", "Arch", TouchLayoutMode::Ejected, false, 0x04},
    {"pushup", "Push-up", TouchLayoutMode::Ejected, false, 0x08},
    {"grab", "Grab", TouchLayoutMode::Ejected, false, 0x10},
};

const unsigned int kRidingBits[] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x80};
const unsigned int kEjectedBits[] = {0x01, 0x02, 0x04, 0x08, 0x10};

bool validId(TouchButtonId id)
{
    const int i = (int)id;
    return i >= 0 && i < (int)TouchButtonId::Count;
}

}  // namespace

const char* touchButtonKey(TouchButtonId id)
{
    return validId(id) ? kMeta[(int)id].key : "";
}

const char* touchButtonLabel(TouchButtonId id)
{
    return validId(id) ? kMeta[(int)id].label : "";
}

TouchLayoutMode touchButtonMode(TouchButtonId id)
{
    return validId(id) ? kMeta[(int)id].mode : TouchLayoutMode::Riding;
}

bool touchButtonIsUtility(TouchButtonId id)
{
    return validId(id) ? kMeta[(int)id].utility : true;
}

unsigned int defaultStateBit(TouchButtonId id)
{
    return validId(id) ? kMeta[(int)id].defaultBit : 0;
}

const char* actionBitName(TouchLayoutMode mode, unsigned int bit)
{
    if (mode == TouchLayoutMode::Riding)
    {
        switch (bit)
        {
        case 0x01: return "Forward";
        case 0x02: return "Backward";
        case 0x04: return "Lean Fwd";
        case 0x08: return "Lean Back";
        case 0x10: return "Special";
        case 0x80: return "Eject";
        default: return "None";
        }
    }
    switch (bit)
    {
    case 0x01: return "Superman";
    case 0x02: return "Tuck";
    case 0x04: return "Arch";
    case 0x08: return "Push-up";
    case 0x10: return "Grab";
    default: return "None";
    }
}

bool isValidActionBit(TouchLayoutMode mode, unsigned int bit)
{
    if (mode == TouchLayoutMode::Riding)
    {
        for (unsigned int b : kRidingBits)
            if (b == bit) return true;
        return false;
    }
    for (unsigned int b : kEjectedBits)
        if (b == bit) return true;
    return false;
}

unsigned int nextActionBit(TouchLayoutMode mode, unsigned int currentBit)
{
    const unsigned int* bits = mode == TouchLayoutMode::Riding ? kRidingBits : kEjectedBits;
    const size_t count = mode == TouchLayoutMode::Riding ? (sizeof(kRidingBits) / sizeof(kRidingBits[0]))
                                                         : (sizeof(kEjectedBits) / sizeof(kEjectedBits[0]));
    for (size_t i = 0; i < count; ++i)
    {
        if (bits[i] == currentBit)
        {
            return bits[(i + 1) % count];
        }
    }
    return bits[0];
}

float clampTouchNorm(float v)
{
    if (!std::isfinite(v)) return 0.5f;
    if (v < kTouchMinNorm) return kTouchMinNorm;
    if (v > kTouchMaxNorm) return kTouchMaxNorm;
    return v;
}

float clampTouchScale(float s)
{
    if (!std::isfinite(s)) return 1.0f;
    if (s < kTouchMinScale) return kTouchMinScale;
    if (s > kTouchMaxScale) return kTouchMaxScale;
    return s;
}

TouchButtonConfig normalizeTouchConfig(TouchButtonId id, TouchButtonConfig cfg)
{
    if (cfg.hasCustomPos)
    {
        if (!std::isfinite(cfg.normX) || !std::isfinite(cfg.normY))
        {
            cfg.hasCustomPos = false;
            cfg.normX = 0.0f;
            cfg.normY = 0.0f;
        }
        else
        {
            cfg.normX = clampTouchNorm(cfg.normX);
            cfg.normY = clampTouchNorm(cfg.normY);
        }
    }
    else
    {
        cfg.normX = 0.0f;
        cfg.normY = 0.0f;
    }
    cfg.scale = clampTouchScale(cfg.scale);
    if (touchButtonIsUtility(id) || cfg.stateBit == 0 ||
        !isValidActionBit(touchButtonMode(id), cfg.stateBit) || cfg.stateBit == defaultStateBit(id))
    {
        cfg.stateBit = 0;
    }
    return cfg;
}

unsigned int resolveActionBit(TouchButtonId id, const TouchButtonConfig& cfg)
{
    if (touchButtonIsUtility(id)) return 0;
    if (cfg.stateBit != 0 && isValidActionBit(touchButtonMode(id), cfg.stateBit)) return cfg.stateBit;
    return defaultStateBit(id);
}

bool isDefaultTouchConfig(TouchButtonId id, const TouchButtonConfig& cfg)
{
    const TouchButtonConfig n = normalizeTouchConfig(id, cfg);
    return !n.hasCustomPos && std::fabs(n.scale - 1.0f) < 0.001f && n.stateBit == 0;
}

std::string serializeTouchConfig(const TouchButtonConfig& cfg)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << (cfg.hasCustomPos ? 1 : 0) << ';'
        << std::fixed << std::setprecision(5) << cfg.normX << ';'
        << std::fixed << std::setprecision(5) << cfg.normY << ';'
        << std::fixed << std::setprecision(3) << cfg.scale << ';'
        << cfg.stateBit;
    return oss.str();
}

bool parseTouchConfig(TouchButtonId id, const std::string& text, TouchButtonConfig& out)
{
    if (text.empty() || !validId(id)) return false;
    std::istringstream iss(text);
    iss.imbue(std::locale::classic());
    int hasPos = 0;
    char sep1 = 0, sep2 = 0, sep3 = 0, sep4 = 0;
    float nx = 0.0f, ny = 0.0f, sc = 1.0f;
    unsigned int bit = 0;
    if (!(iss >> hasPos >> sep1 >> nx >> sep2 >> ny >> sep3 >> sc >> sep4 >> bit)) return false;
    if (sep1 != ';' || sep2 != ';' || sep3 != ';' || sep4 != ';') return false;
    if (hasPos != 0 && hasPos != 1) return false;
    TouchButtonConfig cfg;
    cfg.hasCustomPos = hasPos == 1;
    cfg.normX = nx;
    cfg.normY = ny;
    cfg.scale = sc;
    cfg.stateBit = bit;
    out = normalizeTouchConfig(id, cfg);
    return true;
}

}  // namespace qol
