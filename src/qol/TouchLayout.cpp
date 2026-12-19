#include "qol/TouchLayout.h"

#include <algorithm>

#include "GameplayBtn.h"
#include "Globals.h"
#include "qol/QoL.h"

USING_NS_CC;

namespace qol {
namespace {

std::string prefKey(TouchButtonId id)
{
    return std::string("qol_touch_btn_") + touchButtonKey(id);
}

void attachRemapBadgeIfNeeded(GameplayBtn* btn, TouchButtonId id, unsigned int bit)
{
    if (!btn || touchButtonIsUtility(id) || bit == defaultStateBit(id)) return;
    const Size size = btn->getContentSize();
    Label* label = Label::createWithTTF(actionBitName(touchButtonMode(id), bit),
                                        "fonts/ClarendonLTStd-Bold.ttf", 40.0f);
    if (!label) return;
    label->setColor(globals::colors::yellow);
    label->enableOutline(Color4B(0, 0, 0, 255), 4);
    label->setPosition(Vec2(size.width * 0.5f, size.height * 0.5f));
    label->setScale(std::min(1.0f, (size.width * 0.9f) / std::max(1.0f, label->getContentSize().width)));
    label->setVisible(qol::touchControlsShown());
    btn->addChild(label);
}

}  // namespace

TouchButtonConfig getTouchButtonConfig(TouchButtonId id)
{
    const std::string raw = UserDefault::getInstance()->getStringForKey(prefKey(id).c_str());
    TouchButtonConfig cfg;
    if (!parseTouchConfig(id, raw, cfg))
    {
        return TouchButtonConfig();
    }
    return cfg;
}

void setTouchButtonConfig(TouchButtonId id, const TouchButtonConfig& cfg)
{
    UserDefault* ud = UserDefault::getInstance();
    const TouchButtonConfig normalized = normalizeTouchConfig(id, cfg);
    if (isDefaultTouchConfig(id, normalized))
    {
        ud->setStringForKey(prefKey(id).c_str(), "");
    }
    else
    {
        ud->setStringForKey(prefKey(id).c_str(), serializeTouchConfig(normalized));
    }
}

bool hasAnyCustomTouchLayout()
{
    for (int i = 0; i < (int)TouchButtonId::Count; ++i)
    {
        if (!isDefaultTouchConfig((TouchButtonId)i, getTouchButtonConfig((TouchButtonId)i)))
        {
            return true;
        }
    }
    return false;
}

void resetTouchLayout()
{
    UserDefault* ud = UserDefault::getInstance();
    for (int i = 0; i < (int)TouchButtonId::Count; ++i)
    {
        ud->setStringForKey(prefKey((TouchButtonId)i).c_str(), "");
    }
    ud->flush();
}

void resetTouchLayoutMode(TouchLayoutMode mode)
{
    UserDefault* ud = UserDefault::getInstance();
    for (int i = 0; i < (int)TouchButtonId::Count; ++i)
    {
        const TouchButtonId id = (TouchButtonId)i;
        if (touchButtonMode(id) == mode)
        {
            ud->setStringForKey(prefKey(id).c_str(), "");
        }
    }
    ud->flush();
}

Vec2 resolveTouchButtonPos(TouchButtonId id, const Vec2& defaultPos, const Vec2& origin,
                           const Size& visibleSize)
{
    const TouchButtonConfig cfg = getTouchButtonConfig(id);
    if (!cfg.hasCustomPos) return defaultPos;
    return Vec2(origin.x + clampTouchNorm(cfg.normX) * visibleSize.width,
                origin.y + clampTouchNorm(cfg.normY) * visibleSize.height);
}

void applyTouchButtonLayout(TouchButtonId id, GameplayBtn* btn, const Vec2& defaultPos,
                            float nudgeTop, float nudgeRight, float nudgeBottom, float nudgeLeft,
                            Vec2* outPos)
{
    if (!btn) return;
    const TouchButtonConfig cfg = getTouchButtonConfig(id);
    const Size visibleSize = Director::getInstance()->getVisibleSize();
    const Vec2 origin = Director::getInstance()->getVisibleOrigin();

    const float scale = clampTouchScale(cfg.scale);
    btn->setAdjustedScale(scale);

    const Vec2 pos = cfg.hasCustomPos
                         ? Vec2(origin.x + clampTouchNorm(cfg.normX) * visibleSize.width,
                                origin.y + clampTouchNorm(cfg.normY) * visibleSize.height)
                         : defaultPos;
    btn->setPosition(pos);
    btn->setHitArea(Rect::ZERO);
    btn->nudgeBounds(nudgeTop * scale, nudgeRight * scale, nudgeBottom * scale, nudgeLeft * scale);

    if (!touchButtonIsUtility(id))
    {
        const unsigned int bit = resolveActionBit(id, cfg);
        btn->setStateValue(bit);
        attachRemapBadgeIfNeeded(btn, id, bit);
    }

    if (outPos) *outPos = pos;
}

}  // namespace qol
