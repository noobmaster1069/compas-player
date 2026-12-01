#include "gui_list_reorder.h"
#include "gui_list_reorder_math.h"
#include "../../../core/system/runtime/board_config.h"
#include "../../shell/gui_shell.h"
#include <string.h>

/* ---- Hold-and-drag reordering ----------------------------------------------
 *
 * Mechanics, and why they are this way:
 *  - While a row is held the rows are moved with style translation, not by
 *    reordering children, so the flex layout never changes under the finger.
 *    Where the held row would land comes from gui_list_reorder_math.h (the
 *    rows' centre lines). The children are reordered once, on release, just
 *    before commit().
 *  - LVGL draws later children over earlier ones, so the held row would slide
 *    under the rows below it. It is moved to be the last child while held, and
 *    a transparent spacer of its size keeps its old place in the layout. Both
 *    are undone on release, before the children are reordered.
 *  - The list's SCROLLABLE flag is removed for the duration, or LVGL would turn
 *    the finger's movement into a list scroll (programmatic scrolling still
 *    works). GESTURE_BUBBLE is removed from the held row and the press is
 *    claimed, so the swipe-back / swipe-to-player detectors ignore a drag that
 *    drifts sideways.
 *  - Fixed children between the rows (section headings) keep their own slots:
 *    the gap after each slot is measured, and the final child order puts rows
 *    back only into the child indices the rows occupied.
 *  - One drag at a time (one pointer), so the scratch geometry is file-scope. */

#define REORDER_TICK_MS      25
#define REORDER_EDGE_PX      BOARD_SCALE_PX(120)
#define REORDER_MAX_STEP_PX  BOARD_SCALE_PX(26)
#define REORDER_POP_SCALE    266 /* 256 = normal size */
#define REORDER_JIGGLE_PX    3
#define REORDER_JIGGLE_MS    90

static struct {
    gui_list_reorder_geo_t geo[GUI_LIST_REORDER_MAX_ROWS];  /* list-content space, parallel to state->ids */
    int32_t gap_after[GUI_LIST_REORDER_MAX_ROWS];
    int32_t applied_y[GUI_LIST_REORDER_MAX_ROWS];           /* translate_y currently set */
    int from_pos;
    int target_pos;
    int32_t grab_offset;    /* pointer y minus the held row's centre, at pickup */
    int32_t held_base_top;  /* content-space top of the held row once it is the last child */
    uint32_t orig_index;    /* the held row's child index before it was moved to the end */
    bool held_had_bubble;
    lv_obj_t * held;
    lv_obj_t * spacer;
} drag;

static void gui_list_reorder_row_translate_anim_cb(void * var, int32_t value) {
    lv_obj_t * row = var;
    if (row) lv_obj_set_style_translate_y(row, value, 0);
}

static void gui_list_reorder_jiggle_cb(void * var, int32_t value) {
    lv_obj_set_style_translate_x((lv_obj_t *)var, value, 0);
}

void gui_list_reorder_row_stop_translate(lv_obj_t * row) {
    if (!row) return;
    lv_anim_delete(row, gui_list_reorder_row_translate_anim_cb);
    lv_obj_set_style_translate_y(row, 0, 0);
}

static bool gui_list_reorder_pointer(const gui_list_reorder_state_t * state, lv_point_t * p) {
    if (!state->indev) return false;
    lv_indev_get_point(state->indev, p);
    return true;
}

static void gui_list_reorder_set_translate(gui_list_reorder_state_t * state, int pos, int32_t y) {
    if (drag.applied_y[pos] == y) return;
    drag.applied_y[pos] = y;
    lv_obj_t * row = state->rows[state->ids[pos]];
    if (row) lv_obj_set_style_translate_y(row, y, 0);
}

