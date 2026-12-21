/*
 * ZenoxOS input test: reads unified keyboard/pointer events in ring 3.
 * Runs for a bounded window so the harness can inject events, validates the
 * event structures and the documented error behavior, and prints a summary.
 */
#include "zxlib.h"

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    (void)envp;

    zx_input_event_t evs[8];

    /* Invalid buffers/arguments are rejected. */
    long bad = zx_input_read((zx_input_event_t *)0x1000, 4);
    if (bad != -ZX_EFAULT) {
        printf("inptest: FAIL bad pointer -> %ld\n", bad);
        return 1;
    }
    if (zx_input_read(evs, 0) != -ZX_EINVAL) {
        printf("inptest: FAIL zero max accepted\n");
        return 1;
    }
    if (zx_input_read(0, 4) != -ZX_EINVAL) {
        printf("inptest: FAIL null buffer accepted\n");
        return 1;
    }

    int keys = 0;
    int moves = 0;
    int buttons = 0;
    int errors = 0;
    int last_x = -1;
    int last_y = -1;

    /* ~4 s window: 400 polls with a one-tick sleep. */
    for (int i = 0; i < 400; i++) {
        const long n = zx_input_read(evs, 8);
        if (n < 0) {
            printf("inptest: FAIL input error %ld\n", n);
            return 1;
        }
        for (long k = 0; k < n; k++) {
            const zx_input_event_t *e = &evs[k];
            if (e->type == ZX_INPUT_KEY) {
                keys++;
            } else if (e->type == ZX_INPUT_POINTER) {
                if (e->x < 0 || e->y < 0) {
                    errors++;
                }
                moves++;
                last_x = e->x;
                last_y = e->y;
            } else if (e->type == ZX_INPUT_BUTTON) {
                if ((e->code & (ZX_BTN_LEFT | ZX_BTN_RIGHT | ZX_BTN_MIDDLE)) == 0) {
                    errors++;
                }
                buttons++;
            } else {
                errors++;
            }
        }
        zx_sleep(1);
    }

    printf("inptest: summary key=%d move=%d button=%d x=%d y=%d errors=%d\n",
           keys, moves, buttons, last_x, last_y, errors);
    return errors == 0 ? 0 : 1;
}
