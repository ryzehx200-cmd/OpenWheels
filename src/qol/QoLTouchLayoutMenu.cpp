#include "qol/QoLTouchLayoutMenu.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "Globals.h"
#include "MenuHelper.h"
#include "qol/QoLWidgets.h"
#include "qol/TouchLayout.h"

USING_NS_CC;

namespace {

enum ToolbarTag
{
    TagRiding = 1,
    TagEjected,
    TagReset,
    TagCancel,
    TagSave,
    TagSizeDown,
    TagSizeUp,
    TagRemap,
};

struct PreviewSpec
{
    qol::TouchButtonId id;
    const char* frame;
    bool flippedX;
};

const PreviewSpec kRidingSpecs[] = {
    {qol::TouchButtonId::Forward, "controls_gameplay_btn_move.png", false},
    {qol::TouchButtonId::Backward, "controls_gameplay_btn_move.png", true},
    {qol::TouchButtonId::LeanBackward, "controls_gameplay_btn_lean.png", true},
    {qol::TouchButtonId::LeanForward, "controls_gameplay_btn_lean.png", false},
    {qol::TouchButtonId::Special, "controls_gameplay_btn_jump.png", false},
    {qol::TouchButtonId::Eject, "controls_gameplay_btn_eject.png", false},
    {qol::TouchButtonId::Pause, "controls_gameplay_btn_pause.png", false},
    {qol::TouchButtonId::Reset, "controls_gameplay_btn_reset.png", false},
};

const PreviewSpec kEjectedSpecs[] = {
    {qol::TouchButtonId::Superman, "controls_gameplay_btn_superman.png", false},
    {qol::TouchButtonId::Tuck, "controls_gameplay_btn_tuck.png", false},
    {qol::TouchButtonId::Arch, "controls_gameplay_btn_arch.png", false},
    {qol::TouchButtonId::Pushup, "controls_gameplay_btn_pushup.png", false},
    {qol::TouchButtonId::Grab, "controls_gameplay_btn_grab.png", false},
};

}  // namespace

Scene* QoLTouchLayoutMenu::createScene()
{
    Scene* scene = Scene::create();
    scene->addChild(QoLTouchLayoutMenu::create());
    return scene;
}

bool QoLTouchLayoutMenu::init()
{
    if (!Layer::init()) return false;

    _visibleSize = Director::getInstance()->getVisibleSize();
    _origin = Director::getInstance()->getVisibleOrigin();

    UserDefault* ud = UserDefault::getInstance();
    _notchOffset = ud->getIntegerForKey("adjust_controls_for_notch") * 180.0f;
    _userScale = ud->getIntegerForKey("controls_user_scale") * 0.25f + 1.0f;
    _overrideSpecial = ud->getIntegerForKey("override_special_position");

    SpriteFrameCache* cache = SpriteFrameCache::getInstance();
    if (!cache->isSpriteFramesWithFileLoaded("controls/gameplay/controls_gameplay.plist"))
    {
        cache->addSpriteFramesWithFile("controls/gameplay/controls_gameplay.plist");
    }

    MenuHelper::addBg(this, -10);
    addChild(LayerColor::create(Color4B(10, 12, 24, 150)), -9);

    loadWorkingConfigs();

    // Canvas below toolbar so toolbar MenuItems always receive touches first.
    _canvas = Node::create();
    addChild(_canvas, 1);

    _selectionRing = DrawNode::create();
    addChild(_selectionRing, 2);

    buildToolbar();
    rebuildCanvas();

    _touchListener = EventListenerTouchOneByOne::create();
    _touchListener->setSwallowTouches(true);
    _touchListener->onTouchBegan = [this](Touch* t, Event*) { return touchBegan(t); };
    _touchListener->onTouchMoved = [this](Touch* t, Event*) { touchMoved(t); };
    _touchListener->onTouchEnded = [this](Touch* t, Event*) { touchEnded(t); };
    _touchListener->onTouchCancelled = [this](Touch* t, Event*) { touchEnded(t); };
    _eventDispatcher->addEventListenerWithSceneGraphPriority(_touchListener, _canvas);

    _keyListener = EventListenerKeyboard::create();
    _keyListener->onKeyPressed = CC_CALLBACK_2(QoLTouchLayoutMenu::keyPressed, this);
    _eventDispatcher->addEventListenerWithFixedPriority(_keyListener, -10);

    return true;
}

