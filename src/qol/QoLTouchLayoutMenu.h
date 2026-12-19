#pragma once
// Interactive drag/resize/remap editor for mobile on-screen touch controls.
// Reached from the Quality of Life menu on mobile builds (or any touch-enabled setup).

#include "cocos2d.h"

#include <array>
#include <vector>

#include "qol/TouchLayoutCore.h"

class QoLRowItem;

class QoLTouchLayoutMenu : public cocos2d::Layer
{
public:
    static cocos2d::Scene* createScene();
    CREATE_FUNC(QoLTouchLayoutMenu);
    bool init() override;
    void onExit() override;

private:
    struct PreviewButton
    {
        qol::TouchButtonId id;
        cocos2d::Sprite* sprite = nullptr;
        cocos2d::Label* badge = nullptr;
        cocos2d::Vec2 defaultPos;
    };

    void loadWorkingConfigs();
    void buildToolbar();
    void rebuildCanvas();
    cocos2d::Vec2 defaultPosFor(qol::TouchButtonId id, const cocos2d::Size& spriteSize) const;
    void applyPreview(PreviewButton& pb);
    void refreshSelection();
    void refreshToolbar();

    void switchMode(qol::TouchLayoutMode mode);
    void adjustSelectedScale(float delta);
    void remapSelectedAction();
    void resetCurrentMode();
    void saveAndClose();
    void cancelAndClose();

    bool touchBegan(cocos2d::Touch* touch);
    void touchMoved(cocos2d::Touch* touch);
    void touchEnded(cocos2d::Touch* touch);
    void keyPressed(cocos2d::EventKeyboard::KeyCode key, cocos2d::Event* event);

    cocos2d::Size _visibleSize;
    cocos2d::Vec2 _origin;
    float _userScale = 1.0f;
    float _notchOffset = 0.0f;
    int _overrideSpecial = 0;

    qol::TouchLayoutMode _mode = qol::TouchLayoutMode::Riding;
    qol::TouchButtonId _selected = qol::TouchButtonId::Forward;
    std::array<qol::TouchButtonConfig, (int)qol::TouchButtonId::Count> _working;

    cocos2d::Node* _canvas = nullptr;
    cocos2d::DrawNode* _selectionRing = nullptr;
    cocos2d::Node* _toolbar = nullptr;
    std::vector<PreviewButton> _previews;

    cocos2d::Label* _statusLabel = nullptr;
    QoLRowItem* _ridingTab = nullptr;
    QoLRowItem* _ejectedTab = nullptr;
    QoLRowItem* _sizeDownBtn = nullptr;
    QoLRowItem* _sizeUpBtn = nullptr;
    QoLRowItem* _remapBtn = nullptr;

    int _draggingIndex = -1;
    cocos2d::Vec2 _dragOffset;
    cocos2d::EventListenerTouchOneByOne* _touchListener = nullptr;
    cocos2d::EventListenerKeyboard* _keyListener = nullptr;
};
