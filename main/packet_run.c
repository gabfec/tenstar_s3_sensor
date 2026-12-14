/*
 * SCION Packet Run - a tilt maze for the TENSTAR TS-ESP32-S3.
 *
 * You are a network packet (the white ball). Tilt the board to roll it from the
 * sending AS (start) to the destination AS (the "C"). The ideas come from SCION:
 *
 *   - several paths: every level has more than one route to the goal
 *   - link failures: yellow-framed cells are links that fail during the level.
 *     They blink red for 2 s and then become walls, so you must take another path
 *     (in SCION the sender simply switches to another of its paths)
 *   - DDoS zones (pulsing red) and black holes (purple rings) drop the packet
 *
 * How it works:
 *   - The screen is a 16 x 9 grid of 15 px cells (= 240 x 135 pixels).
 *   - An LVGL timer calls tick() every 20 ms inside the LVGL task, so no display
 *     locking is needed there.
 *   - Physics: tilt (in g) -> acceleration -> velocity -> position, with some
 *     friction. The ball is moved in steps of at most 1 px and a step is undone if
 *     the ball would overlap a wall, which also makes it bounce back a little.
 *
 * Accelerometer axes, measured on the board lying flat with the screen up:
 *   right edge down -> y negative, bottom edge down -> x positive.
 * So "ball rolls right" = -y and "ball rolls down the screen" = +x.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bsp/tenstar_s3.h"
#include "packet_run.h"

#define CELL        15          /* cell size in pixels */
#define COLS        16
#define ROWS        9
#define BALL_R      4           /* ball "radius": the ball is 9 x 9 px */

#define TICK_MS     20
#define ACC_SCALE   600.0f      /* px/s^2 per g of tilt */
#define MAX_SPEED   140.0f      /* px/s */
#define FRICTION    1.2f        /* fraction of speed lost per second */
#define BOUNCE      0.3f        /* speed kept (reversed) after hitting a wall */
#define DEADZONE    0.02f       /* ignore tilts smaller than this (g) */

#define LINK_FAIL_FIRST_MS  5000   /* first link fails 5 s into the level */
#define LINK_FAIL_STEP_MS   4000   /* each further link 4 s later */
#define LINK_WARN_MS        2000   /* blink this long before failing */
#define LOST_PAUSE_MS       1500

#define MAX_LINKS   4
#define MAX_DDOS    8

/* Level maps. '#' wall  '.' free  'S' start  'G' goal (destination AS)
 * 'X' link that will fail  'D' DDoS zone  'O' black hole
 * All levels were checked with a script: the goal is reachable even after every
 * 'X' has failed, and in levels 2 and 3 the 'X' links are shortcuts. */
static const char *const LEVELS[][ROWS] = {
    {
        "################",
        "#S.......#.D.#.#",
        "#######.D..#...#",
        "#.#...#..#.#O#.#",
        "#.#.#.#..#.#.#.#",
        "#........#...#.#",
        "#.#.######.#.#.#",
        "#..........#..G#",
        "################",
    },
    {
        "################",
        "#S#...#........#",
        "#.#.#.#..#.#####",
        "#...#.#.D......#",
        "##.##D####..##.#",
        "#..D#......O.#.#",
        "#.#.##.#####.#.#",
        "#.......X.....G#",
        "################",
    },
    {
        "################",
        "#S...D#D.......#",
        "###D..#O.#####.#",
        "#......X.....#.#",
        "#.#.######.#.#.#",
        "#.#......#.#...#",
        "#.#.###..#.#.#O#",
        "#...#..D...X..G#",
        "################",
    },
};
#define NUM_LEVELS ((int)(sizeof(LEVELS) / sizeof(LEVELS[0])))

/* Colours */
#define COL_WALL     0x1C2B5A
#define COL_FAILED   0x6A1B1B
#define COL_LINK     0xD0A800
#define COL_ALERT    0xE02020
#define COL_DDOS     0xC01818
#define COL_HOLE     0x9B30FF
#define COL_GOAL     0x6E7BFF
#define COL_START    0x3A4A80

typedef enum { ST_TITLE, ST_PLAY, ST_LOST, ST_DELIVERED, ST_FINISHED } state_t;

