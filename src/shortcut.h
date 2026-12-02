#pragma once
#include <windows.h>

namespace pv {
// A chord fires on the last release. Another key turns Ctrl+Shift+X into an
// ordinary application shortcut, and repeated make events cannot re-arm it.
class RightChord {
    bool ctrl{}, shift{}, armed{}, blocked{};
public:
    bool input(USHORT key, USHORT scan, USHORT flags, bool otherModifierDown = false) {
        const bool up = (flags & RI_KEY_BREAK) != 0;
        const bool rightCtrl = key == VK_RCONTROL || (key == VK_CONTROL && (flags & RI_KEY_E0));
        const bool rightShift = key == VK_RSHIFT || (key == VK_SHIFT && scan == 0x36);
        if (!rightCtrl && !rightShift) {
            if (!up && (ctrl || shift)) blocked = true;
            return false;
        }
        bool& held = rightCtrl ? ctrl : shift;
        if (held == !up) return false;
        held = !up;
        if (otherModifierDown) blocked = true;
        if (ctrl && shift && !blocked) armed = true;
        if (ctrl || shift) return false;
        bool fire = armed && !blocked;
        armed = blocked = false;
        return fire;
    }
};
}
