/* See gp_app.h. */
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_midi.h"
#include "ui/gp150/gp_eq.h"
#include "ui/gp150/gp_battery.h"
#include "ui/gp150/gp_looper.h"
#include "ui/i18n.h"
#include "engine/chain.h"
#include "model/route.h"
#include <string.h>

#define FAST_MS 60                      /* detents closer than this on a range of more than 200 steps */
#define FAST_STEPS 20
#define LOAD_MS 150                     /* the highlight rests this long on a model before it is loaded */
#define KEEP_MS 2000                    /* a preset in use this long is the one of the next start */

struct gp_state gp_state;
struct gp_status gp_status;

static struct {
    int home_focus;
    int e0, e0_held, back, back_held, edit, save;
    int from_screen, from_focus;        /* what the list and save screens go back to */
    char name_before[GP_NAME_MAX + 1];
    int from;                           /* the place the picked block came from */
    int tuner_from, tuner_focus;        /* what the tuner goes back to */
    int was_model, pending;             /* models screen: what BACK brings back; a load waits */
    int at_place, replaced, sel_before; /* adding a block: its place, what was there (-1: nothing) and its menu */
    int menu_before;
    float was_value[GP_PARAMS_MAX];
    uint32_t cursor_at;
    int kept, seen;                     /* the preset in the settings, and the one last found in use */
    uint32_t seen_at;
    int active;                         /* a control was touched since the last gp_app_keys */
    int tempo_high;                     /* CC 68 */
    int pedal_from;                     /* learning: where the pedal was */
    int controls_home, global_home;     /* CONTROLES / GLOBAL were opened from the home screen: BACK goes there */
    uint32_t e0_at, back_at, turned_at[4];
    uint32_t now, tap_at;               /* the last poll; the last tap of the tempo, 0 = none */
} s;

static void recall(int n);
static void add(int place);
static void step_block(int dir);
static void open_screen(int screen, int focus);
static void close_screen(void);
static void save(void);
static void open_save(void);
static int name_length(void);
static void type_key(int i);
static void open_menu(void);
static void global_click(void);
static void open_tuner(void);
static void set_bpm(int bpm);
static void tap(uint32_t now);
static void toggle_stomp(void);
static void set_feet(int mode);
static void run_scene(int scene);
static int typing(void);
static void settle(void);
static void settled(void);
static void link_touched(int was_global);
static void close_tuner(void);
static void go_full(void);

static int block_at(const int32_t *chain, int place)
{
    int b = chain[place];
    return b >= 0 && gp_fx_models(b) ? b : -1;        /* a block without models only takes a place */
}

int gp_app_blocks(void)
{
    int n = 0;
    for (int i = 0; i < GP_PLACES; i++)
        n += block_at(gp_state.chain, i) >= 0;
    return n;
}

int gp_app_block(int k)
{
    for (int i = 0; i < GP_PLACES; i++) {
        int b = block_at(gp_state.chain, i);
        if (b >= 0 && !k--)
            return b;
    }
    return 0;
}

static int rank(int block)
{
    for (int k = 0; k < gp_app_blocks(); k++)
        if (gp_app_block(k) == block)
            return k;
    return 0;
}

int gp_app_place(int block)
{
    for (int i = 0; i < GP_PLACES; i++)
        if (block_at(gp_state.chain, i) == block)
            return i;
    return -1;
}

int gp_app_ordinal(int block)
{
    int menu = gp_fx_menu(block), n = 0, at = 0;
    for (int i = 0; i < GP_PLACES; i++) {
        int b = gp_state.chain[i];
        if (b >= 0 && gp_fx_menu(b) == menu) {
            n++;
            if (b == block)
                at = n;
        }
    }
    return n > 1 ? at : 0;
}

int gp_app_battery(int mv) { return gp_battery_soc(mv); }

/* The chain's DSP with `block` on at `cost` (block -1: as it is). wavebox runs the two lanes of a parallel or dual
   routing on two cores: what counts is what both share plus the heavier lane. */
static int cost_with(int block, int cost)
{
#ifdef WAVEOD_A64
    int a = 0, b = 0, both = 0;
    for (int i = 0; i < GP_PLACES; i++) {
        const int k = block_at(gp_state.chain, i);
        if (k < 0 || (k != block && !gp_state.on[k]))
            continue;
        const int c = k == block ? cost : gp_fx_cost(k), col = i % ROUTE_COLS;
        if (gp_state.route_mode == ROUTE_SERIAL || (i < ROUTE_COLS && col < gp_state.split) ||
            (i < ROUTE_COLS && gp_state.route_mode == ROUTE_PARALLEL && col >= gp_state.merge))
            both += c;
        else if (i < ROUTE_COLS)
            a += c;
        else
            b += c;
    }
    return both + (a > b ? a : b);
#else
    int sum = 0;
    for (int k = 0; k < gp_app_blocks(); k++) {
        const int b = gp_app_block(k);
        sum += b == block ? cost : gp_state.on[b] ? gp_fx_cost(b) : 0;
    }
    return sum;
#endif
}

int gp_app_cost(void) { return cost_with(-1, 0); }

void gp_app_view(int32_t out[GP_PLACES])
{
    for (int i = 0; i < GP_PLACES; i++)
        out[i] = gp_state.chain[i];
    if (!gp_state.moving)
        return;
    int32_t picked = out[s.from];
    int step = gp_state.at > s.from ? 1 : -1;           /* the places between move one towards where it was */
    for (int i = s.from; i != gp_state.at; i += step)
        out[i] = out[i + step];
    out[gp_state.at] = picked;
}

/* the chain changed: tell whoever runs the effects, and keep a selected block that is in it */
/* the chain as waveod's routing sees it: each block in the cell of its place */
static struct preset *routed(void)
{
    static struct preset p;             /* too large for the stack */
    struct preset_route *r = &p.route;
    memset(r, 0, sizeof *r);
    memset(r->cell, -1, sizeof r->cell);
    r->mode = (uint8_t)gp_state.route_mode;
    r->split = (uint8_t)gp_state.split;
    r->merge = (uint8_t)gp_state.merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        r->joint[k] = (uint8_t)gp_state.joint[k];
    for (int i = 0; i < GP_PLACES; i++) {
        int b = block_at(gp_state.chain, i);
        if (b >= 0)
            r->cell[b] = (int8_t)i;
    }
    route_apply_order(&p);
    return &p;
}

static void send_order(void)
{
    const struct preset *p = routed();
    struct chain_prog prog;
    uint8_t order[GP_BLOCKS];
    for (int k = 0; k < p->count; k++)
        order[k] = (uint8_t)p->order[k];
    route_program(p, &prog);
    gp_fx_order(order, p->count, &prog);
}

static void chain_changed(void)
{
    gp_state.changed = 1;
    gp_fx_mute(1);
    send_order();
    gp_fx_mute(0);
    if (gp_app_place(gp_state.sel) < 0)
        gp_state.sel = gp_app_block(0);
}

static void select(int block)
{
    if (block != gp_state.sel)
        gp_state.row = 0;
    gp_state.sel = block;
}

static void toggle(int block)
{
    if (!gp_state.on[block] && cost_with(block, gp_fx_cost(block)) > 100) {
        gp_state.full = 1;
        return;
    }
    gp_state.on[block] = !gp_state.on[block];
    gp_fx_enable(block, gp_state.on[block]);
    gp_state.changed = 1;
}

static int items(void);

static int lv_strcmp_gp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a != *b;
}

/* the block under the highlight, -1 = none */
static int focus_block(void)
{
    int f = gp_state.focus;
    if (gp_state.screen == GP_HOME)
        return -1;                      /* its chain only shows */
    return f < EDIT_PLACE + GP_PLACES ? block_at(gp_state.chain, f - EDIT_PLACE) : -1;
}

int gp_app_shown(void)
{
    int b = gp_state.screen == GP_EDIT ? focus_block() : -1;
    return b >= 0 ? b : gp_state.sel;
}

int gp_app_rows(void)
{
    int n = gp_fx_params(gp_app_shown());
    return n > 3 ? (n + 2) / 3 : 1;                         /* pages */
}

int gp_app_row(void) { return gp_app_shown() == gp_state.sel ? gp_state.row : 0; }

static int items(void)
{
    switch (gp_state.screen) {
    case GP_HOME:     return HOME_ITEMS;
    case GP_MENU:     return MENU_ITEMS;
    case GP_FULL:     return FULL_ROW + gp_app_rows();
    case GP_CONTROLS: return gp_app_blocks() ? gp_app_blocks() : 1;
    case GP_SAVE:     return SAVE_ITEMS;
    case GP_GLOBAL:   return GLOBAL_ITEMS;
    case GP_EDIT:     return EDIT_ITEMS;
    case GP_MIDI:     return gp_midi_items();
    case GP_EQ_SCREEN: return EQ_ITEMS;
    case GP_LOOPER:   return LOOPER_ITEMS;
    case GP_LINK: {
        uint8_t f[LINK_FIELDS];
        const struct control *l = gp_midi_link(gp_state.link, 0);
        return l ? gp_midi_fields(l, f) : 1;
    }
    default:          return 1;
    }
}