void QoLTouchLayoutMenu::onExit()
{
    if (_keyListener)
    {
        _eventDispatcher->removeEventListener(_keyListener);
        _keyListener = nullptr;
    }
    Layer::onExit();
}

void QoLTouchLayoutMenu::loadWorkingConfigs()
{
    for (int i = 0; i < (int)qol::TouchButtonId::Count; ++i)
    {
        _working[i] = qol::getTouchButtonConfig((qol::TouchButtonId)i);
    }
}

void QoLTouchLayoutMenu::buildToolbar()
{
    _toolbar = Node::create();
    addChild(_toolbar, 20);

    auto makeBtn = [this](const std::string& text, ToolbarTag tag, float width,
                          OptionsMenuItemAppearance appearance) -> QoLRowItem* {
        return QoLRowItem::create(text, tag, width,
                                  [this](Ref* sender) {
                                      switch (static_cast<Node*>(sender)->getTag())
                                      {
                                      case TagRiding: switchMode(qol::TouchLayoutMode::Riding); break;
                                      case TagEjected: switchMode(qol::TouchLayoutMode::Ejected); break;
                                      case TagReset: resetCurrentMode(); break;
                                      case TagCancel: cancelAndClose(); break;
                                      case TagSave: saveAndClose(); break;
                                      case TagSizeDown: adjustSelectedScale(-0.1f); break;
                                      case TagSizeUp: adjustSelectedScale(+0.1f); break;
                                      case TagRemap: remapSelectedAction(); break;
                                      default: break;
                                      }
                                  },
                                  appearance);
    };

    const float gap = 24.0f;
    // Top bar: Riding / Ejected / Reset / Cancel / Save (centred to leave top corners open for Eject & Pause).
    const float topRowY = _origin.y + _visibleSize.height - 95.0f;
    Menu* topMenu = Menu::create();
    topMenu->setPosition(Vec2::ZERO);

    _ridingTab = makeBtn("riding", TagRiding, 430.0f, OptionsMenuItemAppearanceBlue);
    _ejectedTab = makeBtn("ejected", TagEjected, 430.0f, OptionsMenuItemAppearanceDefault);
    QoLRowItem* resetBtn = makeBtn("reset", TagReset, 360.0f, OptionsMenuItemAppearanceRed);
    QoLRowItem* cancelBtn = makeBtn("cancel", TagCancel, 380.0f, OptionsMenuItemAppearanceDefault);
    QoLRowItem* saveBtn = makeBtn("save", TagSave, 380.0f, OptionsMenuItemAppearanceBlue);

    const float topTotalW = 430.0f + 430.0f + 360.0f + 380.0f + 380.0f + 4.0f * gap;
    const float topScale = std::min(0.68f, (_visibleSize.width - 760.0f) / topTotalW);
    const float safeTopScale = std::max(0.38f, topScale);
    const float topItems[] = {430.0f, 430.0f, 360.0f, 380.0f, 380.0f};
    QoLRowItem* topNodes[] = {_ridingTab, _ejectedTab, resetBtn, cancelBtn, saveBtn};
    float cursor = -topTotalW * 0.5f;
    for (int i = 0; i < 5; ++i)
    {
        topNodes[i]->setScale(safeTopScale);
        topNodes[i]->setPosition(Vec2(_origin.x + _visibleSize.width * 0.5f +
                                          (cursor + topItems[i] * 0.5f) * safeTopScale,
                                      topRowY));
        topMenu->addChild(topNodes[i]);
        cursor += topItems[i] + gap;
    }
    _toolbar->addChild(topMenu, 2);

    // Compact status + selected-button controls floating in the upper-middle so bottom corners stay clear.
    const float panelY = _origin.y + _visibleSize.height * 0.5f;
    _statusLabel = Label::createWithTTF("", "fonts/ClarendonLTStd-Bold.ttf", 54.0f);
    _statusLabel->setColor(Color3B::WHITE);
    _statusLabel->enableOutline(Color4B(0, 0, 0, 220), 4);
    _statusLabel->setPosition(Vec2(_origin.x + _visibleSize.width * 0.5f, panelY + 95.0f));
    _toolbar->addChild(_statusLabel, 2);

    Label* hintLabel = Label::createWithTTF("Drag buttons to move  -  tap one to resize or remap",
                                            "fonts/ClarendonLTStd-Bold.ttf", 40.0f);
    hintLabel->setColor(Color3B(195, 200, 220));
    hintLabel->enableOutline(Color4B(0, 0, 0, 200), 3);
    hintLabel->setScale(std::min(1.0f, (_visibleSize.width - 200.0f) / std::max(1.0f, hintLabel->getContentSize().width)));
    hintLabel->setPosition(Vec2(_origin.x + _visibleSize.width * 0.5f, panelY + 165.0f));
    _toolbar->addChild(hintLabel, 2);

    Menu* editMenu = Menu::create();
    editMenu->setPosition(Vec2::ZERO);
    _sizeDownBtn = makeBtn("size -", TagSizeDown, 360.0f, OptionsMenuItemAppearanceDefault);
    _sizeUpBtn = makeBtn("size +", TagSizeUp, 360.0f, OptionsMenuItemAppearanceDefault);
    _remapBtn = makeBtn("remap", TagRemap, 560.0f, OptionsMenuItemAppearanceBlue);

    const float editTotalW = 360.0f + 360.0f + 560.0f + 2.0f * gap;
    const float editScale = std::max(0.42f, std::min(0.68f, (_visibleSize.width - 500.0f) / editTotalW));
    const float editItems[] = {360.0f, 360.0f, 560.0f};
    QoLRowItem* editNodes[] = {_sizeDownBtn, _sizeUpBtn, _remapBtn};
    cursor = -editTotalW * 0.5f;
    for (int i = 0; i < 3; ++i)
    {
        editNodes[i]->setScale(editScale);
        editNodes[i]->setPosition(Vec2(_origin.x + _visibleSize.width * 0.5f +
                                           (cursor + editItems[i] * 0.5f) * editScale,
                                       panelY - 15.0f));
        editMenu->addChild(editNodes[i]);
        cursor += editItems[i] + gap;
    }
    _toolbar->addChild(editMenu, 2);
}

