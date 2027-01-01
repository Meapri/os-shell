// remap   an X11 window that is hidden and shown again, the way programs with "close to tray" do it: the
// window stays the same one for the compositor. It starts shown and changes with every SIGUSR1.
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

static volatile sig_atomic_t turns;
static void turn(int signal) { (void)signal, ++turns; }

int main(void) {
    xcb_connection_t *x = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(x)) return 1;
    const xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(x)).data;
    const xcb_window_t window = xcb_generate_id(x);
    const uint32_t values[] = {screen->white_pixel, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE};
    xcb_create_window(x, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, 500, 300, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
                      XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
    xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 12, "remap\0remap");
    xcb_change_property(x, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 5, "remap");
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = turn;
    sigaction(SIGUSR1, &action, NULL);
    xcb_map_window(x, window);
    xcb_flush(x);
    for (int done = 0;;) {
        if (done == turns) usleep(20000);
        for (; done < turns; ++done) done % 2 ? xcb_map_window(x, window) : xcb_unmap_window(x, window);
        xcb_flush(x);
        xcb_generic_event_t *event;
        while ((event = xcb_poll_for_event(x))) {
            if ((event->response_type & 127) == XCB_BUTTON_PRESS) (void)!write(1, "press\n", 6);
            if ((event->response_type & 127) == XCB_BUTTON_RELEASE) (void)!write(1, "release\n", 8);
            free(event);
        }
        if (xcb_connection_has_error(x)) return 0;
    }
}