/* an arrow with no page its way is passed over */
static int reachable(int f)
{
    if (gp_state.screen == GP_HOME)
        return f < HOME_FOOT_A || (f < HOME_SCENE_A ? gp_state.stomp == FEET_STOMP
                                                     : gp_state.stomp == FEET_SCENES);
    if (gp_state.screen != GP_EDIT)
        return 1;
    if (f == EDIT_PREV)
        return gp_state.row > 0;
    if (f == EDIT_NEXT)
        return gp_state.row < gp_app_rows() - 1;
    return 1;
}

static void next_scene(void)
{
    gp_presets_scene((gp_state.scene + 1) % GP_SCENES);
}

static void go_home(void)
{
    if (gp_state.screen == GP_HOME)
        return;
    if (gp_state.screen == GP_GLOBAL || gp_state.screen == GP_TUNER)
        gp_presets_settings_save();
    if (gp_state.screen == GP_MIDI || gp_state.screen == GP_LINK)
        gp_presets_midi_save();
    gp_state.learning = 0;
    if (gp_state.screen == GP_EQ_SCREEN)
        gp_presets_eq_save();
    gp_state.screen = GP_HOME;
    gp_state.done = 0;
    gp_state.focus = s.home_focus;
    if (!reachable(gp_state.focus))     /* a card of a mode that is no longer on */
        gp_state.focus = HOME_PRESET;
}

static void go_edit(int block)
{
    if (gp_state.screen == GP_HOME)
        s.home_focus = gp_state.focus;
    select(block);
    gp_state.screen = GP_EDIT;
    gp_state.focus = EDIT_PLACE + gp_app_place(block);
}

int gp_app_fits(int block, int m)
{
    return !gp_state.on[block] || cost_with(block, gp_fx_model_cost(block, m)) <= 100;
}

static void load_values(int block, int m, const float *value)
{
    gp_fx_mute(1);
    gp_fx_load(block, m);
    if (value)
        for (int k = 0; k < gp_fx_params(block); k++)
            gp_fx_set(block, k, value[k]);
    gp_fx_mute(0);
}

/* the highlighted model, if it is not the loaded one and there is DSP for it */
static void load_cursor(void)
{
    s.pending = 0;
    if (gp_state.cursor != gp_fx_model(gp_state.sel) && gp_app_fits(gp_state.sel, gp_state.cursor))
        load_values(gp_state.sel, gp_state.cursor, 0);
}

/* what BACK is to bring back: the selected block's model and values */
static void remember(void)
{
    int b = gp_state.sel;
    s.was_model = gp_fx_model(b);
    for (int k = 0; k < gp_fx_params(b); k++) {
        struct gp_param p;
        gp_fx_param(b, k, &p);
        s.was_value[k] = p.value;
    }
    s.pending = 0;
    gp_state.cursor = s.was_model;
    gp_state.row = 0;
}

static void go_models(void)
{
    if (!gp_fx_models(gp_state.sel))
        return;
    remember();
    gp_state.screen = GP_MODELS;
}

/* the block being added into its place as one of `menu`, on if the DSP has room; 0 = no memory, or no models */
static int place_new(int menu)
{
    int b = gp_state.sel;
    gp_fx_mute(1);
    gp_state.chain[s.at_place] = -1;
    send_order();                       /* out of the audio while it is loaded */
    gp_state.on[b] = 0;
    gp_fx_enable(b, 0);
    int ok = !gp_fx_assign(b, menu) && gp_fx_models(b);
    if (ok) {
        gp_state.chain[s.at_place] = b;
        gp_state.on[b] = cost_with(b, gp_fx_cost(b)) <= 100;
        gp_fx_enable(b, gp_state.on[b]);
        send_order();
    }
    gp_fx_mute(0);
    return ok;
}

/* the first menu that can be placed, from `menu` on in the direction of `step`, `tries` of them at most */
static int place_from(int menu, int step, int tries)
{
    for (; tries-- > 0 && menu >= 0 && menu < GP_MENUS; menu += step)
        if (place_new(menu))
            return 1;
    return 0;
}

static void cancel_new(void)
{
    int b = gp_state.sel;
    gp_fx_mute(1);
    gp_state.chain[s.at_place] = -1;
    send_order();
    gp_state.on[b] = 0;
    gp_fx_enable(b, 0);
    gp_fx_assign(b, -1);
    if (s.replaced >= 0 && !gp_fx_assign(b, s.menu_before))
        gp_state.chain[s.at_place] = b;
    send_order();
    gp_fx_mute(0);
    gp_state.adding = 0;
    gp_state.sel = s.sel_before;
}

/* an empty place clicked (or a block that takes no part): a new block of any menu there, starting from the menu of
   the block selected, so that it is at hand to repeat */
static void add(int place)
{
    int b = gp_state.chain[place];
    s.replaced = b;
    s.menu_before = b >= 0 ? gp_fx_menu(b) : -1;
    for (int c = 0; b < 0 && c < GP_BLOCKS; c++) {
        int in = 0;
        for (int i = 0; i < GP_PLACES; i++)
            in |= gp_state.chain[i] == c;
        if (!in)
            b = c;
    }
    if (b < 0)
        return;
    int menu = gp_fx_menu(gp_state.sel);
    menu = menu < 0 ? GP_MENU_DST : menu;
    s.at_place = place;
    s.sel_before = gp_state.sel;
    gp_state.sel = b;
    for (int f = 0; f < 2; f++)
        gp_state.stomp_blocks[f] &= ~(1 << b);
    gp_midi_forget(b);
    if (!place_from(menu, 1, GP_MENUS) && !place_from(0, 1, GP_MENUS)) {
        cancel_new();
        gp_state.full = GP_NO_MEMORY;
        return;
    }
    gp_state.adding = 1;
    remember();
    gp_state.screen = GP_MODELS;
}

/* E1 while adding: the menu of the new block */
static void next_menu(int steps)
{
    int menu = gp_fx_menu(gp_state.sel), step = steps > 0 ? 1 : -1;
    s.pending = 0;
    if (!place_from(menu + step, step, GP_MENUS))
        place_new(menu);                /* none that way: the one it was */
    remember();
}

/* E1: the choice made so far stays, and the list is that of another block of the chain */
static void next_block(int steps)
{
    int n = gp_app_blocks(), k = rank(gp_state.sel) + steps;
    k = k < 0 ? 0 : k >= n ? n - 1 : k;
    if (gp_app_block(k) == gp_state.sel)
        return;
    load_cursor();
    if (gp_fx_model(gp_state.sel) != s.was_model) {
        gp_state.changed = 1;
        gp_presets_new_model(gp_state.sel);
    }
    gp_state.sel = gp_app_block(k);
    remember();
}

/* back to the edit screen; keep: the highlighted model stays, else the former one returns as it was */
static void leave_models(int keep)
{
    if (gp_state.adding && !keep) {
        s.pending = 0;
        cancel_new();
        gp_state.screen = GP_EDIT;
        gp_state.focus = EDIT_PLACE + s.at_place;
        gp_state.row = 0;
        return;
    }
    if (gp_state.adding) {
        load_cursor();
        gp_state.adding = 0;
        gp_state.changed = 1;
        gp_presets_placed(gp_state.sel, 1);
    } else if (keep) {
        load_cursor();
        if (gp_fx_model(gp_state.sel) != s.was_model) {
            gp_state.changed = 1;
            gp_presets_new_model(gp_state.sel);
        }
    } else if (gp_fx_model(gp_state.sel) != s.was_model) {
        load_values(gp_state.sel, s.was_model, s.was_value);
    }
    s.pending = 0;
    gp_state.screen = GP_EDIT;
    gp_state.focus = EDIT_MODEL;
    gp_state.row = 0;
}

/* E1: the first model of the next or previous type */
static void next_type(int steps)
{
    int b = gp_state.sel, n = gp_fx_models(b), dir = steps > 0 ? 1 : -1;
    for (int left = steps * dir; left > 0; left--) {
        int i = gp_state.cursor;
        const char *type = gp_fx_model_type(b, i);
        do
            i += dir;
        while (i >= 0 && i < n && lv_strcmp_gp(gp_fx_model_type(b, i), type) == 0);
        if (i < 0 || i >= n)
            break;
        type = gp_fx_model_type(b, i);
        while (dir < 0 && i > 0 && lv_strcmp_gp(gp_fx_model_type(b, i - 1), type) == 0)
            i--;
        gp_state.cursor = i;
    }
}