/* Puts the held row under the finger and slides the others to make room. */
static void gui_list_reorder_update(gui_list_reorder_state_t * state) {
    if (!state->active) return;
    lv_point_t p;
    if (!gui_list_reorder_pointer(state, &p)) return;
    state->pointer_y = p.y;

    int count = state->count;
    int32_t scroll = lv_obj_get_scroll_y(state->list);
    int32_t centre_screen = p.y - drag.grab_offset;
    int target = gui_list_reorder_target_pos(drag.geo, count, drag.from_pos, centre_screen + scroll);
    drag.target_pos = target;
    state->changed = target != drag.from_pos;

    int32_t offsets[GUI_LIST_REORDER_MAX_ROWS];
    gui_list_reorder_shift_offsets(drag.geo, count, drag.from_pos, target, drag.gap_after, offsets);
    for (int i = 0; i < count; ++i) {
        if (i == drag.from_pos) {
            int32_t want_top = centre_screen - drag.geo[i].height / 2;
            gui_list_reorder_set_translate(state, i, want_top - (drag.held_base_top - scroll));
        } else {
            gui_list_reorder_set_translate(state, i, offsets[i]);
        }
    }
}

/* Puts the children into the order now in state->ids. `slots` holds the child
 * indices the rows occupied before the move, ascending; placing rows into them
 * one by one leaves every fixed child where it was. */
static void gui_list_reorder_apply_order(gui_list_reorder_state_t * state, const int * slots) {
    for (int i = 0; i < state->count; ++i)
        lv_obj_move_to_index(state->rows[state->ids[i]], slots[i]);
    lv_obj_update_layout(state->list);
}

void gui_list_reorder_abort(gui_list_reorder_state_t * state) {
    if (!state) return;
    if (state->timer) { lv_timer_delete(state->timer); state->timer = NULL; }
    if (state->active) {
        if (drag.held) lv_anim_delete(drag.held, gui_list_reorder_jiggle_cb);
        memset(&drag, 0, sizeof(drag));
    }
    state->active = false;
    state->drag_id = -1;
    state->indev = NULL;
    state->list_was_scrollable = false;
    state->changed = false;
}

