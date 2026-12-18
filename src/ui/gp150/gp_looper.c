/* See gp_looper.h. */
#include "ui/gp150/gp_looper.h"
#include "engine/drums.h"
#include "engine/looper.h"
#include "platform/sdram.h"

struct gp_looper gp_looper SDRAM_BSS;

/* there are no drums here: a loop's beat would be the effects' tempo, with sync on */
void drums_clock(struct drum_clock *out)
{
    out->running = 0;
    out->beat = 0;
    out->beat_frames = 0.0f;
}

static void set(void) { looper_set(gp_looper.rec, gp_looper.play, gp_looper.post, 1); }

void gp_looper_init(void)
{
    looper_init();
    gp_looper = (struct gp_looper){ 100, 100, 0, 0, 0 };
    set();
}

void gp_looper_main(void)
{
    struct looper_status st;
    looper_status(&st);
    if (st.armed)
        looper_arm(0);
    else if (st.state == LOOP_EMPTY) {
        if (looper_auto())
            looper_arm(1);
        else
            looper_command(LOOP_CMD_REC);
    } else if (st.state == LOOP_PLAY)
        looper_command(LOOP_CMD_DUB);
    else                                /* recording or overdubbing closes into playing; stopped starts */
        looper_command(LOOP_CMD_PLAY);
}

void gp_looper_other(void)
{
    struct looper_status st;
    looper_status(&st);
    if (st.armed)
        looper_arm(0);
    else if (st.state == LOOP_STOPPED)
        looper_command(LOOP_CMD_PLAY);
    else if (st.state != LOOP_EMPTY)
        looper_command(LOOP_CMD_STOP);
}

void gp_looper_clear(void)
{
    looper_arm(0);
    looper_command(LOOP_CMD_CLEAR);
    gp_looper.rev = gp_looper.half = 0;
}

void gp_looper_click(int item)
{
    switch (item) {
    case LOOPER_REC_ITEM:   gp_looper_main(); break;
    case LOOPER_STOP_ITEM:  gp_looper_other(); break;
    case LOOPER_UNDO_ITEM:  looper_undo(); break;
    case LOOPER_CLEAR_ITEM: gp_looper_clear(); break;
    case LOOPER_HALF_ITEM:  looper_half(gp_looper.half = !gp_looper.half); break;
    case LOOPER_REV_ITEM:   looper_reverse(gp_looper.rev = !gp_looper.rev); break;
    case LOOPER_AUTO_ITEM:  looper_set_auto(!looper_auto()); break;
    }
}

static int32_t level(int32_t v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

void gp_looper_turn(int encoder, int steps)
{
    struct looper_status st;
    looper_status(&st);
    if (encoder == 1)
        gp_looper.rec = level(gp_looper.rec + steps);
    else if (encoder == 2)
        gp_looper.play = level(gp_looper.play + steps);
    else if (encoder == 3 && st.state == LOOP_EMPTY)
        gp_looper.post = steps > 0;
    set();
}
