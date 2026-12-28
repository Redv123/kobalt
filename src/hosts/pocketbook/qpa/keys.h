#pragma once

#include <Qt>
#include <inkview.h>

namespace pocketbook {
inline int qtKey(int key)
{
    switch (key) {
    case IV_KEY_PREV:
    case IV_KEY_PREV2:
        return Qt::Key_PageUp;
    case IV_KEY_NEXT:
    case IV_KEY_NEXT2:
        return Qt::Key_PageDown;
    case IV_KEY_PLUS:
        return Qt::Key_VolumeUp;
    case IV_KEY_MINUS:
        return Qt::Key_VolumeDown;
    case IV_KEY_LEFT:
        return Qt::Key_Left;
    case IV_KEY_RIGHT:
        return Qt::Key_Right;
    case IV_KEY_UP:
        return Qt::Key_Up;
    case IV_KEY_DOWN:
        return Qt::Key_Down;
    case IV_KEY_OK:
        return Qt::Key_Return;
    case IV_KEY_MENU:
        return Qt::Key_Menu;
    case IV_KEY_BACK:
        return Qt::Key_Escape;
    default:
        return Qt::Key_unknown;
    }
}
} // namespace pocketbook