Vec2 QoLTouchLayoutMenu::defaultPosFor(qol::TouchButtonId id, const Size& spriteSize) const
{
    const float sideMargin = (_notchOffset + 60.0f) * _userScale;
    const float bottomMargin = 100.0f * _userScale;
    const float topMargin = 60.0f * _userScale;
    const float spacing = 90.0f * _userScale;
    const float specialSpacing = 125.0f * _userScale;
    const float dpadArm = 225.0f * _userScale;
    const float dpadCenterX = (_notchOffset + 450.0f) * _userScale;
    const float dpadCenterY = 450.0f * _userScale;

    const float moveH = spriteSize.height;
    const float forwardX = _origin.x + _visibleSize.width - sideMargin - spriteSize.width * 0.5f;
    const float bottomY = _origin.y + bottomMargin + spriteSize.height * 0.5f;
    const float leanBackX = _origin.x + sideMargin + spriteSize.width * 0.5f;

    switch (id)
    {
    case qol::TouchButtonId::Forward:
        return Vec2(forwardX, bottomY);
    case qol::TouchButtonId::Backward:
        return Vec2(forwardX - spriteSize.width - spacing, bottomY);
    case qol::TouchButtonId::LeanBackward:
        return Vec2(leanBackX, bottomY);
    case qol::TouchButtonId::LeanForward:
        return Vec2(leanBackX + spriteSize.width + spacing, bottomY);
    case qol::TouchButtonId::Special:
    {
        const bool specialOnLeft = (_overrideSpecial == 2);
        const float x = specialOnLeft ? (_origin.x + sideMargin + spriteSize.width * 0.5f)
                                      : (_origin.x + _visibleSize.width - sideMargin - spriteSize.width * 0.5f);
        const float y = bottomY + moveH * 0.5f + specialSpacing + spriteSize.height * 0.5f;
        return Vec2(x, y);
    }
    case qol::TouchButtonId::Eject:
        return Vec2(_origin.x + _visibleSize.width - sideMargin - spriteSize.width * 0.5f,
                    _origin.y + _visibleSize.height - topMargin - spriteSize.height * 0.5f);
    case qol::TouchButtonId::Pause:
        return Vec2(_origin.x + sideMargin + spriteSize.width * 0.5f * _userScale,
                    _origin.y + _visibleSize.height - topMargin - spriteSize.height * 0.5f);
    case qol::TouchButtonId::Reset:
        return Vec2(_origin.x + _visibleSize.width * 0.5f,
                    _origin.y + bottomMargin + spriteSize.height * 0.5f);
    case qol::TouchButtonId::Superman:
        return Vec2(_origin.x + dpadCenterX, _origin.y + dpadCenterY + dpadArm);
    case qol::TouchButtonId::Tuck:
        return Vec2(_origin.x + dpadCenterX, _origin.y + dpadCenterY - dpadArm);
    case qol::TouchButtonId::Arch:
        return Vec2(_origin.x + dpadCenterX - dpadArm, _origin.y + dpadCenterY);
    case qol::TouchButtonId::Pushup:
        return Vec2(_origin.x + dpadCenterX + dpadArm, _origin.y + dpadCenterY);
    case qol::TouchButtonId::Grab:
        return Vec2(_origin.x + _visibleSize.width - spriteSize.width * 0.5f - sideMargin,
                    _origin.y + bottomMargin + spriteSize.height * 0.5f);
    default:
        return Vec2(_origin.x + _visibleSize.width * 0.5f, _origin.y + _visibleSize.height * 0.5f);
    }
}

