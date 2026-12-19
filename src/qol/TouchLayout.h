#pragma once
// Persistent storage and GameplayBtn application helpers for custom mobile touch control layouts.

#include "cocos2d.h"
#include "qol/TouchLayoutCore.h"

class GameplayBtn;

namespace qol {

TouchButtonConfig getTouchButtonConfig(TouchButtonId id);
void setTouchButtonConfig(TouchButtonId id, const TouchButtonConfig& cfg);
bool hasAnyCustomTouchLayout();
void resetTouchLayout();
void resetTouchLayoutMode(TouchLayoutMode mode);

// Resolves the button's screen position in the GameplayControls layer coordinate space.
cocos2d::Vec2 resolveTouchButtonPos(TouchButtonId id, const cocos2d::Vec2& defaultPos,
                                    const cocos2d::Vec2& origin, const cocos2d::Size& visibleSize);

// Applies custom position, scale, scaled hit-area nudges, and remapped state bit (if any) to a
// GameplayBtn. Default configs leave the button identical to the original game.
void applyTouchButtonLayout(TouchButtonId id, GameplayBtn* btn, const cocos2d::Vec2& defaultPos,
                            float nudgeTop, float nudgeRight, float nudgeBottom, float nudgeLeft,
                            cocos2d::Vec2* outPos = nullptr);

}  // namespace qol
