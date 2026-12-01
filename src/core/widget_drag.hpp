#pragma once
#include "core/usage.hpp"
#include <algorithm>
#include <cmath>

namespace usage {
// Pointer handling shared by the widget hosts. A left press on a resize edge
// resizes the widget; elsewhere it moves the widget once the pointer travels
// past the drag threshold, and is a click otherwise. Distances are in DIPs.
inline constexpr float drag_threshold = 4.f, resize_grip = 4.f;

enum ResizeEdge { ResizeNone = 0, ResizeLeft = 1, ResizeRight = 2, ResizeTop = 4, ResizeBottom = 8 };

// A docked widget takes its height from the panel, so only its sides resize.
inline int resize_edges(int x, int y, int width, int height, int grip, bool docked) {
    if (x < 0 || y < 0 || x >= width || y >= height)
        return ResizeNone;
    int edges = x < grip ? ResizeLeft : (x >= width - grip ? ResizeRight : ResizeNone);
    if (!docked)
        edges |= y < grip ? ResizeTop : (y >= height - grip ? ResizeBottom : ResizeNone);
    return edges;
}

// Clamp size before moving the origin, keeping the opposite edge anchored.
inline Rect resize_bounds(Rect start, int edges, int dx, int dy,
                          int min_width, int max_width, int min_height, int max_height) {
    Rect result = start;
    if (edges & (ResizeLeft | ResizeRight)) {
        result.width = std::clamp(start.width + ((edges & ResizeLeft) ? -dx : dx), min_width, max_width);
        if (edges & ResizeLeft)
            result.x = start.right() - result.width;
    }
    if (edges & (ResizeTop | ResizeBottom)) {
        result.height = std::clamp(start.height + ((edges & ResizeTop) ? -dy : dy), min_height, max_height);
        if (edges & ResizeTop)
            result.y = start.bottom() - result.height;
    }
    return result;
}

// A left press on the widget, from the button going down until it comes up.
struct WidgetPress {
    // Where it was pressed, in the widget and on the screen.
    int x{}, y{}, root_x{}, root_y{};
    // The widget's bounds when pressed.
    Rect start{};
    // The resize edges under the press; none moves the widget or clicks it.
    int edges{};
    bool dragging{};
    // Resizing or moving rather than clicking; the hover card stays hidden.
    bool adjusting() const {
        return edges || dragging;
    }
    // Whether the pointer at (to_x, to_y) has travelled far enough to move the widget.
    bool past_threshold(int to_x, int to_y, float scale) const {
        return std::hypot(to_x - root_x, to_y - root_y) > drag_threshold * scale;
    }
};
} // namespace usage