void QoLTouchLayoutMenu::rebuildCanvas()
{
    _canvas->removeAllChildren();
    _previews.clear();
    _draggingIndex = -1;

    const PreviewSpec* specs = _mode == qol::TouchLayoutMode::Riding ? kRidingSpecs : kEjectedSpecs;
    const size_t count = _mode == qol::TouchLayoutMode::Riding
                             ? (sizeof(kRidingSpecs) / sizeof(kRidingSpecs[0]))
                             : (sizeof(kEjectedSpecs) / sizeof(kEjectedSpecs[0]));

    for (size_t i = 0; i < count; ++i)
    {
        Sprite* sprite = Sprite::createWithSpriteFrameName(specs[i].frame);
        if (!sprite) continue;
        sprite->setFlippedX(specs[i].flippedX);
        sprite->setOpacity(220);

        const Size sz = sprite->getContentSize();
        Label* badge = Label::createWithTTF("", "fonts/ClarendonLTStd-Bold.ttf", 36.0f);
        badge->enableOutline(Color4B(0, 0, 0, 255), 4);
        badge->setPosition(Vec2(sz.width * 0.5f, -18.0f));
        sprite->addChild(badge);

        _canvas->addChild(sprite);

        PreviewButton pb;
        pb.id = specs[i].id;
        pb.sprite = sprite;
        pb.badge = badge;
        pb.defaultPos = defaultPosFor(specs[i].id, sz);
        applyPreview(pb);
        _previews.push_back(pb);
    }

    // Keep selection inside the current mode.
    if (qol::touchButtonMode(_selected) != _mode && !_previews.empty())
    {
        _selected = _previews.front().id;
    }
    refreshSelection();
    refreshToolbar();
}

