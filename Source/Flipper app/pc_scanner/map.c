// The mini map for BeamNG. The mod sends the roads near the car once, and after that only where the
// car is. Turning and moving everything happens here, so it stays smooth over Bluetooth.
#include "pc.h"
#include <string.h>

// Two letters make a number from 0 to 4095
static int pair(const char* s) {
    return (s[0] - 48) * 64 + s[1] - 48;
}

// "Y,id,part,parts,x,y,roads" with x and y in meters and 9 letters for each road
void road_line(Pc* p, const char* s) {
    Map* m = &p->drive.map;
    int32_t v[5];
    for(int i = 0; i < 5; i++) {
        if(!pc_read_int(&s, &v[i]) || *s != ',') return;
        s++;
    }
    size_t len = strlen(s);
    int id = v[0], part = v[1], parts = v[2], n = len / 9;
    if(id < 1 || id > 99 || parts < 1 || parts > MAP_ROADS / MAP_PART || part < 1 || part > parts) return;
    if(len % 9 || n > MAP_PART || (part < parts && n != MAP_PART)) return;
    if(v[3] > 999999 || v[3] < -999999 || v[4] > 999999 || v[4] < -999999) return;
    for(size_t i = 0; i < len; i++)
        if(s[i] < 48 || s[i] > 111) return;
    const Roads* now = &m->roads[m->now];
    Roads* next = &m->roads[!m->now];
    int32_t x = v[3] * 4, y = v[4] * 4;
    if(now->id == id && now->x == x && now->y == y) return; // have it already
    if(next->id != id || next->x != x || next->y != y || next->parts != parts) {
        next->id = id;
        next->x = x;
        next->y = y;
        next->parts = parts;
        next->got = 0;
    }
    for(int i = 0; i < n; i++, s += 9) {
        int at = (part - 1) * MAP_PART + i;
        for(int k = 0; k < 4; k++) next->road[at][k] = pair(s + k * 2) - 2048;
        next->width[at] = s[8] - 48;
    }
    if(part == parts) next->count = (parts - 1) * MAP_PART + n;
    next->got |= 1 << (part - 1);
    if(next->got == (1 << parts) - 1) {
        m->now = !m->now;
        m->roads[!m->now].id = 0;
        m->roads[!m->now].got = 0;
    }
}

// "O,x,y,way"
void place_line(Pc* p, const char* s) {
    Map* m = &p->drive.map;
    int32_t v[3];
    for(int i = 0; i < 3; i++) {
        if(!pc_read_int(&s, &v[i]) || *s != (i == 2 ? 0 : ',')) return;
        s++;
    }
    m->x = v[0];
    m->y = v[1];
    m->way = v[2] % 3600;
    m->when = p->drive.clock;
    m->placed = true;
    // Zooms out when going faster: 1.6 meters in a dot when parked, 4.5 at 200 mph
    float want = 1.6f + (p->drive.v[DSpeed] > 9000 ? 9000 : p->drive.v[DSpeed]) * 2.9f / 9000;
    if(m->zoom < 1) m->zoom = want;
    m->zoom += (want - m->zoom) * 0.08f;
}

// Cuts off whatever is outside of the screen. Returns false if nothing is left.
static bool cut(float* x1, float* y1, float* x2, float* y2) {
    float from = 0, to = 1, dx = *x2 - *x1, dy = *y2 - *y1;
    const float start[2] = {*x1, *y1}, step[2] = {dx, dy}, end[2] = {127, 63};
    for(int i = 0; i < 2; i++) {
        if(step[i] > -0.001f && step[i] < 0.001f) {
            if(start[i] < 0 || start[i] > end[i]) return false;
            continue;
        }
        float a = -start[i] / step[i], b = (end[i] - start[i]) / step[i];
        if(a > b) {
            float t = a;
            a = b;
            b = t;
        }
        if(a > from) from = a;
        if(b < to) to = b;
    }
    if(from > to) return false;
    *x2 = *x1 + dx * to;
    *y2 = *y1 + dy * to;
    *x1 += dx * from;
    *y1 += dy * from;
    return true;
}