typedef struct {
    lv_obj_t *obj;
    int r, c;
    uint32_t fail_ms;            /* time into the level when it fails */
    bool failed;
} link_t;

static struct {
    state_t state;
    int level;
    uint32_t level_t0, state_t0, last_tick, total_ms, hud_t;
    float x, y, vx, vy;          /* ball centre (px) and velocity (px/s) */
    float ax0, ay0;              /* accelerometer reading when held flat */
    char grid[ROWS][COLS + 1];
    lv_obj_t *board, *ball, *hud, *msg;
    link_t links[MAX_LINKS];
    int n_links;
    lv_obj_t *ddos[MAX_DDOS];
    int n_ddos;
    bool btn_prev;
} g;

/* ------------------------------------------------------------ drawing */

static lv_obj_t *cell_obj(int r, int c, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(g.board);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, CELL, CELL);
    lv_obj_set_pos(o, c * CELL, r * CELL);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void draw_goal(int r, int c)
{
    /* The destination: a "C" drawn as an arc open to the right */
    lv_obj_t *arc = lv_arc_create(g.board);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(arc, CELL - 2, CELL - 2);
    lv_obj_set_pos(arc, c * CELL + 1, r * CELL + 1);
    lv_arc_set_bg_angles(arc, 45, 315);
    lv_obj_set_style_arc_width(arc, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(COL_GOAL), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(arc, 0, 0);
}

static void show_msg(const char *text)
{
    lv_label_set_text(g.msg, text);
    lv_obj_remove_flag(g.msg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(g.msg);
}

static void hide_msg(void)
{
    lv_obj_add_flag(g.msg, LV_OBJ_FLAG_HIDDEN);
}

static void load_level(int n)
{
    lv_obj_clean(g.board);
    g.n_links = 0;
    g.n_ddos = 0;

    for (int r = 0; r < ROWS; r++) {
        memcpy(g.grid[r], LEVELS[n][r], COLS);
        g.grid[r][COLS] = '\0';
        for (int c = 0; c < COLS; c++) {
            switch (g.grid[r][c]) {
            case '#':
                cell_obj(r, c, COL_WALL);
                break;
            case 'S': {
                lv_obj_t *o = cell_obj(r, c, 0x000000);
                lv_obj_set_style_border_color(o, lv_color_hex(COL_START), 0);
                lv_obj_set_style_border_width(o, 1, 0);
                g.x = c * CELL + CELL / 2.0f;
                g.y = r * CELL + CELL / 2.0f;
                break;
            }
            case 'G':
                draw_goal(r, c);
                break;
            case 'X':
                if (g.n_links < MAX_LINKS) {
                    link_t *l = &g.links[g.n_links];
                    l->obj = cell_obj(r, c, 0x000000);
                    lv_obj_set_style_border_color(l->obj, lv_color_hex(COL_LINK), 0);
                    lv_obj_set_style_border_width(l->obj, 1, 0);
                    l->r = r;
                    l->c = c;
                    l->fail_ms = LINK_FAIL_FIRST_MS + g.n_links * LINK_FAIL_STEP_MS;
                    l->failed = false;
                    g.n_links++;
                }
                break;
            case 'D':
                if (g.n_ddos < MAX_DDOS) {
                    g.ddos[g.n_ddos++] = cell_obj(r, c, COL_DDOS);
                }
                break;
            case 'O': {
                lv_obj_t *o = cell_obj(r, c, 0x000000);
                lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_style_border_color(o, lv_color_hex(COL_HOLE), 0);
                lv_obj_set_style_border_width(o, 2, 0);
                break;
            }
            }
        }
    }

    /* The ball last, so it is drawn on top of everything on the board */
    g.ball = lv_obj_create(g.board);
    lv_obj_remove_style_all(g.ball);
    lv_obj_set_size(g.ball, 2 * BALL_R + 1, 2 * BALL_R + 1);
    lv_obj_set_style_radius(g.ball, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g.ball, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(g.ball, LV_OPA_COVER, 0);
    lv_obj_set_pos(g.ball, (int)g.x - BALL_R, (int)g.y - BALL_R);

    g.vx = g.vy = 0;
    g.level = n;
    g.level_t0 = g.last_tick = lv_tick_get();
    g.state = ST_PLAY;
    hide_msg();
    lv_obj_remove_flag(g.hud, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------ physics */

static bool solid(int r, int c)
{
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS) {
        return true;
    }
    return g.grid[r][c] == '#' || g.grid[r][c] == 'F';   /* 'F' = failed link */
}

/* Would a ball centred at (x, y) overlap a wall? (the ball is treated as a square) */
static bool hits_wall(float x, float y)
{
    int c0 = (int)floorf((x - BALL_R) / CELL), c1 = (int)floorf((x + BALL_R) / CELL);
    int r0 = (int)floorf((y - BALL_R) / CELL), r1 = (int)floorf((y + BALL_R) / CELL);
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (solid(r, c)) {
                return true;
            }
        }
    }
    return false;
}

static void move_ball(float dt)
{
    float dx = g.vx * dt, dy = g.vy * dt;
    int steps = (int)ceilf(fmaxf(fabsf(dx), fabsf(dy)));   /* at most 1 px per step */
    if (steps < 1) {
        steps = 1;
    }
    for (int i = 0; i < steps; i++) {
        /* x and y separately, so the ball slides along a wall instead of sticking */
        if (!hits_wall(g.x + dx / steps, g.y)) {
            g.x += dx / steps;
        } else {
            g.vx = -g.vx * BOUNCE;
            dx = 0;
        }
        if (!hits_wall(g.x, g.y + dy / steps)) {
            g.y += dy / steps;
        } else {
            g.vy = -g.vy * BOUNCE;
            dy = 0;
        }
    }
    lv_obj_set_pos(g.ball, (int)lroundf(g.x) - BALL_R, (int)lroundf(g.y) - BALL_R);
}

/* ------------------------------------------------------------ game logic */

static void packet_lost(const char *why)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "Packet lost!\n%s", why);
    show_msg(buf);
    g.state = ST_LOST;
    g.state_t0 = lv_tick_get();
}

