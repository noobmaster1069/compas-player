#ifndef GUI_LIST_REORDER_MATH_H
#define GUI_LIST_REORDER_MATH_H

/* Pure geometry for the hold-and-drag reorder in gui_list_reorder.c. No LVGL
 * in here, so it can be compiled and tested on its own.
 *
 * Slots are the draggable rows in layout order, positioned by `top` and
 * `height` in one vertical coordinate space (list-content space, so scrolling
 * does not change them). gap_after[i] is the measured space between slot i and
 * slot i + 1 in the untouched layout; it includes any fixed child (a section
 * heading) sitting between them and stays with the slot, not with the row. */

#include <stdint.h>

typedef struct {
    int32_t top;
    int32_t height;
} gui_list_reorder_geo_t;

/* Where the held row would land if let go with its centre at `centre_y`: the
 * number of OTHER rows whose centres are above it. 0 is first, count - 1 last. */
static inline int gui_list_reorder_target_pos(const gui_list_reorder_geo_t * geo, int count, int from,
                                              int32_t centre_y) {
    int pos = 0;
    for (int i = 0; i < count; i++) {
        if (i == from) continue;
        if (geo[i].top + geo[i].height / 2 < centre_y) pos++;
    }
    return pos;
}

/* How far each row must be translated from its layout spot so the block reads
 * in the new order, with the held row taken out of `from` and put at `target`.
 * offsets[from] is 0: the held row follows the finger instead. Rows of
 * different heights are handled. */
static inline void gui_list_reorder_shift_offsets(const gui_list_reorder_geo_t * geo, int count, int from,
                                                  int target, const int32_t * gap_after, int32_t * offsets) {
    int32_t cursor = geo[0].top;
    int next = 0;
    for (int p = 0; p < count; p++) {
        int r;
        if (p == target) {
            r = from;
        } else {
            if (next == from) next++;
            r = next++;
        }
        offsets[r] = (r == from) ? 0 : cursor - geo[r].top;
        cursor += geo[r].height + (p + 1 < count ? gap_after[p] : 0);
    }
}

/* Scroll step while a row is held near the top or bottom edge of the list: 0
 * away from the edges, ramping up to max_step at the edge (and beyond it).
 * Negative scrolls up. */
static inline int32_t gui_list_reorder_autoscroll_step(int32_t pointer_y, int32_t list_top, int32_t list_bottom,
                                                       int32_t edge, int32_t max_step) {
    if (edge <= 0) return 0;
    if (pointer_y < list_top + edge) {
        int32_t depth = list_top + edge - pointer_y;
        if (depth > edge) depth = edge;
        return -(int32_t)(((int64_t)max_step * depth) / edge) - 1;
    }
    if (pointer_y > list_bottom - edge) {
        int32_t depth = pointer_y - (list_bottom - edge);
        if (depth > edge) depth = edge;
        return (int32_t)(((int64_t)max_step * depth) / edge) + 1;
    }
    return 0;
}

#endif /* GUI_LIST_REORDER_MATH_H */