static void text(Canvas* c, int y, const char* s) {
    canvas_draw_str_aligned(c, 64, y, AlignCenter, AlignBottom, s);
}

void map_draw(Canvas* c, const Pc* p) {
    const Map* m = &p->drive.map;
    const Roads* r = &m->roads[m->now];
    if(!m->placed || !r->id) {
        canvas_set_font(c, FontPrimary);
        text(c, 32, "Loading the map...");
        canvas_set_font(c, FontSecondary);
        text(c, 45, "Needs the BeamNG mod");
        return;
    }
    // A crash shakes all of it
    const int ox = drive_heave(p, false), oy = drive_heave(p, true);
    const int cx = 64 + ox, cy = 44 + oy; // the car: a bit low, to see more of what's ahead
    float a = m->way * 6.2832f / 3600, si = pc_sine(a), co = pc_sine(a + 1.5708f);
    // The game's messages have some time in between, so the car is moved along until the next one
    uint32_t age = p->drive.clock - m->when;
    if(p->drive.state != DriveOn) age = 0;
    if(age > 250) age = 250;
    float gone = p->drive.v[DSpeed] / 25.0f * age / 1000;
    if(p->drive.v[DGear] == 0) gone = -gone;
    float px = m->x - r->x + gone * si, py = m->y - r->y + gone * co;
    float size = 1 / (m->zoom * 4);
    for(int i = 0; i < r->count; i++) {
        float e[4];
        for(int k = 0; k < 4; k += 2) {
            float dx = r->road[i][k] - px, dy = r->road[i][k + 1] - py;
            e[k] = cx + (dx * co - dy * si) * size;
            e[k + 1] = cy - (dx * si + dy * co) * size;
        }
        float dx = e[2] - e[0], dy = e[3] - e[1];
        if(!cut(&e[0], &e[1], &e[2], &e[3])) continue;
        int x1 = e[0] + 0.5f, y1 = e[1] + 0.5f, x2 = e[2] + 0.5f, y2 = e[3] + 0.5f;
        canvas_draw_line(c, x1, y1, x2, y2);
        // Wider roads get wider lines
        float wide = r->width[i] / m->zoom;
        int more = wide >= 4.5f ? 2 : wide >= 2.5f ? 1 : 0;
        bool tall = dx * dx < dy * dy;
        for(int k = 1; k <= more; k++) {
            int by = k == 1 ? 1 : -1;
            int ox = tall ? by : 0, oy = tall ? 0 : by;
            if(x1 + ox < 0 || x2 + ox < 0 || y1 + oy < 0 || y2 + oy < 0) continue;
            canvas_draw_line(c, x1 + ox, y1 + oy, x2 + ox, y2 + oy);
        }
    }
    if(!r->count) {
        canvas_set_font(c, FontSecondary);
        text(c, 24, "No roads around here");
    }
    // the car, with a light edge around it
    canvas_set_color(c, ColorWhite);
    canvas_draw_disc(c, cx, cy + 1, 6);
    canvas_set_color(c, ColorBlack);
    for(int i = 0; i < 9; i++) {
        int half = i / 2;
        canvas_draw_line(c, cx - half, cy - 4 + i, cx + half, cy - 4 + i);
    }
    canvas_set_color(c, ColorWhite);
    canvas_draw_line(c, cx - 1, cy + 4, cx + 1, cy + 4);
    canvas_draw_dot(c, cx, cy + 3);
    // which way is north
    canvas_draw_disc(c, 9 + ox, 9 + oy, 9);
    canvas_set_color(c, ColorBlack);
    canvas_draw_circle(c, 9 + ox, 9 + oy, 8);
    canvas_set_font(c, FontSecondary);
    int nx = 9 + ox - (int)(5 * si + (si < 0 ? -0.5f : 0.5f)), ny = 9 + oy - (int)(5 * co + (co < 0 ? -0.5f : 0.5f));
    canvas_draw_line(c, 9 + ox, 9 + oy, nx, ny);
    canvas_draw_disc(c, nx, ny, 1);
}
