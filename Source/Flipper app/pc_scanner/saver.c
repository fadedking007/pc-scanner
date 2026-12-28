// The screen saver: something that moves around while nobody is using the PC.
#include "pc.h"
#include <stdio.h>

#define DARK_MS (5 * 60000)

void saver_start(Pc* p) {
    p->saver = true;
    p->saver_kept = false;
    p->saver_from = p->drive.clock;
}

// How long the PC hasn't been used, in ms. It keeps counting when the PC is asleep or off.
static uint32_t idle(const Pc* p) {
    // An older PC program doesn't say, so then there's no telling
    if(p->live && !p->idle_known) return 0;
    return p->idle * 1000 + (p->drive.clock - p->idle_when);
}

void saver_tick(Pc* p) {
    static const uint8_t minutes[] = {5, 10, 20, 30};
    uint32_t now = p->drive.clock;
    if(!p->used) p->used = p->idle_when = now ? now : 1;
    // Games and anything that needs an answer always go first
    bool playing = p->live && (p->game.on || p->drive.state == DriveOn);
    bool warned = p->live && p->warn && (p->set[SetMessage] || p->frame - p->warn_frame < 60);
    if(playing || warned || p->booting || p->low_show || p->job != JobIdle || p->update.state != UpdateOff) {
        p->saver = false;
        p->used = now ? now : 1;
        return;
    }
    uint32_t away = idle(p), wait = minutes[p->set[SetSaverAfter]] * 60000u;
    // Someone is back
    if(p->saver && !p->saver_kept && away < 8000) p->saver = false;
    // After a button on the Flipper it also waits that long, so it can be used in the meantime
    if(!p->saver && p->set[SetSaver] && away >= wait && now - p->used >= wait) saver_start(p);
}

bool saver_key(Pc* p, bool press, bool release) {
    p->used = p->drive.clock ? p->drive.clock : 1;
    if(p->saver) {
        // Letting go of the button that started it doesn't count
        if(release) return true;
        p->saver = false;
        p->eat = press;
        return true;
    }
    if(!p->eat) return false;
    if(release) p->eat = false;
    return true;
}

bool saver_dark(const Pc* p) {
    return p->saver && p->drive.clock - p->saver_from >= DARK_MS;
}

// Back and forth between 0 and range. Forward says which way it's going.
static int bounce(uint32_t ms, int speed, int range, int from, bool* forward) {
    uint32_t at = (ms / 10 * speed / 100 + from) % (range * 2);
    if(forward) *forward = at < (uint32_t)range;
    return at < (uint32_t)range ? (int)at : range * 2 - (int)at;
}

// ---------- the car ----------

typedef struct {
    Canvas* c;
    int x, y;
    bool right;
} Spot;

// Everything on the car is drawn as if it faces right, and turned around here
static void part(const Spot* s, int x, int y, int w, int h) {
    canvas_draw_box(s->c, s->right ? s->x + x : s->x + 38 - x - w, s->y + y, w, h);
}

static void wheel(const Spot* s, int x, uint32_t turn) {
    int at = s->right ? s->x + x : s->x + 37 - x, y = s->y + 12;
    canvas_set_color(s->c, ColorWhite);
    canvas_draw_disc(s->c, at, y, 4);
    canvas_set_color(s->c, ColorBlack);
    canvas_draw_disc(s->c, at, y, 3);
    canvas_set_color(s->c, ColorWhite);
    static const int8_t spoke[4][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}};
    const int8_t* k = spoke[(s->right ? turn : 3 - turn % 4) % 4];
    canvas_draw_line(s->c, at - k[0], y - k[1], at + k[0], y + k[1]);
    canvas_set_color(s->c, ColorBlack);
}

static void car(Canvas* c, uint32_t ms) {
    Spot s = {.c = c};
    s.x = bounce(ms, 18, 128 - 38, 11, &s.right);
    s.y = bounce(ms, 11, 64 - 16, 7, NULL);
    // roof, getting wider on the way down, with a steep back and a slanted windscreen
    for(int i = 0; i < 6; i++) part(&s, 5 - i / 3, i, 19 + i / 3 + i, 1);
    part(&s, 0, 0, 5, 1); // a wing, it's a fast one
    part(&s, 1, 6, 34, 7);
    part(&s, 0, 8, 38, 5);
    canvas_set_color(c, ColorWhite);
    for(int i = 0; i < 4; i++) {
        part(&s, 7, 2 + i, 6, 1);
        part(&s, 15, 2 + i, 7 + i, 1);
    }
    part(&s, 34, 8, 3, 1); // lights
    part(&s, 0, 9, 1, 1);
    part(&s, 14, 7, 1, 3); // the door
    canvas_set_color(c, ColorBlack);
    wheel(&s, 8, ms / 90);
    wheel(&s, 28, ms / 90);
}

// ---------- the badge ----------

static void badge(Canvas* c, uint32_t ms) {
    int x = 16 + bounce(ms, 18, 128 - 33, 20, NULL), y = 16 + bounce(ms, 11, 64 - 33, 9, NULL);
    canvas_draw_disc(c, x, y, 16);
    canvas_set_color(c, ColorWhite);
    canvas_draw_circle(c, x, y, 14);
    // A rev counter that blips now and then
    // from the lower left over the top to the lower right, clear of the letters
    float a = 0.3f + 1.0f * pc_sine(ms / 900.0f) + 0.4f * pc_sine(ms / 230.0f);
    canvas_draw_line(c, x, y - 1, x + (int)(11 * pc_sine(a)), y - 1 - (int)(11 * pc_sine(a + 1.5708f)));
    canvas_draw_disc(c, x, y - 1, 1);
    for(int i = -2; i < 3; i++) canvas_draw_dot(c, x + (int)(12 * pc_sine(i * 0.7f)), y - 1 - (int)(12 * pc_sine(i * 0.7f + 1.5708f)));
    canvas_set_font(c, FontSecondary);
    canvas_draw_str_aligned(c, x + 1, y + 12, AlignCenter, AlignBottom, "PC");
    canvas_set_color(c, ColorBlack);
}