void QoLTouchLayoutMenu::applyPreview(PreviewButton& pb)
{
    const qol::TouchButtonConfig& cfg = _working[(int)pb.id];
    const float scale = qol::clampTouchScale(cfg.scale);
    pb.sprite->setScale(_userScale * scale);
    const Vec2 pos = cfg.hasCustomPos
                         ? Vec2(_origin.x + qol::clampTouchNorm(cfg.normX) * _visibleSize.width,
                                _origin.y + qol::clampTouchNorm(cfg.normY) * _visibleSize.height)
                         : pb.defaultPos;
    pb.sprite->setPosition(pos);

    if (qol::touchButtonIsUtility(pb.id))
    {
        pb.badge->setString(qol::touchButtonLabel(pb.id));
        pb.badge->setColor(Color3B(220, 225, 240));
    }
    else
    {
        const unsigned int bit = qol::resolveActionBit(pb.id, cfg);
        const bool remapped = bit != qol::defaultStateBit(pb.id);
        pb.badge->setString(qol::actionBitName(_mode, bit));
        pb.badge->setColor(remapped ? globals::colors::yellow : Color3B::WHITE);
    }
}

void QoLTouchLayoutMenu::refreshSelection()
{
    _selectionRing->clear();
    for (const PreviewButton& pb : _previews)
    {
        if (pb.id != _selected) continue;
        const Rect box = pb.sprite->getBoundingBox();
        const float pad = 16.0f;
        _selectionRing->drawRect(Vec2(box.getMinX() - pad, box.getMinY() - pad),
                                 Vec2(box.getMaxX() + pad, box.getMaxY() + pad),
                                 Color4F(1.0f, 0.87f, 0.1f, 1.0f));
        _selectionRing->drawRect(Vec2(box.getMinX() - pad - 4.0f, box.getMinY() - pad - 4.0f),
                                 Vec2(box.getMaxX() + pad + 4.0f, box.getMaxY() + pad + 4.0f),
                                 Color4F(0.0f, 0.0f, 0.0f, 0.8f));
        break;
    }
}

void QoLTouchLayoutMenu::refreshToolbar()
{
    const qol::TouchButtonConfig& cfg = _working[(int)_selected];
    const int pct = (int)std::lround(qol::clampTouchScale(cfg.scale) * 100.0f);
    std::string status = std::string(qol::touchButtonLabel(_selected)) + "  -  size " + std::to_string(pct) + "%";
    if (!qol::touchButtonIsUtility(_selected))
    {
        const unsigned int bit = qol::resolveActionBit(_selected, cfg);
        status += std::string("  -  action: ") + qol::actionBitName(qol::touchButtonMode(_selected), bit);
    }
    _statusLabel->setString(status);

    _ridingTab->setTextColor(_mode == qol::TouchLayoutMode::Riding ? globals::colors::yellow : Color3B::WHITE);
    _ejectedTab->setTextColor(_mode == qol::TouchLayoutMode::Ejected ? globals::colors::yellow : Color3B::WHITE);

    const bool utility = qol::touchButtonIsUtility(_selected);
    _remapBtn->setEnabled(!utility);
    _remapBtn->setOpacity(utility ? 110 : 255);
    _remapBtn->setLabelText(utility ? "fixed action" : "remap action");
}

void QoLTouchLayoutMenu::switchMode(qol::TouchLayoutMode mode)
{
    if (_mode == mode) return;
    _mode = mode;
    rebuildCanvas();
}