static void back(void)
{
    if (gp_state.screen == GP_HOME) {
        if (gp_state.stomp != FEET_PRESETS)     /* out of stomp or scene mode */
            set_feet(FEET_PRESETS);
    } else if (gp_state.screen == GP_MODELS) {
        leave_models(0);
    } else if (gp_state.screen == GP_MENU) {
        go_home();
    } else if (gp_state.screen == GP_FULL) {
        gp_state.screen = GP_EDIT;
        gp_state.focus = EDIT_FULL;
        gp_state.row = 0;
    } else if (gp_state.screen == GP_EQ_SCREEN) {
        gp_presets_eq_save();
        gp_state.screen = GP_GLOBAL;
        gp_state.focus = GLOBAL_EQ;
    } else if (gp_state.screen == GP_LOOPER) {
        gp_state.screen = GP_GLOBAL;
        gp_state.focus = GLOBAL_LOOPER;
    } else if (gp_state.screen == GP_LINK) {
        gp_state.screen = GP_MIDI;
        gp_state.focus = gp_state.link;
        gp_state.learning = 0;
    } else if (gp_state.screen == GP_MIDI) {
        gp_presets_midi_save();
        gp_state.screen = GP_MENU;
        gp_state.focus = MENU_MIDI;
    } else if (gp_state.screen == GP_CONTROLS) {
        gp_state.foot_full = 0;
        if (s.controls_home) {
            go_home();
        } else {
            gp_state.screen = GP_MENU;
            gp_state.focus = MENU_CONTROLS;
        }
    } else if (gp_state.screen == GP_GLOBAL) {
        if (gp_state.confirm) {
            gp_state.confirm = 0;
            return;
        }
        gp_presets_settings_save();
        gp_state.done = 0;
        if (s.global_home) {
            go_home();
        } else {
            gp_state.screen = GP_MENU;
            gp_state.focus = MENU_GLOBAL;
        }
    } else if (gp_state.screen == GP_TUNER) {
        close_tuner();
    } else if (gp_state.screen == GP_LIST || gp_state.screen == GP_SAVE) {
        close_screen();
    } else if (gp_state.screen == GP_NAME) {
        for (int i = 0; i <= GP_NAME_MAX; i++)
            gp_state.name[i] = s.name_before[i];
        gp_state.screen = GP_SAVE;
        gp_state.focus = SAVE_NAME;
    } else if (gp_state.moving) {
        gp_state.moving = 0;
        gp_state.focus = EDIT_PLACE + s.from;
    } else if (gp_state.screen == GP_EDIT && gp_state.focus >= EDIT_ON && gp_state.focus <= EDIT_NEXT &&
               gp_app_place(gp_state.sel) >= 0) {
        gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);      /* from its controls up to the block */
    } else {
        go_home();
    }
}

static void put_down(void)
{
    int32_t view[GP_PLACES];
    gp_app_view(view);
    gp_state.moving = 0;
    gp_state.focus = EDIT_PLACE + gp_state.at;
    for (int i = 0; i < GP_PLACES; i++)
        gp_state.chain[i] = view[i];
    chain_changed();
    int b = focus_block();
    if (b >= 0)
        select(b);
}

int gp_app_can_delete(void)
{
    return gp_state.moving && (block_at(gp_state.chain, s.from) < 0 || gp_app_blocks() > 1);   /* one effect stays */
}

/* the picked block leaves the chain, its place where it is shown left empty */
static void delete_picked(void)
{
    if (!gp_app_can_delete())
        return;
    int32_t view[GP_PLACES];
    gp_app_view(view);
    view[gp_state.at] = -1;
    int b = gp_state.chain[s.from];
    gp_presets_placed(b, 0);
    gp_state.moving = 0;
    gp_state.focus = EDIT_PLACE + gp_state.at;
    for (int i = 0; i < GP_PLACES; i++)
        gp_state.chain[i] = view[i];
    chain_changed();                    /* out of the audio before its memory goes */
    gp_state.on[b] = 0;
    gp_fx_enable(b, 0);
    for (int f = 0; f < 2; f++)
        gp_state.stomp_blocks[f] &= ~(1 << b);
    gp_midi_forget(b);
    gp_fx_assign(b, -1);
}

/* preset / stomp / scenes, kept as the original keeps it */
static void set_feet(int mode)
{
    gp_state.stomp = mode;
    if (gp_state.screen == GP_HOME && !reachable(gp_state.focus))
        gp_state.focus = HOME_PRESET;
    gp_presets_settings_save();
}

static void toggle_stomp(void) { set_feet((gp_state.stomp + 1) % FEET_MODES); }   /* the next mode */

static int stomp_mask(int foot);

/* footswitch `foot` has no room for this block */
static int full_foot(int foot, int m)
{
    int n = 0;
    for (int k = 0; k < GP_BLOCKS; k++)
        n += stomp_mask(foot) >> k & 1;
    return !(gp_state.stomp_blocks[foot] & m) && n >= GP_FOOT_MAX;
}

/* the block under the highlight of CONTROLES to footswitch `foot`, or away from it */
static void assign(int foot)
{
    int m = 1 << gp_app_block(gp_state.focus);
    gp_state.foot_full = full_foot(foot, m) ? foot + 1 : 0;
    if (gp_state.foot_full)
        return;
    gp_state.stomp_blocks[foot] ^= m;
    gp_state.changed = 1;
}

/* a click: none, A, B, both, over what has no room */
static void cycle_feet(void)
{
    int m = 1 << gp_app_block(gp_state.focus);
    int now = !!(gp_state.stomp_blocks[0] & m) + 2 * !!(gp_state.stomp_blocks[1] & m);
    gp_state.foot_full = 0;
    for (int step = 1; step < 4; step++) {
        int to = (now + step) & 3, blocked = 0;
        for (int foot = 0; foot < 2; foot++)
            blocked |= (to >> foot & 1) && full_foot(foot, m) ? foot + 1 : 0;
        if (blocked) {
            gp_state.foot_full = blocked > 2 ? 1 : blocked;
            continue;
        }
        for (int foot = 0; foot < 2; foot++)
            if ((to >> foot & 1) != !!(gp_state.stomp_blocks[foot] & m))
                assign(foot);
        return;
    }
}

static void open_controls(void)
{
    s.controls_home = gp_state.screen == GP_HOME;
    if (s.controls_home)
        s.home_focus = gp_state.focus;
    gp_state.screen = GP_CONTROLS;
    gp_state.focus = rank(gp_state.sel);
    gp_state.foot_full = 0;
}

/* line i of the MIDI list: its editor, after adding a link if it is the last */
static void open_link(int i)
{
    gp_state.links_full = 0;
    if (i == gp_midi_items() - 1) {
        i = gp_midi_add();
        if (i < 0) {
            gp_state.links_full = 1;
            return;
        }
        gp_state.changed = 1;
    }
    gp_state.link = i;
    gp_state.screen = GP_LINK;
    gp_state.focus = 0;
}

/* the field under the highlight of the link editor, -1 = none */
static int link_field(void)
{
    uint8_t f[LINK_FIELDS];
    const struct control *l = gp_midi_link(gp_state.link, 0);
    return l && gp_state.focus < gp_midi_fields(l, f) ? f[gp_state.focus] : -1;
}

/* a preset's link changed: there is something to save */
static void link_touched(int was_global)
{
    int global = 0;
    gp_midi_link(gp_state.link, &global);
    if (!global || !was_global)
        gp_state.changed = 1;
}

static void link_click(void)
{
    int f = link_field(), global = 0;
    if (f == LINK_LEARN) {
        gp_state.learning = !gp_state.learning;
        s.pedal_from = -1;
    } else if (f == LINK_DELETE) {
        gp_midi_link(gp_state.link, &global);
        gp_midi_delete(gp_state.link);
        gp_state.changed |= !global;
        gp_state.learning = 0;
        gp_state.screen = GP_MIDI;
        gp_state.focus = gp_state.link < gp_midi_items() ? gp_state.link : 0;
    }
}

static void link_turn(int encoder, int steps)
{
    int f = link_field(), global = 0;
    if (f < 0 || !gp_midi_link(gp_state.link, &global))
        return;
    if (encoder == 2 && (f == LINK_CC || f == LINK_MIN || f == LINK_MAX))
        steps *= 10;
    gp_state.link = gp_midi_edit(gp_state.link, f, steps);
    if (f != LINK_LEARN && f != LINK_DELETE)
        link_touched(global);
}

static void click(void)
{
    int f = gp_state.focus, b = focus_block();
    gp_state.full = 0;
    if (gp_state.screen == GP_MODELS) {
        leave_models(1);
    } else if (gp_state.moving) {
        put_down();
    } else if (gp_state.screen == GP_HOME) {
        if (f == HOME_MENU)
            open_menu();
        else if (f == HOME_MODE)
            toggle_stomp();
        else if (f == HOME_PRESET)
            open_screen(GP_LIST, 0);
        else if (f >= HOME_SCENE_A)
            gp_presets_scene(f - HOME_SCENE_A);
        else
            open_controls();
    } else if (gp_state.screen == GP_MENU) {
        if (f == MENU_CHAIN) {
            go_edit(gp_state.sel);
        } else if (f == MENU_TUNER) {
            open_tuner();
        } else if (f == MENU_PRESETS) {
            open_screen(GP_LIST, 0);
        } else if (f == MENU_CONTROLS) {
            open_controls();
        } else if (f == MENU_MIDI) {
            gp_state.screen = GP_MIDI;
            gp_state.focus = 0;
            gp_state.links_full = 0;
        } else {
            s.global_home = 0;
            gp_state.screen = GP_GLOBAL;
            gp_state.focus = 0;
            gp_state.confirm = 0;
        }
    } else if (gp_state.screen == GP_FULL) {
        if (f == FULL_ON)
            toggle(gp_state.sel);
    } else if (gp_state.screen == GP_CONTROLS) {
        cycle_feet();
    } else if (gp_state.screen == GP_LOOPER) {
        gp_looper_click(f);
    } else if (gp_state.screen == GP_EQ_SCREEN) {
        gp_eq_click(f);
    } else if (gp_state.screen == GP_MIDI) {
        open_link(f);
    } else if (gp_state.screen == GP_LINK) {
        link_click();
    } else if (gp_state.screen == GP_TUNER) {
        close_tuner();
    } else if (gp_state.screen == GP_GLOBAL) {
        global_click();
    } else if (gp_state.screen == GP_LIST) {
        recall(gp_state.pick);
        close_screen();
        if (gp_state.screen == GP_EDIT)
            gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);
        else if (gp_state.screen == GP_MENU)
            go_home();
    } else if (gp_state.screen == GP_NAME) {
        type_key(f);
    } else if (gp_state.screen == GP_SAVE) {
        if (f == SAVE_OK) {
            save();
        } else if (f == SAVE_NAME) {
            for (int i = 0; i <= GP_NAME_MAX; i++)
                s.name_before[i] = gp_state.name[i];
            gp_state.caret = name_length();
            gp_state.screen = GP_NAME;
            gp_state.focus = 0;
        }
    } else if (f < EDIT_PLACE + GP_PLACES) {
        if (b >= 0) {
            select(b);
            gp_state.focus = EDIT_MODEL;    /* on to the block's controls */
        } else {
            add(f - EDIT_PLACE);
        }
    } else if (f == EDIT_ON) {
        toggle(gp_state.sel);
    } else if (f == EDIT_MODEL) {
        go_models();
    } else if (f == EDIT_PREV || f == EDIT_NEXT) {
        if (reachable(f))
            gp_state.row += f == EDIT_PREV ? -1 : 1;
    } else if (f == EDIT_FULL) {
        go_full();
    } else if (f == EDIT_MENU) {
        open_menu();
    } else if (f == EDIT_HOME) {
        go_home();
    } else if (f == EDIT_NAME) {
        open_screen(GP_LIST, 0);
    } else if (f == EDIT_SCENE) {
        next_scene();
    }
}