// ---------- the clock ----------

static void clock(Canvas* c, const Pc* p, uint32_t ms) {
    char s[8];
    int hour = p->now / 3600 % 24, min = p->now / 60 % 60;
    int show = p->h12 ? (hour % 12 ? hour % 12 : 12) : hour;
    snprintf(s, sizeof(s), p->h12 ? "%d:%02d" : "%02d:%02d", show, min);
    canvas_set_font(c, FontBigNumbers);
    int w = canvas_string_width(c, s), all = w + (p->h12 ? 14 : 0);
    int x = bounce(ms, 12, 126 - all, 5, NULL), y = bounce(ms, 8, 64 - 19, 3, NULL);
    canvas_draw_str(c, x + 1, y + 16, s);
    canvas_set_font(c, FontSecondary);
    if(p->h12) canvas_draw_str(c, x + w + 3, y + 16, hour < 12 ? "am" : "pm");
}

// ---------- flying through the stars ----------

static void stars(Canvas* c, uint32_t ms) {
    for(uint32_t i = 0; i < 44; i++) {
        uint32_t n = i * 2654435761u;
        // Each one has its own way out from the middle, and starts again once it's gone
        float a = (n >> 8) % 6283 / 1000.0f, si = pc_sine(a), co = pc_sine(a + 1.5708f);
        uint32_t lap = 3000 + n % 2500;
        float at = (float)((ms + (n >> 5) % lap) % lap) / lap;
        float far = 4 + 72 * at * at, tail = far - 7 * at * at;
        int x = 64 + (int)(far * co), y = 32 + (int)(far * si);
        if(x < 0 || x > 127 || y < 0 || y > 63) continue;
        int tx = 64 + (int)(tail * co), ty = 32 + (int)(tail * si);
        if(at > 0.45f)
            canvas_draw_line(c, tx, ty, x, y);
        else
            canvas_draw_dot(c, x, y);
        if(at > 0.75f) canvas_draw_box(c, x, y, 2, 2);
    }
}

// ---------- a road at night ----------

#define SKY 26

// Where the middle of the road is. It bends more the farther away it is.
static int bend(float near, uint32_t ms) {
    float far = 1 - near;
    return 64 + (int)(26 * far * far * pc_sine(ms / 4000.0f));
}

static void road(Canvas* c, uint32_t ms) {
    canvas_draw_line(c, 0, SKY, 127, SKY);
    canvas_draw_disc(c, 104, 10, 6);
    canvas_set_color(c, ColorWhite);
    canvas_draw_disc(c, 101, 8, 5);
    canvas_set_color(c, ColorBlack);
    for(uint32_t i = 0; i < 14; i++) {
        if((ms / 400 + i) % 9) canvas_draw_dot(c, (i * 37 + 11) % 92, (i * i * 7 + i * 5) % 19);
    }
    // hills
    for(int i = 0; i < 3; i++) {
        int x = 10 + i * 38, h = 5 + i % 2 * 3;
        canvas_draw_line(c, x, SKY, x + 14, SKY - h);
        canvas_draw_line(c, x + 14, SKY - h, x + 30, SKY);
    }
    int last_left = 0, last_right = 0;
    for(int y = SKY; y < 64; y++) {
        float near = (float)(y - SKY) / (63 - SKY);
        int mid = bend(near, ms), half = 2 + (int)(56 * near);
        int left = mid - half, right = mid + half;
        if(left < 0) left = 0;
        if(right > 127) right = 127;
        if(y > SKY) {
            canvas_draw_line(c, last_left, y - 1, left, y);
            canvas_draw_line(c, last_right, y - 1, right, y);
        }
        last_left = left;
        last_right = right;
        // the stripes: evenly spaced on the road, so closer together far away
        float along = 1.6f / (near + 0.06f) + ms / 260.0f;
        if((int)along % 2) {
            int wide = (int)(near * 4);
            canvas_draw_line(c, mid - wide / 2, y, mid - wide / 2 + wide, y);
        }
    }
    // posts going by
    for(uint32_t i = 0; i < 4; i++) {
        float at = (float)((ms + i * 550) % 2200) / 2200, near = at * at;
        int y = SKY + (int)((63 - SKY) * near), high = 1 + (int)(16 * near), off = 5 + (int)(66 * near);
        for(int side = -1; side < 2; side += 2) {
            int x = bend(near, ms) + side * off;
            if(x < 0 || x > 126) continue;
            canvas_draw_box(c, x, y - high, near > 0.4f ? 2 : 1, high);
        }
    }
}

void saver_draw(Canvas* c, const Pc* p) {
    uint32_t ms = p->drive.clock - p->saver_from;
    switch(p->set[SetSaver]) {
    case 2:
        badge(c, ms);
        break;
    case 3:
        clock(c, p, ms);
        break;
    case 4:
        stars(c, ms);
        break;
    case 5:
        road(c, ms);
        break;
    default:
        car(c, ms);
    }
}