void QoLTouchLayoutMenu::adjustSelectedScale(float delta)
{
    qol::TouchButtonConfig& cfg = _working[(int)_selected];
    cfg.scale = qol::clampTouchScale(std::round((cfg.scale + delta) * 10.0f) / 10.0f);
    for (PreviewButton& pb : _previews)
    {
        if (pb.id == _selected)
        {
            applyPreview(pb);
            break;
        }
    }
    refreshSelection();
    refreshToolbar();
}

void QoLTouchLayoutMenu::remapSelectedAction()
{
    if (qol::touchButtonIsUtility(_selected)) return;
    qol::TouchButtonConfig& cfg = _working[(int)_selected];
    const qol::TouchLayoutMode mode = qol::touchButtonMode(_selected);
    const unsigned int cur = qol::resolveActionBit(_selected, cfg);
    const unsigned int next = qol::nextActionBit(mode, cur);
    cfg.stateBit = (next == qol::defaultStateBit(_selected)) ? 0 : next;
    for (PreviewButton& pb : _previews)
    {
        if (pb.id == _selected)
        {
            applyPreview(pb);
            break;
        }
    }
    refreshSelection();
    refreshToolbar();
}

void QoLTouchLayoutMenu::resetCurrentMode()
{
    for (int i = 0; i < (int)qol::TouchButtonId::Count; ++i)
    {
        const qol::TouchButtonId id = (qol::TouchButtonId)i;
        if (qol::touchButtonMode(id) == _mode)
        {
            _working[i] = qol::TouchButtonConfig();
        }
    }
    for (PreviewButton& pb : _previews)
    {
        applyPreview(pb);
    }
    refreshSelection();
    refreshToolbar();
}

void QoLTouchLayoutMenu::saveAndClose()
{
    for (int i = 0; i < (int)qol::TouchButtonId::Count; ++i)
    {
        qol::setTouchButtonConfig((qol::TouchButtonId)i, _working[i]);
    }
    UserDefault::getInstance()->flush();
    Director::getInstance()->popScene();
}

void QoLTouchLayoutMenu::cancelAndClose()
{
    Director::getInstance()->popScene();
}

bool QoLTouchLayoutMenu::touchBegan(Touch* touch)
{
    const Vec2 p = touch->getLocation();
    // Pick the topmost button whose bounding box (plus a small thumb margin) contains the touch.
    for (int i = (int)_previews.size() - 1; i >= 0; --i)
    {
        Rect box = _previews[i].sprite->getBoundingBox();
        box.origin.x -= 24.0f;
        box.origin.y -= 24.0f;
        box.size.width += 48.0f;
        box.size.height += 48.0f;
        if (box.containsPoint(p))
        {
            _draggingIndex = i;
            _selected = _previews[i].id;
            _dragOffset = _previews[i].sprite->getPosition() - p;
            refreshSelection();
            refreshToolbar();
            return true;
        }
    }
    return false;
}

void QoLTouchLayoutMenu::touchMoved(Touch* touch)
{
    if (_draggingIndex < 0 || _draggingIndex >= (int)_previews.size()) return;
    PreviewButton& pb = _previews[_draggingIndex];
    const Vec2 target = touch->getLocation() + _dragOffset;
    const float nx = qol::clampTouchNorm((target.x - _origin.x) / std::max(1.0f, _visibleSize.width));
    const float ny = qol::clampTouchNorm((target.y - _origin.y) / std::max(1.0f, _visibleSize.height));

    qol::TouchButtonConfig& cfg = _working[(int)pb.id];
    cfg.hasCustomPos = true;
    cfg.normX = nx;
    cfg.normY = ny;

    applyPreview(pb);
    refreshSelection();
    refreshToolbar();
}

void QoLTouchLayoutMenu::touchEnded(Touch*)
{
    _draggingIndex = -1;
}

void QoLTouchLayoutMenu::keyPressed(EventKeyboard::KeyCode key, Event* event)
{
    if (key == EventKeyboard::KeyCode::KEY_ESCAPE)
    {
        event->stopPropagation();
        cancelAndClose();
    }
}
