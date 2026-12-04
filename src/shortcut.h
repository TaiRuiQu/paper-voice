#pragma once
#include <windows.h>

namespace pv {
// A chord fires on the last release. Another key turns Ctrl+Shift+X into an
// ordinary application shortcut, and repeated make events cannot re-arm it.
// Left Shift never blocks it: held at any point during the chord, it sets plain.
class RightChord {
    bool ctrl{}, shift{}, armed{}, blocked{}, left{}, withLeft{};
public:
    bool plain{};  // the chord that last fired had Left Shift held
    bool input(USHORT key, USHORT scan, USHORT flags, bool otherModifierDown = false) {
        const bool up = (flags & RI_KEY_BREAK) != 0;
        if (key == VK_LSHIFT || (key == VK_SHIFT && scan == 0x2A)) {
            left = !up;
            if (left && (ctrl || shift)) withLeft = true;
            return false;
        }
        const bool rightCtrl = key == VK_RCONTROL || (key == VK_CONTROL && (flags & RI_KEY_E0));
        const bool rightShift = key == VK_RSHIFT || (key == VK_SHIFT && scan == 0x36);
        if (!rightCtrl && !rightShift) {
            if (!up && (ctrl || shift)) blocked = true;
            return false;
        }
        bool& held = rightCtrl ? ctrl : shift;
        if (held == !up) return false;
        held = !up;
        if (left) withLeft = true;
        if (otherModifierDown) blocked = true;
        if (ctrl && shift && !blocked) armed = true;
        if (ctrl || shift) return false;
        bool fire = armed && !blocked;
        if (fire) plain = withLeft;
        armed = blocked = withLeft = false;
        return fire;
    }
};
}
