#ifdef CLAY_PLATFORM_DESKTOP
#include "clay/application/desktop/InputHandlerDesktop.h"

namespace clay {

InputHandlerDesktop::KeyEvent::KeyEvent(Type type, unsigned int code)
    : mType_(type), mCode_(code) {
}

InputHandlerDesktop::KeyEvent::KeyEvent::Type InputHandlerDesktop::KeyEvent::getType() const {
    return mType_;
}

unsigned int InputHandlerDesktop::KeyEvent::getCode() const {
    return mCode_;
}

InputHandlerDesktop::MouseEvent::MouseEvent(Type type, Button button, const glm::ivec2& position)
    : mType_(type), button(button), mPosition_(position) {
}

InputHandlerDesktop::MouseEvent::Type InputHandlerDesktop::MouseEvent::getType() const {
    return mType_;
}

InputHandlerDesktop::MouseEvent::Button InputHandlerDesktop::MouseEvent::getButton() const {
    return button;
}

glm::ivec2 InputHandlerDesktop::MouseEvent::getPosition() const {
    return mPosition_;
}

// START KEYBOARD

InputHandlerDesktop::InputHandlerDesktop() {}

InputHandlerDesktop::~InputHandlerDesktop() {}

void InputHandlerDesktop::onKeyPressed(int keyCode) {
    if (keyCode < 0 || keyCode >= static_cast<int>(kKeys)) return;
    mKeyStates_[keyCode] = true;
    mKeyEventQueue_.push(KeyEvent(KeyEvent::Type::PRESS, keyCode));
    trimBuffer(mKeyEventQueue_);
}

void InputHandlerDesktop::onKeyReleased(int keyCode) {
    if (keyCode < 0 || keyCode >= static_cast<int>(kKeys)) return;
    mKeyStates_[keyCode] = false;
    mKeyEventQueue_.push(KeyEvent(KeyEvent::Type::RELEASE, keyCode));
    trimBuffer(mKeyEventQueue_);
}

bool InputHandlerDesktop::isKeyPressed(int keyCode) const {
    if (keyCode < 0 || keyCode >= static_cast<int>(kKeys)) return false;
    return mKeyStates_[keyCode];
}

void InputHandlerDesktop::clearKeys() {
    mKeyStates_.reset();
}

std::optional<InputHandlerDesktop::KeyEvent> InputHandlerDesktop::getKeyEvent() {
    if (mKeyEventQueue_.size() > 0) {
        KeyEvent e = mKeyEventQueue_.front();
        mKeyEventQueue_.pop();
        return e;
    } else {
        return std::nullopt;
    }
}

void InputHandlerDesktop::onCharInput(unsigned int codepoint) {
    mCharEventQueue_.push(codepoint);
    while (mCharEventQueue_.size() > kMaxQueueSize) mCharEventQueue_.pop();
}

std::optional<unsigned int> InputHandlerDesktop::getCharEvent() {
    if (mCharEventQueue_.size() > 0) {
        unsigned int c = mCharEventQueue_.front();
        mCharEventQueue_.pop();
        return c;
    }
    return std::nullopt;
}

void InputHandlerDesktop::clearQueuedInput() {
    std::queue<KeyEvent>().swap(mKeyEventQueue_);
    std::queue<unsigned int>().swap(mCharEventQueue_);
}
// END KEYBOARD

// START MOUSE

bool InputHandlerDesktop::isMouseButtonPressed(MouseEvent::Button button) {
    return mMouseStates_[static_cast<int>(button)];
}

void InputHandlerDesktop::onMousePress(MouseEvent::Button button) {
    mMouseStates_[static_cast<int>(button)] = true;
    
    mMouseEventQueue_.push(MouseEvent(
        MouseEvent::Type::PRESS,
        button,
        mMousePosition_
    ));

    trimBuffer(mMouseEventQueue_);
}

void InputHandlerDesktop::onMouseRelease(MouseEvent::Button button) {
    mMouseStates_[static_cast<int>(button)] = false;
    
    mMouseEventQueue_.push(MouseEvent(
        MouseEvent::Type::RELEASE,
        button,
        mMousePosition_
    ));

    trimBuffer(mMouseEventQueue_);
}

void InputHandlerDesktop::onMouseMove(int x, int y) {
    auto button = MouseEvent::Button::NONE;

    for (int i = 0; i < static_cast<int>(MouseEvent::Button::NUM_BUTTONS); ++i) {
        if (mMouseStates_[i]) {
            button = static_cast<MouseEvent::Button>(i);
            break;
        }
    }
    mMousePosition_ = {x, y};
    const MouseEvent move(MouseEvent::Type::MOVE, button, mMousePosition_);

    // A mouse sends far more moves than there are frames. Queued one by one they filled the
    // (short) queue between two frames and pushed the clicks and scrolls out of it; a run of
    // moves is worth only its last position, so the newest replaces the one before it.
    if (!mMouseEventQueue_.empty() &&
        mMouseEventQueue_.back().getType() == MouseEvent::Type::MOVE &&
        mMouseEventQueue_.back().getButton() == button) {
        mMouseEventQueue_.back() = move;
        return;
    }
    mMouseEventQueue_.push(move);
    trimBuffer(mMouseEventQueue_);
}

std::optional<InputHandlerDesktop::MouseEvent> InputHandlerDesktop::getMouseEvent() {
    if (mMouseEventQueue_.size() > 0) {
        MouseEvent e = mMouseEventQueue_.front();
        mMouseEventQueue_.pop();
        return e;
    } else {
        return std::nullopt;
    }
}

glm::ivec2 InputHandlerDesktop::getMousePosition() {
    return mMousePosition_;
}

void InputHandlerDesktop::onMouseWheel(float yOffset) {
    auto button = MouseEvent::Button::NONE;

    mMouseEventQueue_.push(MouseEvent(
        (yOffset > 0) ?
            MouseEvent::Type::SCROLL_UP :
            MouseEvent::Type::SCROLL_DOWN,
        button,
        mMousePosition_
    ));
    trimBuffer(mMouseEventQueue_);
}

// END MOUSE

template<typename T>
void InputHandlerDesktop::trimBuffer(T& eventQueue) {
    // NOTE: must take the queue BY REFERENCE. Taking it by value (the old bug)
    // trimmed a throwaway copy, so the real queue was never capped: every
    // mouse-move event grew it and copied the whole growing queue, degrading
    // to O(N) per event (visible as FPS dropping during a long mouse drag).
    while (eventQueue.size() > kMaxQueueSize) {
        eventQueue.pop();
    }
}

// Explicit instantiate template for expected types
template void InputHandlerDesktop::InputHandlerDesktop::trimBuffer(std::queue<KeyEvent>& eventQueue);
template void InputHandlerDesktop::InputHandlerDesktop::trimBuffer(std::queue<MouseEvent>& eventQueue);

} // namespace clay

#endif // CLAY_PLATFORM_DESKTOP