/* a long press of E0 picks up the block under the highlight */
static int holdable(void)
{
    int f = gp_state.focus;
    if (gp_state.screen == GP_HOME)     /* wherever the highlight is: the next mode of the footswitches */
        return !gp_state.moving;
    return !gp_state.moving && gp_state.screen == GP_EDIT && f < EDIT_PLACE + GP_PLACES &&
           gp_state.chain[f - EDIT_PLACE] >= 0;
}

static void held(void)
{
    if (gp_state.screen == GP_HOME) {
        toggle_stomp();
        return;
    }
    s.from = gp_state.focus - EDIT_PLACE;
    gp_state.at = s.from;
    gp_state.moving = 1;
}

/* the first block that is on, else the first of the chain */
static int first_block(void)
{
    for (int k = 0; k < gp_app_blocks(); k++)
        if (gp_state.on[gp_app_block(k)])
            return gp_app_block(k);
    return gp_app_block(0);
}

static void recall(int n)
{
    gp_state.preset = n;
    gp_state.row = 0;
    gp_state.changed = 0;
    gp_fx_mute(1);
    gp_presets_recall(n);
    send_order();
    gp_fx_mute(0);
    if (gp_state.sel < 0 || gp_state.sel >= GP_BLOCKS || gp_app_place(gp_state.sel) < 0)
        gp_state.sel = first_block();
}

void gp_app_preset(int step)
{
    s.active = 1;
    if (gp_state.moving || (gp_state.screen != GP_HOME && gp_state.screen != GP_EDIT))
        return;
    recall((gp_state.preset + step + GP_PRESETS) % GP_PRESETS);
    if (gp_state.screen == GP_EDIT)
        gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);
}

int gp_app_store(int n, const uint8_t *record, int len)
{
    int status = gp_presets_store(n, record, len);
    if (status == GP_STORED && n == gp_state.preset && !gp_state.changed && !gp_state.moving &&
        (gp_state.screen == GP_HOME || gp_state.screen == GP_EDIT)) {
        recall(n);
        if (gp_state.screen == GP_EDIT)
            gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);
    }
    return status;
}

const char *gp_app_preset_name(void)
{
    static char name[PRESET_NAME_LEN + 1];
    gp_presets_name(gp_state.preset, name);
    return name;
}

void gp_app_init(void)
{
    gp_state = (struct gp_state){ .screen = GP_HOME, .brightness = 100, .a4 = 440 };
    gp_presets_init();
    gp_looper_init();
    gp_presets_settings_load();
    i18n_set((int)gp_state.language);
    gp_app_outputs();
    s.kept = s.seen = gp_state.preset;
    recall(gp_state.preset);
    gp_state.focus = s.home_focus = HOME_PRESET;
}

/* ---- what the original's editor asks for ----------------------------------------------------------------- */

static int by_block;

void gp_app_remote_blocks(int on) { by_block = on; }
int gp_app_by_block(void) { return by_block; }

static int first_of(int menu)
{
    if (by_block)
        return menu >= 0 && menu < GP_BLOCKS && gp_app_place(menu) >= 0 ? menu : -1;
    for (int i = 0; i < GP_PLACES; i++) {
        int b = block_at(gp_state.chain, i);
        if (b >= 0 && gp_fx_menu(b) == menu)
            return b;
    }
    return -1;
}

/* out of what would not stand the chain or a model changing under it */
static void settle(void)
{
    s.active = 1;
    gp_state.full = 0;
    gp_state.moving = 0;
    if (gp_state.screen == GP_MODELS) {
        if (gp_state.adding)
            cancel_new();
        s.pending = 0;
    }
    if (gp_state.screen == GP_MODELS || gp_state.screen == GP_FULL || gp_state.screen == GP_CONTROLS)
        gp_state.screen = GP_EDIT;
}

static void settled(void)
{
    if (gp_app_place(gp_state.sel) < 0)
        gp_state.sel = first_block();
    gp_state.row = 0;
    if (gp_state.screen == GP_EDIT)
        gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);
}

void gp_app_remote_preset(int n)
{
    if (n < 0 || n >= GP_PRESETS || n == gp_state.preset)
        return;
    settle();
    recall(n);
    settled();
}

void gp_app_remote_reload(void)
{
    settle();
    recall(gp_state.preset);
    settled();
}

void gp_app_remote_on(int menu, int on)
{
    int b = first_of(menu);
    s.active = 1;
    gp_state.full = 0;
    if (b >= 0 && gp_state.on[b] != (on != 0))
        toggle(b);
}

/* where a block of `menu` comes in: after the last one that goes before it in the original's chain */
static int place_for(int menu)
{
    static const uint8_t rank[GP_MENUS] = { 1, 2, 3, 4, 5, 0, 6, 7, 8, 9, 10, 11 };
    int from = 0, empty = -1;
    for (int i = 0; i < GP_PLACES; i++) {
        int b = gp_state.chain[i];
        if (b >= 0 && gp_fx_menu(b) >= 0 && rank[gp_fx_menu(b)] < rank[menu])
            from = i + 1;
    }
    for (int i = 0; i < GP_PLACES; i++)
        if (gp_state.chain[i] < 0 && (empty < 0 || (empty < from && i >= from)))
            empty = i;
    return empty;
}

/* -1 = no place or no memory for it */
static int remote_add(int menu)
{
    int at = place_for(menu), used = 0, b = 0;
    for (int i = 0; i < GP_PLACES; i++)
        if (gp_state.chain[i] >= 0)
            used |= 1 << gp_state.chain[i];
    while (b < GP_BLOCKS && used >> b & 1)
        b++;
    if (at < 0 || b == GP_BLOCKS)
        return -1;
    gp_state.on[b] = 0;
    gp_fx_enable(b, 0);
    if (gp_fx_assign(b, menu) || !gp_fx_models(b)) {
        gp_fx_assign(b, -1);
        return -1;
    }
    for (int f = 0; f < 2; f++)
        gp_state.stomp_blocks[f] &= ~(1 << b);
    gp_state.chain[at] = b;
    return b;
}

static int model_by_id(int b, uint32_t id)
{
    int cab = gp_fx_menu(b) == GP_MENU_CAB;
    for (int i = 0; i < gp_fx_models(b); i++)
        if ((cab ? gp_fx_cab_id(i) : gp_fx_model_id(b, i)) == id)
            return i;
    return -1;
}

void gp_app_remote_model(int key, uint32_t id)
{
    int b = first_of(key), m = b < 0 ? -1 : model_by_id(b, id), menu = key;
    if (by_block) {
        if (b < 0)
            return;                     /* one is added by gp_app_remote_add */
        menu = gp_fx_menu(b);
    }
    if (m < 0 && id == GP_NO_EFFECT && (b >= 0 || menu != GP_MENUS - 1)) {  /* VOL's only model has that id */
        gp_app_remote_on(key, 0);
        return;
    }
    if (m < 0 && b >= 0)
        return;                         /* not one of waveod's */
    if (b >= 0 && m == gp_fx_model(b))
        return;
    settle();
    gp_fx_mute(1);
    int added = b < 0;
    if (added)
        b = remote_add(menu);
    m = b < 0 ? -1 : model_by_id(b, id);
    if (b >= 0 && m < 0) {              /* added in vain */
        gp_state.chain[gp_app_place(b)] = -1;
        gp_fx_assign(b, -1);
    } else if (b >= 0) {
        if (!gp_app_fits(b, m)) {       /* loaded all the same, but off */
            gp_state.on[b] = 0;
            gp_fx_enable(b, 0);
            gp_state.full = 1;
        }
        gp_fx_load(b, m);
        if (added && cost_with(b, gp_fx_cost(b)) <= 100) {
            gp_state.on[b] = 1;
            gp_fx_enable(b, 1);
        }
        if (added)
            gp_presets_placed(b, 1);
        else
            gp_presets_new_model(b);
        gp_state.changed = 1;
        send_order();
    }
    gp_fx_mute(0);
    settled();
}

