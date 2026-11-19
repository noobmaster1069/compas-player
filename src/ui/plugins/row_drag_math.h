#ifndef ROW_DRAG_MATH_H
#define ROW_DRAG_MATH_H

/* Pure geometry for hold-and-drag reordering of plugin settings-list rows
 * (see "Hold-and-drag" in gui_plugins.c). No LVGL in here so it can be
 * compiled and tested on its own.
 *
 * Rows are the draggable ones only, in layout order, positioned by `top` and
 * `height` in any one vertical coordinate space (the code uses list-content
 * space so scrolling doesn't change them). The draggable rows are assumed to
 * be contiguous, separated by the same `gap`. */

#include <stdint.h>

typedef struct {
    int32_t top;
    int32_t height;
} row_drag_row_t;

/* Where the dragged row would land if let go with its centre at `centre_y`:
 * the number of OTHER rows whose centres are above it. So it sits between the
 * two rows whose centre lines it is between: 0 is first, count-1 is last. */
static inline int row_drag_target_pos(const row_drag_row_t * rows, int count, int from, int32_t centre_y) {
    int pos = 0;
    for (int i = 0; i < count; i++) {
        if (i == from) continue;
        if (rows[i].top + rows[i].height / 2 < centre_y) pos++;
    }
    return pos;
}

/* How far each row must be moved (a vertical translation) from its layout
 * spot so the block reads in the new order, with the dragged row taken out of
 * `from` and put at `target`. offsets[from] is 0: the dragged row follows the
 * finger instead. Works for rows of different heights. */
static inline void row_drag_shift_offsets(const row_drag_row_t * rows, int count, int from, int target,
                                          int32_t gap, int32_t * offsets) {
    int32_t cursor = rows[0].top;
    int next = 0;
    for (int p = 0; p < count; p++) {
        int r;
        if (p == target) {
            r = from;
        } else {
            if (next == from) next++;
            r = next++;
        }
        offsets[r] = (r == from) ? 0 : cursor - rows[r].top;
        cursor += rows[r].height + gap;
    }
}

/* Scroll step for auto-scrolling while a row is held near the top or bottom
 * of the list: 0 away from the edges, ramping up to max_step at the edge (and
 * beyond it). Negative scrolls up. */
static inline int32_t row_drag_autoscroll_step(int32_t pointer_y, int32_t list_top, int32_t list_bottom,
                                               int32_t edge, int32_t max_step) {
    if (edge <= 0) return 0;
    if (pointer_y < list_top + edge) {
        int32_t depth = list_top + edge - pointer_y;
        if (depth > edge) depth = edge;
        return -(int32_t) (((int64_t) max_step * depth) / edge) - 1;
    }
    if (pointer_y > list_bottom - edge) {
        int32_t depth = pointer_y - (list_bottom - edge);
        if (depth > edge) depth = edge;
        return (int32_t) (((int64_t) max_step * depth) / edge) + 1;
    }
    return 0;
}

#endif
