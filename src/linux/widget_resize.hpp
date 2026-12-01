#pragma once
#include "core/usage.hpp"
#include <algorithm>

namespace usage::linux_host {
enum ResizeEdge { ResizeNone = 0, ResizeLeft = 1, ResizeRight = 2, ResizeTop = 4, ResizeBottom = 8 };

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
} // namespace usage::linux_host