void gp_app_remote_knob(int menu, uint32_t id, int knob, float value)
{
    int b = first_of(menu);
    float before[GP_KNOBS];
    s.active = 1;
    if (b < 0 || model_by_id(b, id) != gp_fx_model(b))
        return;
    gp_fx_knobs(b, before);
    gp_state.changed |= gp_fx_set_knob(b, knob, value);
    gp_presets_turned(b, before);
}

void gp_app_remote_order(const uint8_t menus[GP_MENUS])
{
    if (by_block)
        return;                         /* the places go with the routing */
    int32_t next[GP_PLACES], moved[GP_MENUS];
    int n = 0, k = 0, same = 1;
    unsigned seen = 0;
    for (int i = 0; i < GP_MENUS; i++) {
        if (menus[i] >= GP_MENUS || seen >> menus[i] & 1)
            return;
        seen |= 1u << menus[i];
        int b = first_of(menus[i]);
        if (b >= 0)
            moved[n++] = b;
    }
    for (int i = 0; i < GP_PLACES; i++) {
        int b = block_at(gp_state.chain, i);
        next[i] = b >= 0 && b == first_of(gp_fx_menu(b)) ? moved[k++] : gp_state.chain[i];
        same &= next[i] == gp_state.chain[i];
    }
    if (same)
        return;
    settle();
    for (int i = 0; i < GP_PLACES; i++)
        gp_state.chain[i] = next[i];
    chain_changed();
    settled();
}

void gp_app_route(struct gp_route_view *v)
{
    memset(v, 0, sizeof *v);
    v->mode = (uint8_t)gp_state.route_mode;
    v->split = (uint8_t)gp_state.split;
    v->merge = (uint8_t)gp_state.merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        v->joint[k] = (uint8_t)gp_state.joint[k];
    for (int b = 0; b < GP_BLOCKS; b++) {
        int at = gp_app_place(b);
        v->cell[b] = at < 0 ? 0xff : (uint8_t)at;
        v->menu[b] = at < 0 ? 0xff : (uint8_t)gp_fx_menu(b);
    }
}

int gp_app_path(uint8_t order[GP_BLOCKS])
{
    const struct preset *p = routed();
    for (int k = 0; k < p->count; k++)
        order[k] = (uint8_t)p->order[k];
    return p->count;
}

static void forget_feet(int b)
{
    for (int f = 0; f < 2; f++)
        gp_state.stomp_blocks[f] &= ~(1 << b);
}

void gp_app_remote_route(const struct gp_route_view *v)
{
    int32_t next[GP_PLACES];
    unsigned gone = 0;
    if (v->mode >= ROUTE_MODES)
        return;
    for (int i = 0; i < GP_PLACES; i++)
        next[i] = gp_state.chain[i];
    for (int b = 0; b < GP_BLOCKS; b++) {       /* out of their places first: two may swap */
        int at = gp_app_place(b);
        if (at >= 0)
            next[at] = -1;
    }
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (gp_app_place(b) < 0)
            continue;                           /* not added here */
        if (v->cell[b] >= GP_PLACES) {
            gone |= 1u << b;
            continue;
        }
        if (block_at(next, v->cell[b]) >= 0)
            return;                             /* a place taken by two */
        next[v->cell[b]] = b;
    }
    int moves = 0;
    for (int i = 0; i < GP_PLACES; i++)
        moves |= block_at(next, i) != block_at(gp_state.chain, i);

    /* split and merge kept in range as waveod does */
    struct preset *p = routed();
    p->route.mode = ROUTE_SERIAL;
    route_set(p, v->mode, v->split, v->merge);
    int split = p->route.split, merge = p->route.merge;
    int relink = v->mode != gp_state.route_mode ||
                 (v->mode != ROUTE_SERIAL && (split != gp_state.split || merge != gp_state.merge));
    int mix = 0;
    for (int k = 0; k < JOINT_PARAMS; k++)
        mix |= (v->joint[k] > 100 ? 100 : v->joint[k]) != gp_state.joint[k];
    if (!moves && !relink && !mix)
        return;
    settle();
    gp_state.route_mode = v->mode;
    if (v->mode != ROUTE_SERIAL) {
        gp_state.split = split;
        gp_state.merge = merge;
    }
    for (int k = 0; k < JOINT_PARAMS; k++)
        gp_state.joint[k] = v->joint[k] > 100 ? 100 : v->joint[k];
    for (int i = 0; i < GP_PLACES; i++)
        gp_state.chain[i] = next[i];
    /* a row's blocks brought together may no longer fit a core: the last ones go off, or the audio would stop */
    for (int i = GP_PLACES - 1; i >= 0 && gp_app_cost() > 100; i--) {
        const int b = block_at(gp_state.chain, i);
        if (b >= 0 && gp_state.on[b]) {
            gp_state.on[b] = 0;
            gp_fx_enable(b, 0);
            gp_state.full = 1;
        }
    }
    if (moves || relink) {
        chain_changed();
        for (int b = 0; b < GP_BLOCKS; b++) {   /* out of the audio by now */
            if (!(gone >> b & 1))
                continue;
            gp_state.on[b] = 0;
            gp_fx_enable(b, 0);
            gp_fx_assign(b, -1);
            forget_feet(b);
        }
    } else {                                    /* a level: the steps are swapped whole, no fade */
        gp_state.changed = 1;
        send_order();
    }
    settled();
}

void gp_app_remote_add(int b, int menu, int cell, uint32_t id)
{
    if (b < 0 || b >= GP_BLOCKS || menu < 0 || menu >= GP_MENUS || cell < 0 || cell >= GP_PLACES ||
        gp_app_place(b) >= 0 || block_at(gp_state.chain, cell) >= 0)
        return;
    settle();
    gp_fx_mute(1);
    for (int i = 0; i < GP_PLACES; i++)
        if (gp_state.chain[i] == b)
            gp_state.chain[i] = -1;             /* a place it took without a model */
    send_order();
    gp_state.on[b] = 0;
    gp_fx_enable(b, 0);
    int m = !gp_fx_assign(b, menu) && gp_fx_models(b) ? model_by_id(b, id) : -1;
    if (m < 0) {
        gp_fx_assign(b, -1);                    /* no memory, or not one of waveod's: the panel reads it gone */
    } else {
        forget_feet(b);
        gp_state.chain[cell] = b;
        if (!gp_app_fits(b, m))
            gp_state.full = 1;
        gp_fx_load(b, m);
        if (cost_with(b, gp_fx_cost(b)) <= 100) {
            gp_state.on[b] = 1;
            gp_fx_enable(b, 1);
        }
        gp_presets_placed(b, 1);
        gp_state.changed = 1;
        send_order();
    }
    gp_fx_mute(0);
    settled();
}

int gp_app_remote_save(int n, const char *name)
{
    if (n < 0 || n >= GP_PRESETS)
        return -1;
    settle();
    int failed = gp_presets_save(n, name);
    if (!failed) {
        gp_state.preset = n;
        gp_state.changed = 0;
    }
    settled();
    return failed;
}

/* ---- the list, the save screen and the name -------------------------------------------------------------- */

