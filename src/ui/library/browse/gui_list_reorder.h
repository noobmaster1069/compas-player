#ifndef GUI_LIST_REORDER_H
#define GUI_LIST_REORDER_H

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#define GUI_LIST_REORDER_MAX_ROWS 200

typedef struct gui_list_reorder_state gui_list_reorder_state_t;
struct gui_list_reorder_state {
    lv_obj_t * list;
    lv_obj_t ** rows;
    int row_capacity;
    int ids[GUI_LIST_REORDER_MAX_ROWS];
    int count;
    int drag_id;
    int drag_count;
    int32_t pointer_y;
    lv_indev_t * indev;
    lv_timer_t * timer;
    bool active;
    bool list_was_scrollable;
    bool changed;
    int row_base_index;
    /* Set when a drag commits: the held row's slot before and after the move
     * (positions in ids[], which already holds the new order by then). */
    int drag_from;
    int drag_to;
    void (*prepare)(gui_list_reorder_state_t * state, int id);
    void (*commit)(gui_list_reorder_state_t * state);
    void (*restore)(gui_list_reorder_state_t * state);
};

/* Hold-and-drag: holding a row (or whatever object forwards its events here)
 * picks it up. It pops and jiggles, follows the finger, the other rows slide
 * out of its way, and the list scrolls itself near the top/bottom edge. Rows
 * move by style translation while held; the children are only reordered on
 * release, just before commit(). Register this on the row's LV_EVENT_ALL, and
 * use LV_EVENT_SHORT_CLICKED (not CLICKED) for the row's own tap action, since
 * LVGL sends CLICKED after a long press too. */
void gui_list_reorder_event(gui_list_reorder_state_t * state, int id, lv_event_t * e);
void gui_list_reorder_finish(gui_list_reorder_state_t * state, bool commit);
/* Forget a drag in flight without touching any object (a row is being deleted). */
void gui_list_reorder_abort(gui_list_reorder_state_t * state);
void gui_list_reorder_row_stop_translate(lv_obj_t * row);

#endif