static void update_links(uint32_t t)
{
    int br = (int)(g.y / CELL), bc = (int)(g.x / CELL);
    for (int i = 0; i < g.n_links; i++) {
        link_t *l = &g.links[i];
        if (l->failed) {
            continue;
        }
        if (t >= l->fail_ms) {
            l->failed = true;
            g.grid[l->r][l->c] = 'F';
            lv_obj_set_style_bg_color(l->obj, lv_color_hex(COL_FAILED), 0);
            lv_obj_set_style_border_width(l->obj, 0, 0);
            if (br == l->r && bc == l->c) {
                packet_lost("The link failed under you.");
            }
        } else if (t + LINK_WARN_MS >= l->fail_ms) {
            /* warning: blink red 4 times per second */
            bool on = (t / 125) % 2;
            lv_obj_set_style_bg_color(l->obj, lv_color_hex(on ? COL_ALERT : 0x000000), 0);
        }
    }
}

static void play_step(uint32_t now)
{
    float dt = (now - g.last_tick) / 1000.0f;
    g.last_tick = now;
    if (dt > 0.05f) {
        dt = 0.05f;
    }

    float ax, ay, az;
    if (bsp_get_acceleration(&ax, &ay, &az) == ESP_OK) {
        float tx = -(ay - g.ay0);           /* tilt to the right -> positive */
        float ty = ax - g.ax0;              /* tilt towards you  -> positive */
        if (fabsf(tx) < DEADZONE) {
            tx = 0;
        }
        if (fabsf(ty) < DEADZONE) {
            ty = 0;
        }
        g.vx += tx * ACC_SCALE * dt;
        g.vy += ty * ACC_SCALE * dt;
    }
    g.vx -= g.vx * FRICTION * dt;
    g.vy -= g.vy * FRICTION * dt;
    float speed = sqrtf(g.vx * g.vx + g.vy * g.vy);
    if (speed > MAX_SPEED) {
        g.vx *= MAX_SPEED / speed;
        g.vy *= MAX_SPEED / speed;
    }
    move_ball(dt);

    uint32_t t = now - g.level_t0;
    update_links(t);
    if (g.state != ST_PLAY) {
        return;
    }

    /* DDoS zones pulse */
    lv_opa_t opa = (lv_opa_t)(150 + 100 * sinf(t / 150.0f));
    for (int i = 0; i < g.n_ddos; i++) {
        lv_obj_set_style_bg_opa(g.ddos[i], opa, 0);
    }

    /* What is under the centre of the ball? */
    switch (g.grid[(int)(g.y / CELL)][(int)(g.x / CELL)]) {
    case 'D':
        packet_lost("Dropped by DDoS traffic.");
        return;
    case 'O':
        packet_lost("Fell into a black hole.");
        return;
    case 'G': {
        char buf[128];
        g.total_ms += t;
        snprintf(buf, sizeof(buf), "Packet delivered!\n%.1f s\n\n%s", t / 1000.0f,
                 g.level + 1 < NUM_LEVELS ? "BOOT: next network" : "BOOT: results");
        show_msg(buf);
        g.state = ST_DELIVERED;
        return;
    }
    }

    if (now - g.hud_t >= 100) {
        g.hud_t = now;
        lv_label_set_text_fmt(g.hud, "Network %d/%d   %.1f s", g.level + 1, NUM_LEVELS,
                              t / 1000.0f);
    }
}