static const char keys_text[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -+&.'/#()";
#define KEY_CHARS ((int)sizeof keys_text - 1)
#define KEY_DEL   KEY_CHARS
#define KEY_DONE  (KEY_CHARS + 1)
#define KEY_COUNT (KEY_CHARS + 2)

const char *gp_app_key(int i)
{
    static char one[2];
    if (i < 0 || i >= KEY_COUNT)
        return 0;
    if (i >= KEY_DEL)
        return i == KEY_DEL ? T(MSG_GP150_DELETE) : T(MSG_SYS_ALERT_OK);
    one[0] = keys_text[i];
    return one;
}

static void open_screen(int screen, int focus)
{
    if (gp_state.screen != GP_LIST && gp_state.screen != GP_SAVE && gp_state.screen != GP_NAME) {
        s.from_screen = gp_state.screen;
        s.from_focus = gp_state.focus;
        gp_state.pick = gp_state.preset;
    }
    gp_state.screen = screen;
    gp_state.focus = focus;
}

static void close_screen(void)
{
    gp_state.screen = s.from_screen;
    gp_state.focus = s.from_focus;
}

static void open_save(void)
{
    char name[PRESET_NAME_LEN + 1];
    gp_presets_name(gp_state.preset, name);
    int i = 0;
    for (; i < GP_NAME_MAX && name[i]; i++)
        gp_state.name[i] = name[i];
    gp_state.name[i] = 0;
    gp_state.save_failed = 0;
    open_screen(GP_SAVE, SAVE_OK);
}

static void save(void)
{
    gp_state.save_failed = gp_presets_save(gp_state.pick, gp_state.name) != 0;
    if (gp_state.save_failed)
        return;                         /* stay on the save screen, which says so */
    gp_state.preset = gp_state.pick;
    gp_state.changed = 0;
    close_screen();
}

static void pick_step(int encoder, int steps)
{
    int list = gp_state.screen == GP_LIST;
    int by = encoder == 2 ? (list ? 50 : 10) : encoder == 1 && list ? 10 : 1;
    gp_state.pick = ((gp_state.pick + steps * by) % GP_PRESETS + GP_PRESETS) % GP_PRESETS;
}

static int name_length(void)
{
    int n = 0;
    while (n < GP_NAME_MAX && gp_state.name[n])
        n++;
    return n;
}

static void type_key(int i)
{
    int n = name_length();
    if (i == KEY_DONE) {
        gp_state.screen = GP_SAVE;
        gp_state.focus = SAVE_OK;
    } else if (i == KEY_DEL) {                  /* the character before the cursor */
        if (!gp_state.caret)
            return;
        for (int k = --gp_state.caret; k < n; k++)
            gp_state.name[k] = gp_state.name[k + 1];
    } else if (gp_state.caret < GP_NAME_MAX) {
        if (gp_state.caret >= n)
            gp_state.name[gp_state.caret + 1] = 0;
        gp_state.name[gp_state.caret++] = keys_text[i];
    }
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* the tempo of the preset: saved with it */
static void set_bpm(int bpm)
{
    bpm = clamp(bpm, GP_BPM_MIN, GP_BPM_MAX);
    if (bpm == gp_state.bpm)
        return;
    gp_state.bpm = bpm;
    gp_state.changed = 1;
    gp_fx_tempo(bpm);
}

/* tap tempo, as waveod (ui/footswitch.c footswitch_tap): the time between two taps; after a pause of 2 s the next
   tap starts again */
static void tap(uint32_t now)
{
    uint32_t dt = now - s.tap_at;
    int first = s.tap_at == 0;
    s.tap_at = now ? now : 1;
    if (first || !dt || 60000u / dt < 30u)
        return;
    set_bpm((int)(60000u / dt));
}

/* a footswitch with no block, in stomp mode, taps the tempo */
static int taps(int foot) { return gp_app_stomp_block(foot, 0) < 0; }

static void global_click(void)
{
    if (gp_state.focus == GLOBAL_LOOPER) {
        gp_presets_settings_save();
        gp_state.screen = GP_LOOPER;
        gp_state.focus = LOOPER_REC_ITEM;
    } else if (gp_state.focus == GLOBAL_EQ) {
        gp_presets_settings_save();
        gp_state.screen = GP_EQ_SCREEN;
        gp_state.focus = EQ_ITEM_ON;
    } else if (gp_state.focus == GLOBAL_TEMPO) {
        tap(s.now);
    } else if (gp_state.focus == GLOBAL_BT) {
        gp_app_bt();
    } else if (gp_state.focus == GLOBAL_FEET) {
        gp_state.stomp = (gp_state.stomp + 1) % FEET_MODES;
    } else if (gp_state.focus == GLOBAL_RESET || gp_state.focus == GLOBAL_UPDATE) {
        gp_state.done = 0;
        if (!gp_state.confirm) {
            gp_state.confirm = 1;
        } else if (gp_state.focus == GLOBAL_UPDATE) {
            gp_presets_settings_save();
            gp_state.update = 1;
        } else {
            gp_state.confirm = 0;
            gp_presets_factory(gp_state.wipe);
            i18n_set((int)gp_state.language);
            gp_app_outputs();
            if (gp_state.wipe)
                recall(gp_state.preset);        /* the factory's in its place */
            gp_presets_settings_save();
            gp_state.done = 1;
        }
    }
}

static void global_turn(int encoder, int steps)
{
    static const uint8_t minutes[] = { 0, 1, 5, 10, 30 };
    gp_state.confirm = 0;
    gp_state.done = 0;
    switch (gp_state.focus) {
    case GLOBAL_USB:
        if (encoder == 1 || encoder == 2) {
            int bit = 1 << (encoder - 1);
            gp_state.usb_dry = steps > 0 ? gp_state.usb_dry | bit : gp_state.usb_dry & ~bit;
        }
        break;
    case GLOBAL_OUTPUT: {
        int mono = gp_state.mono_r, off = gp_state.no_cab;
        if (encoder == 1)
            mono = steps > 0;
        else {
            int bit = 1 << (encoder - 2);       /* E2 = L, E3 = R */
            off = steps > 0 ? off | bit : off & ~bit;
        }
        if (mono != gp_state.mono_r || off != gp_state.no_cab) {
            gp_state.mono_r = mono;
            gp_state.no_cab = off;
            gp_app_outputs();
        }
        break;
    }
    case GLOBAL_TEMPO:
        if (encoder == 1)
            set_bpm((int)gp_state.bpm + steps);
        break;
    case GLOBAL_DISPLAY:
        if (encoder == 1) {
            gp_state.brightness = clamp(gp_state.brightness + 10 * steps, GP_BRIGHTNESS_MIN, 100);
        } else if (encoder == 2) {
            int i = 0;
            while (i < 4 && minutes[i] < gp_state.screen_off)
                i++;
            gp_state.screen_off = minutes[clamp(i + steps, 0, 4)];
        } else if (encoder == 3) {
            gp_state.language = steps > 0 ? LANG_PT_BR : LANG_EN;       /* the two this screen has texts for */
            i18n_set((int)gp_state.language);
        }
        break;
    case GLOBAL_FEET:
        if (encoder == 1) {
            gp_state.stomp = clamp(gp_state.stomp + (steps > 0 ? 1 : -1), 0, FEET_MODES - 1);
        } else if (encoder == 2) {
            gp_state.jack = clamp(gp_state.jack + (steps > 0 ? 1 : -1), 0, JACK_COUNT - 1);
            gp_jack((int)gp_state.jack);
        }
        break;
    case GLOBAL_TUNER:
        if (encoder == 1)
            gp_state.a4 = clamp(gp_state.a4 + steps, GP_A4_MIN, GP_A4_MAX);
        break;
    case GLOBAL_BT:
        if (encoder == 1)
            gp_state.bt = steps > 0;
        break;
    case GLOBAL_RESET:
        if (encoder == 1)
            gp_state.wipe = steps > 0;
        break;
    }
}

void gp_app_outputs(void)
{
    gp_fx_mute(1);
    gp_fx_outputs((int)gp_state.mono_r, (int)gp_state.no_cab);
    gp_fx_mute(0);
}

void gp_app_wake(void)
{
    s.active = 1;
}

void gp_app_turn(int encoder, int steps, uint32_t now_ms)
{
    gp_state.full = 0;
    s.active = 1;
    if (encoder == 0) {
        s.e0_held = 1;                  /* turned while pressed: neither a click nor a long press */
        gp_state.hold = 0;
        if (gp_state.screen == GP_LIST) {
            pick_step(0, steps);
            return;
        }
        if (gp_state.screen == GP_NAME) {
            gp_state.focus = ((gp_state.focus + steps) % KEY_COUNT + KEY_COUNT) % KEY_COUNT;
            return;
        }
        if (gp_state.moving) {
            int at = gp_state.at + steps;
            gp_state.at = at < 0 ? 0 : at >= GP_PLACES ? GP_PLACES - 1 : at;
            return;
        }
        if (gp_state.screen == GP_MODELS) {
            int n = gp_fx_models(gp_state.sel);
            gp_state.cursor = ((gp_state.cursor + steps) % n + n) % n;
            s.pending = 1;
            s.cursor_at = now_ms;
            return;
        }
        gp_state.confirm = 0;
        gp_state.done = 0;
        gp_state.foot_full = 0;
        gp_state.learning = 0;
        gp_state.links_full = 0;
        int n = items(), dir = steps > 0 ? 1 : -1;
        for (int left = steps * dir; left > 0; left--)
            do
                gp_state.focus = (gp_state.focus + dir + n) % n;
            while (!reachable(gp_state.focus));
        if (gp_state.screen == GP_FULL && gp_state.focus >= FULL_ROW)
            gp_state.row = gp_state.focus - FULL_ROW;
        return;
    }
    if (gp_state.screen == GP_TUNER) {
        if (encoder == 1)
            gp_state.a4 = clamp(gp_state.a4 + steps, GP_A4_MIN, GP_A4_MAX);
        return;
    }
    if (gp_state.screen == GP_GLOBAL) {
        global_turn(encoder, steps);
        return;
    }
    if (gp_state.screen == GP_LOOPER) {
        gp_looper_turn(encoder, steps);
        return;
    }
    if (gp_state.screen == GP_EQ_SCREEN) {
        gp_eq_turn(gp_state.focus, encoder, steps);
        return;
    }
    if (gp_state.screen == GP_LINK) {
        link_turn(encoder, steps);
        return;
    }
    if (gp_state.screen == GP_MENU || gp_state.screen == GP_CONTROLS || gp_state.screen == GP_MIDI)
        return;
    if (gp_state.screen == GP_LIST) {
        pick_step(encoder == 3 ? 0 : encoder, steps);
        return;
    }
    if (gp_state.screen == GP_SAVE) {
        if (encoder < 3)
            pick_step(encoder, steps);
        return;
    }
    if (gp_state.screen == GP_NAME) {
        if (encoder == 1) {
            int c = gp_state.caret + steps, n = name_length();
            gp_state.caret = c < 0 ? 0 : c > n ? n : c;
        } else if (encoder == 2) {
            int f = gp_state.focus + steps * GP_KEYS_PER_ROW;
            gp_state.focus = f < 0 ? gp_state.focus : f >= KEY_COUNT ? KEY_COUNT - 1 : f;
        }
        return;
    }
    if (gp_state.screen == GP_MODELS) {
        if (encoder == 1) {
            if (gp_state.adding)
                next_menu(steps);
            else
                next_block(steps);
            return;
        }
        if (encoder == 2) {
            next_type(steps);
        } else {
            int c = gp_state.cursor + steps, n = gp_fx_models(gp_state.sel);
            gp_state.cursor = c < 0 ? 0 : c >= n ? n - 1 : c;
        }
        s.pending = 1;
        s.cursor_at = now_ms;
        return;
    }
    if (gp_state.moving)
        return;
    if (gp_state.screen == GP_EDIT && gp_state.focus < EDIT_PLACE + GP_PLACES && focus_block() < 0)
        return;                         /* the screen shows no values there */
    int block = gp_app_shown();
    int k = (gp_state.screen != GP_HOME ? 3 * gp_app_row() : 0) + encoder - 1;
    if (k >= gp_fx_params(block))
        return;
    struct gp_param p;
    gp_fx_param(block, k, &p);
    if ((p.max - p.min) / p.step > 200.0f && now_ms - s.turned_at[encoder] < FAST_MS)
        steps *= FAST_STEPS;
    s.turned_at[encoder] = now_ms;
    float before[GP_KNOBS];
    gp_fx_knobs(block, before);
    gp_state.changed |= gp_fx_turn(block, k, steps);
    gp_presets_turned(block, before);
}

/* the preset in use into the settings, once it has stayed a while: stepping through them writes nothing */
static void keep_preset(uint32_t now_ms)
{
    if (gp_state.preset != s.seen) {
        s.seen = gp_state.preset;
        s.seen_at = now_ms;
    } else if (gp_state.preset != s.kept && now_ms - s.seen_at >= KEEP_MS) {
        s.kept = gp_state.preset;
        gp_presets_settings_save();
    }
}

void gp_app_keys(int e0_down, int back_down, int edit_down, int save_down, uint32_t now_ms)
{
    s.now = now_ms;
    keep_preset(now_ms);
    if (s.active || e0_down || back_down || edit_down || save_down) {
        s.active = 0;
        gp_state.used_at = (int32_t)now_ms;
        gp_state.dark = 0;
    } else if (gp_state.screen_off && gp_state.screen != GP_TUNER &&
               now_ms - (uint32_t)gp_state.used_at >= (uint32_t)gp_state.screen_off * 60000u) {
        gp_state.dark = 1;
    }
    if (e0_down && !s.e0) {
        s.e0_at = now_ms;
        s.e0_held = 0;
    }
    gp_state.hold = 0;
    if (e0_down && !s.e0_held && holdable()) {
        uint32_t t = now_ms - s.e0_at;
        if (t >= GP_HOLD_MS) {
            s.e0_held = 1;
            held();
        } else {
            gp_state.hold = (int32_t)(t * 100 / GP_HOLD_MS);
        }
    }
    if (!e0_down && s.e0 && !s.e0_held)
        click();
    s.e0 = e0_down;

    if (s.pending && now_ms - s.cursor_at >= LOAD_MS)
        load_cursor();

    if (save_down && !s.save && !gp_state.moving) {
        if (gp_state.screen == GP_HOME || gp_state.screen == GP_EDIT || gp_state.screen == GP_FULL ||
            gp_state.screen == GP_CONTROLS || gp_state.screen == GP_MIDI || gp_state.screen == GP_LINK) {
            open_save();
        } else if (gp_state.screen == GP_SAVE) {
            save();
        } else if (gp_state.screen == GP_NAME) {
            type_key(KEY_DONE);
        }
    }
    s.save = save_down;

    if (edit_down && !s.edit && !gp_state.moving) {
        if (gp_state.screen == GP_LIST || gp_state.screen == GP_SAVE || gp_state.screen == GP_NAME)
            close_screen();
        else if (gp_state.screen == GP_MODELS)
            leave_models(0);
        else if (gp_state.screen == GP_EDIT)
            go_home();
        else if (gp_state.screen == GP_FULL)
            back();
        else {
            if (gp_state.screen != GP_HOME)
                go_home();
            go_edit(gp_state.sel);
        }
    }
    s.edit = edit_down;

    if (back_down && !s.back) {
        s.back_at = now_ms;
        s.back_held = 0;
    }
    if (back_down && !s.back_held && now_ms - s.back_at >= GP_HOLD_MS) {
        s.back_held = 1;
        gp_state.moving = 0;
        if (gp_state.screen == GP_MODELS)
            leave_models(0);
        else if (gp_state.screen == GP_LIST || gp_state.screen == GP_SAVE || gp_state.screen == GP_NAME)
            close_screen();
        go_home();
    }
    if (!back_down && s.back && !s.back_held)
        back();
    s.back = back_down;
}

static int stomp_mask(int foot)
{
    int mask = 0;
    for (int k = 0; k < gp_app_blocks(); k++)
        mask |= 1 << gp_app_block(k);
    return mask & gp_state.stomp_blocks[foot];
}

int gp_app_stomp_block(int foot, int k)
{
    int mask = stomp_mask(foot);
    for (int i = 0; i < gp_app_blocks(); i++) {
        int b = gp_app_block(i);
        if (mask >> b & 1 && !k--)
            return b;
    }
    return -1;
}

int gp_app_stomp_on(int foot)
{
    int b = gp_app_stomp_block(foot, 0);
    return b >= 0 && gp_state.on[b];
}

/* all the blocks of the footswitch the way the first one is not */
static void stomp_press(int foot)
{
    int on = !gp_app_stomp_on(foot), b;
    gp_state.full = 0;
    for (int k = 0; (b = gp_app_stomp_block(foot, k)) >= 0; k++)
        if (gp_state.on[b] != on)
            toggle(b);
}

static void set_on(int b, int on)
{
    if (gp_app_place(b) >= 0 && gp_state.on[b] != on)
        toggle(b);
}

static void tuner_as(int on)
{
    if (on && gp_state.screen != GP_TUNER && !typing() && !gp_state.moving && gp_state.screen != GP_MODELS &&
        gp_state.screen != GP_GLOBAL)
        open_tuner();
    else if (!on && gp_state.screen == GP_TUNER)
        close_tuner();
}

static void preset_step(int step)
{
    gp_app_remote_preset((gp_state.preset + step + GP_PRESETS) % GP_PRESETS);
}

static void run_scene(int scene)
{
    if (gp_state.screen == GP_MODELS) {
        settle();
        settled();
    }
    gp_presets_scene(scene);
}

int gp_app_scene_blocks(int scene) { return gp_presets_scene_blocks(scene); }

void gp_app_remote_scene(int n)
{
    s.active = 1;
    if (n >= 0 && n < GP_SCENES && n != gp_state.scene)
        run_scene(n);
}

void gp_app_remote_bpm(int bpm)
{
    s.active = 1;
    set_bpm(bpm);
}

static void run_link(const struct control *l, int value)
{
    int down = value >= 64;
    if (l->action == CA_BLOCK) {
        set_on(l->slot, l->arg ? !down : down);
    } else if (l->action == CA_PARAM) {
        if (gp_midi_param(l) >= 0)
            gp_fx_set_knob(l->slot, gp_fx_param_knob(l->slot, gp_midi_param(l)),
                           l->off + (l->on - l->off) * (float)value / 127.0f);
    } else if (!down) {
        return;
    } else if (l->action == CA_SCENE) {
        run_scene(l->arg == SCENE_NEXT ? (gp_state.scene + 1) % GP_SCENES :
                  l->arg == SCENE_PREV ? (gp_state.scene + GP_SCENES - 1) % GP_SCENES : l->arg);
    } else if (l->action == CA_FN) {
        if (l->arg == FSF_PRESET_UP || l->arg == FSF_PRESET_DOWN)
            preset_step(l->arg == FSF_PRESET_UP ? 1 : -1);
        else if (l->arg == FSF_TAP)
            tap(s.now);
        else if (l->arg == FSF_TUNER)
            tuner_as(gp_state.screen != GP_TUNER);
        else if (l->arg == FSF_MODE)
            toggle_stomp();
    }
}

/* a footswitch of the jack: each press turns the block or the value the other way */
static void press_link(const struct control *l)
{
    if (l->action == CA_BLOCK) {
        if (gp_app_place(l->slot) >= 0)
            toggle(l->slot);
    } else if (l->action == CA_PARAM) {
        int k = gp_midi_param(l);
        if (k < 0)
            return;
        struct gp_param p;
        gp_fx_param(l->slot, k, &p);
        run_link(l, p.value == l->on ? 0 : 127);
    } else {
        run_link(l, 127);
    }
}

/* the links of `cc` in the table: whether it has any */
static int run_links(const struct gp_links *t, int key, int value)
{
    int found = 0;
    for (int i = 0; i < t->n; i++)
        if (t->c[i].key == key) {
            found = 1;
            if (value >= 0)
                run_link(&t->c[i], value);
            else
                press_link(&t->c[i]);
        }
    return found;
}

/* the link editor is waiting for a source: this is it (-1: one that takes no link) */
static int learned(int key)
{
    if (!gp_state.learning || gp_state.screen != GP_LINK)
        return 0;
    int global = 0;
    struct control *l = gp_midi_link(gp_state.link, &global);
    if (l && key >= 0) {
        l->key = (uint8_t)key;
        gp_state.learning = 0;
        link_touched(global);
    }
    return 1;
}

void gp_app_ext(int n)
{
    int key = n ? CK_EXT2 : CK_EXT1;
    s.active = 1;
    gp_state.full = 0;
    if (learned(key))
        return;
    if (!run_links(&gp_links_preset, key, -1) && !run_links(&gp_links_global, key, -1))
        preset_step(n ? 1 : -1);
}

void gp_app_pedal(int value)
{
    s.active = 1;
    gp_state.full = 0;
    /* learning takes the pedal once it has moved a good way */
    if (gp_state.learning && gp_state.screen == GP_LINK) {
        if (s.pedal_from < 0)
            s.pedal_from = value;
        else if (value - s.pedal_from > 30 || s.pedal_from - value > 30)
            learned(CK_EXP2);
        return;
    }
    s.pedal_from = -1;
    if (!run_links(&gp_links_preset, CK_EXP2, value))
        run_links(&gp_links_global, CK_EXP2, value);
}

void gp_app_cc(int cc, int value)
{
    s.active = 1;
    gp_state.full = 0;
    if (learned(CK_MIDI_CC_OK(cc) ? CK_MIDI + cc : -1))
        return;
    if (CK_MIDI_CC_OK(cc) && (run_links(&gp_links_preset, CK_MIDI + cc, value) ||
                              run_links(&gp_links_global, CK_MIDI + cc, value)))
        return;
    int k = cc - 43;
    if (k >= 0 && k < 12) {
        if (k < gp_app_blocks())
            set_on(gp_app_block(k), value >= 64);
    } else if (cc == 24 || cc == 25) {
        preset_step(cc == 25 ? 1 : -1);
    } else if (cc == 30) {
        if (value < GP_SCENES)
            run_scene(value);
    } else if (cc == 31) {
        if (value >= FEET_MODES)
            toggle_stomp();
        else if (value != gp_state.stomp)
            set_feet(value);
    } else if (cc == 58) {
        tuner_as(value >= 64);
    } else if (cc == 68) {
        s.tempo_high = value;
    } else if (cc == 69) {
        set_bpm(40 + value + 128 * s.tempo_high);
        s.tempo_high = 0;
    } else if (cc == 70) {
        tap(s.now);
    }
}

void gp_app_program(int n)
{
    s.active = 1;
    gp_app_remote_preset(n);
}

static int typing(void)
{
    return gp_state.screen == GP_LIST || gp_state.screen == GP_SAVE || gp_state.screen == GP_NAME;
}

void gp_app_foot_a(void)
{
    s.active = 1;
    if (gp_state.screen == GP_LOOPER) {
        gp_looper_main();
        return;
    }
    if (typing())
        return;
    if (gp_state.screen == GP_HOME) {
        if (gp_state.stomp == FEET_STOMP && taps(0))
            tap(s.now);
        else if (gp_state.stomp == FEET_STOMP)
            stomp_press(0);
        else if (gp_state.stomp == FEET_SCENES)
            run_scene((gp_state.scene + GP_SCENES - 1) % GP_SCENES);
        else
            gp_app_preset(-1);
    } else if (gp_state.screen == GP_TUNER) {
        close_tuner();
    } else if (gp_state.screen == GP_CONTROLS) {
        assign(0);
    } else if (gp_state.moving) {
        delete_picked();
    } else if (gp_state.screen == GP_EDIT) {
        step_block(-1);                     /* the chain: A the previous block, B the next (E0 on ON switches it) */
    } else if (gp_state.screen == GP_MODELS || gp_state.screen == GP_FULL) {
        toggle(gp_app_shown());             /* on the models screen: the block being chosen */
    }
}

/* the block shown goes to the next (dir 1) or previous one of the chain */
static void step_block(int dir)
{
    int under = gp_state.screen == GP_EDIT && focus_block() >= 0;
    int n = gp_app_blocks();
    if (!n)
        return;
    int k = (rank(gp_app_shown()) + dir + n) % n;
    select(gp_app_block(k));
    if (under)                          /* the highlight was on a block: it follows */
        gp_state.focus = EDIT_PLACE + gp_app_place(gp_state.sel);
    if (gp_state.screen == GP_FULL && gp_state.focus >= FULL_ROW)
        gp_state.focus = FULL_ROW;
}

void gp_app_foot_b(void)
{
    s.active = 1;
    if (gp_state.screen == GP_LOOPER) {
        gp_looper_other();
        return;
    }
    if (gp_state.screen == GP_HOME) {
        if (gp_state.stomp == FEET_STOMP && taps(1))
            tap(s.now);
        else if (gp_state.stomp == FEET_STOMP)
            stomp_press(1);
        else if (gp_state.stomp == FEET_SCENES)
            run_scene((gp_state.scene + 1) % GP_SCENES);
        else
            gp_app_preset(1);
        return;
    }
    if (gp_state.screen == GP_TUNER) {
        close_tuner();
        return;
    }
    if (gp_state.screen == GP_CONTROLS) {
        assign(1);
        return;
    }
    if (gp_state.moving || (gp_state.screen != GP_EDIT && gp_state.screen != GP_FULL))
        return;
    step_block(1);
}

int gp_app_foot_hold_ms(int foot)
{
    (void)foot;
    return GP_HOLD_MS;
}

void gp_app_foot_hold(int foot)
{
    s.active = 1;
    if (gp_state.screen == GP_LOOPER) {
        if (foot)
            gp_looper_clear();
        return;
    }
    gp_app_preset(foot ? 1 : -1);
}

void gp_app_bt(void)
{
    s.active = 1;
    gp_state.bt = !gp_state.bt;
    gp_presets_settings_save();
}

void gp_app_global(void)
{
    s.active = 1;
    gp_state.moving = 0;
    if (gp_state.screen == GP_GLOBAL) {
        gp_state.confirm = 0;
        back();
        return;
    }
    if (gp_state.screen == GP_MODELS)
        leave_models(0);
    else if (typing())
        close_screen();
    else if (gp_state.screen == GP_TUNER)
        close_tuner();
    if (gp_state.screen == GP_GLOBAL)   /* the tuner was opened over it */
        return;
    if (gp_state.screen == GP_MIDI || gp_state.screen == GP_LINK)
        gp_presets_midi_save();
    gp_state.learning = 0;
    if (gp_state.screen == GP_EQ_SCREEN)
        gp_presets_eq_save();
    if (gp_state.screen == GP_HOME)
        s.home_focus = gp_state.focus;
    s.global_home = 1;                  /* BACK: home */
    gp_state.screen = GP_GLOBAL;
    gp_state.focus = 0;
    gp_state.confirm = 0;
}

void gp_app_foot_both(void)
{
    s.active = 1;
    if (gp_state.screen == GP_TUNER)
        close_tuner();
    else if (!typing() && !gp_state.moving && gp_state.screen != GP_MODELS && gp_state.screen != GP_GLOBAL)
        open_tuner();
}

int gp_app_led(int foot)
{
    if (gp_state.screen == GP_HOME)
        return gp_state.stomp != FEET_STOMP ? (foot ? -1 : 0)
             : taps(foot) ? s.now % (60000u / (uint32_t)gp_state.bpm) < 80u     /* the beat */
             : gp_app_stomp_on(foot);
    if (gp_state.screen == GP_CONTROLS)
        return gp_state.stomp_blocks[foot] >> gp_app_block(gp_state.focus) & 1;
    if (foot)
        return -1;
    if (gp_state.screen != GP_EDIT && gp_state.screen != GP_MODELS && gp_state.screen != GP_FULL)
        return 0;
    if (gp_state.screen == GP_EDIT)
        return gp_state.moving ? gp_app_can_delete() : 0;   /* A goes to the previous block: lit only to delete */
    return gp_state.on[gp_app_shown()];
}

static void open_menu(void)
{
    if (gp_state.screen == GP_HOME)
        s.home_focus = gp_state.focus;
    gp_state.screen = GP_MENU;
    gp_state.focus = MENU_CHAIN;
}

static void open_tuner(void)
{
    if (gp_state.screen == GP_HOME)
        s.home_focus = gp_state.focus;
    s.tuner_from = gp_state.screen;
    s.tuner_focus = gp_state.focus;
    gp_state.screen = GP_TUNER;
    gp_state.focus = 0;
    gp_status.tuner_valid = 0;
}

static void close_tuner(void)
{
    gp_presets_settings_save();         /* the reference, if E1 moved it */
    gp_state.screen = s.tuner_from;
    gp_state.focus = s.tuner_focus;
}

static void go_full(void)
{
    gp_state.screen = GP_FULL;
    gp_state.focus = FULL_ROW + gp_state.row;
}


/* -60..0 dB, 2 dB a segment, falling one segment a call */
static int segments(float peak, int old)
{
    union { float f; uint32_t u; } v = { .f = peak };
    float db = peak > 0.0f ? ((float)v.u * 1.1920929e-7f - 126.94f) * 6.0206f : -100.0f;
    int n = db > -60.0f ? (int)((db + 60.0f) / 2.0f) : 0;
    n = n > 30 ? 30 : n;
    return n >= old ? n : old - 1;
}

void gp_app_meters(float in, float out)
{
    gp_status.meter_in = segments(in, gp_status.meter_in);
    gp_status.meter_out = segments(out, gp_status.meter_out);
}