void gui_list_reorder_finish(gui_list_reorder_state_t * state, bool commit) {
    if (!state) return;
    if (state->timer) { lv_timer_delete(state->timer); state->timer = NULL; }
    if (!state->active) {
        if (state->rows && state->row_capacity > 0 &&
            state->row_capacity <= GUI_LIST_REORDER_MAX_ROWS)
            for (int id = 0; id < state->row_capacity; ++id)
                gui_list_reorder_row_stop_translate(state->rows[id]);
        return;
    }
    int from = drag.from_pos;
    int to = drag.target_pos;
    bool should_commit = commit && to != from;
    lv_obj_t * held = drag.held;
    lv_obj_t * spacer = drag.spacer;
    uint32_t orig_index = drag.orig_index;
    bool had_bubble = drag.held_had_bubble;
    bool list_ok = state->list && lv_obj_is_valid(state->list);
    bool was_scrollable = state->list_was_scrollable;

    /* Put everything back as it was. */
    if (list_ok) {
        if (spacer && lv_obj_is_valid(spacer)) lv_obj_delete(spacer);
        if (held && lv_obj_is_valid(held)) {
            lv_anim_delete(held, gui_list_reorder_jiggle_cb);
            lv_obj_set_style_translate_x(held, 0, 0);
            lv_obj_set_style_transform_scale(held, 256, 0);
            lv_obj_clear_state(held, LV_STATE_USER_1);
            if (had_bubble) lv_obj_add_flag(held, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_move_to_index(held, (int32_t)orig_index);
        }
        for (int i = 0; i < state->count; ++i) {
            lv_obj_t * row = state->rows[state->ids[i]];
            if (row && lv_obj_is_valid(row)) lv_obj_set_style_translate_y(row, 0, 0);
        }
        if (was_scrollable) lv_obj_add_flag(state->list, LV_OBJ_FLAG_SCROLLABLE);
    }

    int slots[GUI_LIST_REORDER_MAX_ROWS];
    if (should_commit && list_ok)
        for (int i = 0; i < state->count; ++i) slots[i] = (int)lv_obj_get_index(state->rows[state->ids[i]]);
    int moved_id = state->ids[from];
    if (should_commit) {
        if (to > from) memmove(&state->ids[from], &state->ids[from + 1], (size_t)(to - from) * sizeof(int));
        else memmove(&state->ids[to + 1], &state->ids[to], (size_t)(from - to) * sizeof(int));
        state->ids[to] = moved_id;
        state->drag_from = from;
        state->drag_to = to;
        if (list_ok) gui_list_reorder_apply_order(state, slots);
    }

    memset(&drag, 0, sizeof(drag));
    state->active = false;
    state->drag_id = -1;
    state->indev = NULL;
    state->list_was_scrollable = false;
    state->changed = false;
    if (!should_commit) {
        if (state->rows && state->row_capacity > 0 && state->row_capacity <= GUI_LIST_REORDER_MAX_ROWS)
            for (int id = 0; id < state->row_capacity; ++id)
                gui_list_reorder_row_stop_translate(state->rows[id]);
        if (state->restore) state->restore(state);
    } else if (state->commit) {
        /* Detach the drag before adapters can rebuild or delete its UI. */
        state->commit(state);
    }
}

static void gui_list_reorder_timer_cb(lv_timer_t * timer) {
    gui_list_reorder_state_t * state = lv_timer_get_user_data(timer);
    if (!state || !state->active || !state->list) return;
    if (!lv_obj_is_valid(state->list)) { gui_list_reorder_abort(state); return; }
    if (lv_obj_get_screen(state->list) != lv_screen_active() || !state->indev ||
        lv_indev_get_state(state->indev) != LV_INDEV_STATE_PRESSED) {
        gui_list_reorder_finish(state, false);
        return;
    }
    lv_point_t p;
    if (gui_list_reorder_pointer(state, &p)) {
        lv_area_t list_area;
        lv_obj_get_coords(state->list, &list_area);
        int32_t step = gui_list_reorder_autoscroll_step(p.y, list_area.y1, list_area.y2,
                                                        REORDER_EDGE_PX, REORDER_MAX_STEP_PX);
        if (step != 0) {
            int32_t cur = lv_obj_get_scroll_y(state->list);
            int32_t max = cur + lv_obj_get_scroll_bottom(state->list);
            int32_t next = cur + step;
            if (next < 0) next = 0;
            if (next > max) next = max;
            if (next != cur) lv_obj_scroll_to_y(state->list, next, LV_ANIM_OFF);
        }
    }
    gui_list_reorder_update(state);
}

static void gui_list_reorder_begin(gui_list_reorder_state_t * state, int id) {
    if (!state || state->active || !state->prepare || !state->list || !state->rows) return;
    if (state->row_capacity < 1 || state->row_capacity > GUI_LIST_REORDER_MAX_ROWS) return;
    state->prepare(state, id);
    if (state->count < 2 || state->count > state->row_capacity ||
        state->count > GUI_LIST_REORDER_MAX_ROWS) return;
    int from = -1;
    bool seen[GUI_LIST_REORDER_MAX_ROWS] = { false };
    for (int i = 0; i < state->count; ++i) {
        int row_id = state->ids[i];
        if (row_id < 0 || row_id >= state->row_capacity || row_id >= GUI_LIST_REORDER_MAX_ROWS ||
            seen[row_id] || !state->rows[row_id] ||
            lv_obj_get_parent(state->rows[row_id]) != state->list) return;
        seen[row_id] = true;
        if (row_id == id) from = i;
    }
    if (from < 0) return;
    lv_indev_t * indev = lv_indev_active();
    if (!indev) return;

    /* Measure the untouched layout; the rows must read top to bottom in ids[]. */
    for (int i = 0; i < state->count; ++i) gui_list_reorder_row_stop_translate(state->rows[state->ids[i]]);
    lv_obj_update_layout(state->list);
    int32_t scroll = lv_obj_get_scroll_y(state->list);
    memset(&drag, 0, sizeof(drag));
    for (int i = 0; i < state->count; ++i) {
        lv_area_t a;
        lv_obj_get_coords(state->rows[state->ids[i]], &a);
        drag.geo[i].top = a.y1 + scroll;
        drag.geo[i].height = lv_area_get_height(&a);
        if (i > 0 && drag.geo[i].top < drag.geo[i - 1].top) { memset(&drag, 0, sizeof(drag)); return; }
    }
    for (int i = 0; i + 1 < state->count; ++i)
        drag.gap_after[i] = drag.geo[i + 1].top - (drag.geo[i].top + drag.geo[i].height);

    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_obj_t * held = state->rows[id];
    int32_t held_h = drag.geo[from].height;
    drag.from_pos = from;
    drag.target_pos = from;
    drag.held = held;
    drag.grab_offset = p.y - (drag.geo[from].top - scroll + held_h / 2);

    /* A spacer keeps the held row's place; the row itself goes last so it is
     * drawn over everything else. */
    drag.orig_index = lv_obj_get_index(held);
    drag.spacer = lv_obj_create(state->list);
    lv_obj_remove_style_all(drag.spacer);
    lv_obj_set_size(drag.spacer, lv_obj_get_width(held), lv_obj_get_height(held));
    lv_obj_remove_flag(drag.spacer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_to_index(drag.spacer, (int32_t)drag.orig_index);
    lv_obj_move_foreground(held);
    lv_obj_update_layout(state->list);
    lv_area_t held_area;
    lv_obj_get_coords(held, &held_area);
    drag.held_base_top = held_area.y1 + lv_obj_get_scroll_y(state->list);

    state->row_base_index = (int)drag.orig_index;
    state->active = true;
    state->drag_id = id;
    state->drag_count = state->count;
    state->indev = indev;
    state->pointer_y = p.y;
    state->changed = false;
    state->list_was_scrollable = lv_obj_has_flag(state->list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_stop_scroll_anim(state->list);
    lv_obj_remove_flag(state->list, LV_OBJ_FLAG_SCROLLABLE);
    drag.held_had_bubble = lv_obj_has_flag(held, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(held, LV_OBJ_FLAG_GESTURE_BUBBLE);
    gui_shell_claim_press_for_drag();
    lv_obj_add_state(held, LV_STATE_USER_1);

    /* Pop, then jiggle for as long as it is held. */
    lv_obj_set_style_transform_pivot_x(held, lv_obj_get_width(held) / 2, 0);
    lv_obj_set_style_transform_pivot_y(held, held_h / 2, 0);
    lv_obj_set_style_transform_scale(held, REORDER_POP_SCALE, 0);
    lv_anim_t jiggle;
    lv_anim_init(&jiggle);
    lv_anim_set_var(&jiggle, held);
    lv_anim_set_exec_cb(&jiggle, gui_list_reorder_jiggle_cb);
    lv_anim_set_values(&jiggle, -REORDER_JIGGLE_PX, REORDER_JIGGLE_PX);
    lv_anim_set_duration(&jiggle, REORDER_JIGGLE_MS);
    lv_anim_set_reverse_duration(&jiggle, REORDER_JIGGLE_MS);
    lv_anim_set_repeat_count(&jiggle, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&jiggle);

    gui_list_reorder_update(state);
    state->timer = lv_timer_create(gui_list_reorder_timer_cb, REORDER_TICK_MS, state);
}

void gui_list_reorder_event(gui_list_reorder_state_t * state, int id, lv_event_t * e) {
    if (!state || !e) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_LONG_PRESSED) {
        gui_list_reorder_begin(state, id);
    } else if (code == LV_EVENT_PRESSING && state->active && state->drag_id == id) {
        gui_list_reorder_update(state);
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) &&
               state->active && state->drag_id == id) {
        gui_list_reorder_finish(state, code == LV_EVENT_RELEASED);
    } else if (code == LV_EVENT_DELETE && state->active && state->drag_id == id) {
        /* The held row itself is being destroyed (screen torn down). */
        gui_list_reorder_abort(state);
    }
}