static void show_title(void)
{
    lv_obj_clean(g.board);
    lv_obj_add_flag(g.hud, LV_OBJ_FLAG_HIDDEN);
    show_msg("SCION Packet Run\n\n"
             "Tilt to route the packet to the C.\n"
             "Avoid DDoS zones and black holes.\n"
             "Links can fail: find another path!\n\n"
             "Hold the board flat, press BOOT");
    g.state = ST_TITLE;
}

static void tick(lv_timer_t *timer)
{
    uint32_t now = lv_tick_get();
    bool btn = bsp_button_pressed();
    bool click = btn && !g.btn_prev;        /* react to the press, not to holding */
    g.btn_prev = btn;

    switch (g.state) {
    case ST_TITLE:
        if (click) {
            /* Remember how the board is held now as "flat" */
            float az;
            bsp_get_acceleration(&g.ax0, &g.ay0, &az);
            g.total_ms = 0;
            load_level(0);
        }
        break;
    case ST_PLAY:
        play_step(now);
        break;
    case ST_LOST:
        if (now - g.state_t0 >= LOST_PAUSE_MS) {
            load_level(g.level);            /* try the same network again */
        }
        break;
    case ST_DELIVERED:
        if (click) {
            if (g.level + 1 < NUM_LEVELS) {
                load_level(g.level + 1);
            } else {
                char buf[96];
                snprintf(buf, sizeof(buf), "All packets delivered!\nTotal time %.1f s\n\n"
                         "BOOT: play again", g.total_ms / 1000.0f);
                show_msg(buf);
                g.state = ST_FINISHED;
            }
        }
        break;
    case ST_FINISHED:
        if (click) {
            show_title();
        }
        break;
    }
}

/* ------------------------------------------------------------ start */

void packet_run_start(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    /* Everything of a level goes into this full-screen container */
    g.board = lv_obj_create(scr);
    lv_obj_remove_style_all(g.board);
    lv_obj_set_size(g.board, COLS * CELL, ROWS * CELL);
    lv_obj_remove_flag(g.board, LV_OBJ_FLAG_SCROLLABLE);

    /* Level and time, written over the top wall row */
    g.hud = lv_label_create(scr);
    lv_obj_set_style_text_font(g.hud, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g.hud, lv_color_hex(0xFFD000), 0);
    lv_obj_align(g.hud, LV_ALIGN_TOP_RIGHT, -4, 1);
    lv_label_set_text(g.hud, "");

    /* Pop-up messages */
    g.msg = lv_label_create(scr);
    lv_obj_set_style_text_font(g.msg, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g.msg, lv_color_white(), 0);
    lv_obj_set_style_text_align(g.msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(g.msg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g.msg, LV_OPA_80, 0);
    lv_obj_set_style_border_color(g.msg, lv_color_hex(COL_GOAL), 0);
    lv_obj_set_style_border_width(g.msg, 1, 0);
    lv_obj_set_style_radius(g.msg, 4, 0);
    lv_obj_set_style_pad_all(g.msg, 6, 0);

    show_title();
    lv_timer_create(tick, TICK_MS, NULL);
}
