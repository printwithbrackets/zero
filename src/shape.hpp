#pragma once
// hitbox shapes, in "forwards, up" coordinates measured from the player
#include <algorithm>

namespace zero {
    struct Shape {
        enum Form { BOX, CIRCLE, SLOPE };
        float left, right, low, high;
        Form form = BOX;
        // slopes only: which corner holds the right angle (+1 or -1 on each axis)
        float sx = 1.f, sy = -1.f;

        // does the rectangle x0..x1, y0..y1 touch this shape?
        bool overlaps(float x0, float x1, float y0, float y1) const {
            if (x1 <= left || x0 >= right || y1 <= low || y0 >= high) return false;
            if (form == BOX) return true;
            float w = right - left, h = high - low;
            if (form == CIRCLE) {
                float cx = left + w / 2.f, cy = low + h / 2.f, r = w / 2.f;
                float dx = cx - std::clamp(cx, x0, x1), dy = cy - std::clamp(cy, y0, y1);
                return dx * dx + dy * dy < r * r;
            }
            // slope: check the corner of the rectangle that reaches furthest into the triangle
            float x = std::clamp(sx > 0.f ? x1 : x0, left, right);
            float y = std::clamp(sy > 0.f ? y1 : y0, low, high);
            float u = (x - left) / w, v = (y - low) / h;
            return (sx > 0.f ? u : 1.f - u) + (sy > 0.f ? v : 1.f - v) > 1.f;
        }

        // height of the surface you would stand on at x
        float top(float x) const {
            if (form != SLOPE || sy > 0.f) return high;
            float u = std::clamp((x - left) / (right - left), 0.f, 1.f);
            return low + (high - low) * (sx > 0.f ? u : 1.f - u);
        }
    };
}
