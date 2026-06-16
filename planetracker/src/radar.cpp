#include "radar.h"
#include "geo.h"
#include "pin_config.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

const float RADAR_RANGES[4] = {2.0f, 5.0f, 10.0f, 20.0f};

// palette
#define COL_BG        0x000000
#define COL_RING      0x20202e
#define COL_RING_IN   0x15151f
#define COL_YOU       0x00E5FF
#define COL_OTHER     0x6f93b8
#define COL_CLOSEST   0xFF6B35
#define COL_TAG       0xd98a5a
#define COL_LABEL     0x8fa6bf
#define COL_CARD_TXT  0xbcbccc
#define COL_DIM       0x445566
#define COL_TARGET    0x33AEFF

static lv_obj_t *scr;
static lv_obj_t *radar_obj;
static lv_obj_t *lbl_status;     // top-left LIVE / API error
static lv_obj_t *lbl_count;      // top-right count
static lv_obj_t *card;           // hero panel
static lv_obj_t *card_call, *card_dist, *card_typereg, *card_stats;

static int   heading = 0;
static int   zoom_i = 0;
static AircraftSet data;         // last set (copied)
static bool  data_ok = false;
static int   block_phase = 0;    // STARS data-block 2nd line: 0=alt/spd, 1=type
static char  selected_cs[16] = "";   // key of the tracked target ("" = none)
static bool  show_trails = true;     // draw position-history trails

// data-block hit boxes for tap-to-track (rebuilt each draw)
struct HitBox { lv_area_t rect; char cs[16]; };
static HitBox g_hits[MAX_AIRCRAFT];
static int    g_nhits = 0;

static lv_coord_t CX, CY, RR;    // centre + radar radius in px

static const float D2R = 0.017453292f;

// ---- low-level draw helpers ----
static void draw_dot(lv_draw_ctx_t *ctx, lv_coord_t x, lv_coord_t y, lv_coord_t r, uint32_t color) {
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color); d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { (lv_coord_t)(x - r), (lv_coord_t)(y - r), (lv_coord_t)(x + r), (lv_coord_t)(y + r) };
    lv_draw_rect(ctx, &d, &a);
}
static void draw_dot_opa(lv_draw_ctx_t *ctx, lv_coord_t x, lv_coord_t y, lv_coord_t r, uint32_t color, lv_opa_t opa) {
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color); d.radius = LV_RADIUS_CIRCLE; d.bg_opa = opa;
    lv_area_t a = { (lv_coord_t)(x - r), (lv_coord_t)(y - r), (lv_coord_t)(x + r), (lv_coord_t)(y + r) };
    lv_draw_rect(ctx, &d, &a);
}
static void draw_ring(lv_draw_ctx_t *ctx, lv_coord_t r, uint32_t color, lv_coord_t w) {
    lv_draw_arc_dsc_t d; lv_draw_arc_dsc_init(&d);
    d.color = lv_color_hex(color); d.width = w;
    lv_point_t c = { CX, CY };
    lv_draw_arc(ctx, &d, &c, r, 0, 360);
}

// stable key for selection: callsign, else registration
static const char *acft_key(const Aircraft &a) {
    return a.callsign[0] ? a.callsign : (a.reg[0] ? a.reg : "");
}

// ---- position history trails (one point per fetch, drawn as fading dots) ----
#define TRAIL_N 5
struct Trail { char key[16]; float brg[TRAIL_N], dst[TRAIL_N]; int count, head, seq; };
static Trail g_trails[48];
static int   g_trail_seq = 0;

static Trail *trail_for(const char *key) {
    if (!key[0]) return NULL;
    for (int i = 0; i < 48; i++)
        if (g_trails[i].seq == g_trail_seq && g_trails[i].count && strcmp(g_trails[i].key, key) == 0)
            return &g_trails[i];
    return NULL;
}

static void trails_record(const AircraftSet *set) {
    g_trail_seq++;
    for (int i = 0; i < set->count; i++) {
        const char *key = acft_key(set->list[i]);
        if (!key[0]) continue;
        Trail *t = NULL;
        for (int j = 0; j < 48; j++)
            if (g_trails[j].count && strcmp(g_trails[j].key, key) == 0) { t = &g_trails[j]; break; }
        if (!t)
            for (int j = 0; j < 48; j++)
                if (g_trails[j].count == 0 || g_trails[j].seq < g_trail_seq - 3) {
                    t = &g_trails[j]; t->count = 0; t->head = 0;
                    strncpy(t->key, key, sizeof(t->key) - 1); t->key[sizeof(t->key) - 1] = '\0';
                    break;
                }
        if (!t) continue;
        t->brg[t->head] = set->list[i].bearing;
        t->dst[t->head] = set->list[i].dist_km;
        t->head = (t->head + 1) % TRAIL_N;
        if (t->count < TRAIL_N) t->count++;
        t->seq = g_trail_seq;
    }
}

// ---- blips ----
struct Blip { lv_coord_t x, y; int idx; };

static bool rects_overlap(const lv_area_t *a, const lv_area_t *b) {
    return !(a->x2 < b->x1 || a->x1 > b->x2 || a->y2 < b->y1 || a->y1 > b->y2);
}

// 8 leader directions (E, NE, N, NW, W, SW, S, SE); screen y grows downward.
static const float DIRX[8] = { 1.f,  0.707f,  0.f, -0.707f, -1.f, -0.707f,  0.f,  0.707f };
static const float DIRY[8] = { 0.f, -0.707f, -1.f, -0.707f,  0.f,  0.707f,  1.f,  0.707f };

static void radar_draw_blips(lv_draw_ctx_t *ctx) {
    if (!data_ok) return;
    float range = RADAR_RANGES[zoom_i];

    // ---- Pass 1: cyan position symbol + fading trail; record screen pos ----
    static Blip blip[MAX_AIRCRAFT];
    int nb = 0;
    for (int i = 0; i < data.count; i++) {
        const Aircraft &a = data.list[i];
        ScreenPoint p = radar_project(a.bearing, km_to_nm(a.dist_km), range, heading, CX, CY, RR);
        if (!p.in_range) continue;
        bool sel = (selected_cs[0] && strcmp(acft_key(a), selected_cs) == 0);

        // fading position-history trail, drawn under the live symbol
        Trail *th = show_trails ? trail_for(acft_key(a)) : NULL;
        if (th) {
            for (int h = 0; h < th->count; h++) {
                int idx = (th->head - th->count + h + TRAIL_N) % TRAIL_N;
                ScreenPoint hp = radar_project(th->brg[idx], km_to_nm(th->dst[idx]), range, heading, CX, CY, RR);
                if (!hp.in_range) continue;
                lv_opa_t opa = (lv_opa_t)(40 + (110 * h) / (th->count > 1 ? th->count - 1 : 1));
                draw_dot_opa(ctx, (lv_coord_t)hp.x, (lv_coord_t)hp.y, 3, COL_TARGET, opa);
            }
        }

        draw_dot(ctx, (lv_coord_t)p.x, (lv_coord_t)p.y, 6, COL_TARGET);
        if (sel) {
            lv_draw_arc_dsc_t r; lv_draw_arc_dsc_init(&r);
            r.color = lv_color_hex(COL_CLOSEST); r.width = 2;
            lv_point_t c = { (lv_coord_t)p.x, (lv_coord_t)p.y };
            lv_draw_arc(ctx, &r, &c, 13, 0, 360);
        }
        blip[nb].x = (lv_coord_t)p.x; blip[nb].y = (lv_coord_t)p.y; blip[nb].idx = i;
        nb++;
    }

    // nearest-first so closer targets claim placement priority
    for (int i = 1; i < nb; i++) {
        Blip key = blip[i]; int j = i - 1;
        while (j >= 0 && data.list[blip[j].idx].dist_km > data.list[key.idx].dist_km) { blip[j+1] = blip[j]; j--; }
        blip[j+1] = key;
    }

    // ---- Pass 2: data blocks; long leader, default down-right (~SE) ----
    lv_draw_label_dsc_t tag; lv_draw_label_dsc_init(&tag);
    const lv_font_t *FNT = &lv_font_montserrat_18;
    tag.font = FNT;
    tag.align = LV_TEXT_ALIGN_LEFT;
    lv_draw_line_dsc_t ll; lv_draw_line_dsc_init(&ll); ll.width = 1;
    const lv_coord_t LEAD = 34, LH = 20;
    const float PREFX = 0.707f, PREFY = 0.707f;   // prefer leader down-and-right
    static lv_area_t placed[MAX_AIRCRAFT];
    int npl = 0;
    g_nhits = 0;

    for (int k = 0; k < nb; k++) {
        const Aircraft &a = data.list[blip[k].idx];
        bool sel = (selected_cs[0] && strcmp(acft_key(a), selected_cs) == 0);
        if (!(a.callsign[0] || a.type[0])) continue;

        const char *l1 = acft_key(a);
        char l2[20];
        if (block_phase == 0) {
            const char *tr = a.vert_rate > 100 ? LV_SYMBOL_UP : (a.vert_rate < -100 ? LV_SYMBOL_DOWN : "");
            if (a.alt_baro > 0) snprintf(l2, sizeof(l2), "%03d%s %.0f", a.alt_baro / 100, tr, a.gs);
            else                snprintf(l2, sizeof(l2), "GND %.0f", a.gs);
        } else {
            snprintf(l2, sizeof(l2), "%s", a.type[0] ? a.type : l1);
        }
        lv_point_t sz1, sz2;
        lv_txt_get_size(&sz1, l1, FNT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_txt_get_size(&sz2, l2, FNT, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_coord_t bw = (lv_coord_t)((sz1.x > sz2.x ? sz1.x : sz2.x) + 2), bh = 2 * LH;
        lv_coord_t px = blip[k].x, py = blip[k].y;

        int chosen = -1, inbFb = -1, ovrFb = 0;
        float bestS = -1e9f, inbS = -1e9f, ovrS = -1e9f;
        lv_area_t bestR = {0,0,0,0}, inbR = {0,0,0,0}, ovrR = {0,0,0,0};
        for (int d = 0; d < 8; d++) {
            lv_coord_t ex = (lv_coord_t)(px + DIRX[d] * LEAD), ey = (lv_coord_t)(py + DIRY[d] * LEAD);
            lv_coord_t bx = (lv_coord_t)(ex + DIRX[d] * (bw / 2) - bw / 2);
            lv_coord_t by = (lv_coord_t)(ey + DIRY[d] * (bh / 2) - bh / 2);
            lv_area_t rect = { bx, by, (lv_coord_t)(bx + bw), (lv_coord_t)(by + bh) };
            float score = DIRX[d] * PREFX + DIRY[d] * PREFY;
            if (score > ovrS) { ovrS = score; ovrFb = d; ovrR = rect; }
            bool inb = true;
            lv_coord_t corn[4][2] = {{rect.x1,rect.y1},{rect.x2,rect.y1},{rect.x1,rect.y2},{rect.x2,rect.y2}};
            for (int c = 0; c < 4; c++) {
                float dx = corn[c][0] - CX, dy = corn[c][1] - CY;
                if (dx * dx + dy * dy > (float)(RR - 2) * (RR - 2)) { inb = false; break; }
            }
            if (!inb) continue;
            if (score > inbS) { inbS = score; inbFb = d; inbR = rect; }
            bool ov = false;
            for (int q = 0; q < npl; q++) if (rects_overlap(&rect, &placed[q])) { ov = true; break; }
            if (ov) continue;
            if (score > bestS) { bestS = score; chosen = d; bestR = rect; }
        }
        int dd; lv_area_t rect;
        if (chosen >= 0)      { dd = chosen; rect = bestR; }
        else if (inbFb >= 0)  { dd = inbFb;  rect = inbR; }
        else                  { dd = ovrFb;  rect = ovrR; }

        lv_coord_t ex = (lv_coord_t)(px + DIRX[dd] * LEAD), ey = (lv_coord_t)(py + DIRY[dd] * LEAD);
        ll.color = lv_color_hex(sel ? COL_CLOSEST : COL_DIM);
        lv_point_t e0 = { px, py }, e1 = { ex, ey };
        lv_draw_line(ctx, &ll, &e0, &e1);

        tag.color = lv_color_hex(sel ? COL_TAG : COL_LABEL);
        lv_area_t r1 = { rect.x1, rect.y1, (lv_coord_t)(rect.x1 + sz1.x + 2), (lv_coord_t)(rect.y1 + LH) };
        lv_draw_label(ctx, &tag, &r1, l1, NULL);
        lv_area_t r2 = { rect.x1, (lv_coord_t)(rect.y1 + LH), (lv_coord_t)(rect.x1 + sz2.x + 2), rect.y2 };
        lv_draw_label(ctx, &tag, &r2, l2, NULL);

        if (npl < MAX_AIRCRAFT) placed[npl++] = rect;
        if (g_nhits < MAX_AIRCRAFT) {
            g_hits[g_nhits].rect = { (lv_coord_t)(rect.x1 - 6), (lv_coord_t)(rect.y1 - 6),
                                     (lv_coord_t)(rect.x2 + 6), (lv_coord_t)(rect.y2 + 6) };
            strncpy(g_hits[g_nhits].cs, l1, sizeof(g_hits[g_nhits].cs) - 1);
            g_hits[g_nhits].cs[sizeof(g_hits[g_nhits].cs) - 1] = '\0';
            g_nhits++;
        }
    }
}

// ---- radar object main draw ----
static void radar_draw_cb(lv_event_t *e) {
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);

    draw_ring(ctx, RR, COL_RING, 1);
    draw_ring(ctx, RR / 2, COL_RING, 1);
    draw_ring(ctx, RR / 4, COL_RING_IN, 1);

    const char *cards[4] = {"N","E","S","W"};
    lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
    ld.font = &lv_font_montserrat_18; ld.color = lv_color_hex(COL_DIM);
    for (int i = 0; i < 4; i++) {
        float ang = (i * 90 - heading) * D2R;
        lv_coord_t x = CX + (lv_coord_t)((RR - 18) * sinf(ang));
        lv_coord_t y = CY - (lv_coord_t)((RR - 18) * cosf(ang));
        lv_area_t a = { (lv_coord_t)(x - 12), (lv_coord_t)(y - 12), (lv_coord_t)(x + 12), (lv_coord_t)(y + 12) };
        lv_draw_label(ctx, &ld, &a, cards[i], NULL);
    }

    radar_draw_blips(ctx);
}

// Populate the detail card from the currently-tracked target (or hide it).
static void card_refresh(void) {
    int idx = -1;
    if (selected_cs[0] && data_ok)
        for (int i = 0; i < data.count; i++)
            if (strcmp(acft_key(data.list[i]), selected_cs) == 0) { idx = i; break; }
    if (idx < 0) { if (card) lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN); return; }
    const Aircraft &a = data.list[idx];
    char buf[64];
    lv_label_set_text(card_call, a.callsign[0] ? a.callsign : (a.reg[0] ? a.reg : "Unknown"));
    snprintf(buf, sizeof(buf), "%.1f nm", km_to_nm(a.dist_km));
    lv_label_set_text(card_dist, buf);
    snprintf(buf, sizeof(buf), "%s%s%s", a.type, (a.type[0] && a.reg[0]) ? " / " : "", a.reg);
    lv_label_set_text(card_typereg, buf);
    const char *vs = a.vert_rate > 100 ? LV_SYMBOL_UP : (a.vert_rate < -100 ? LV_SYMBOL_DOWN : "-");
    if (a.alt_baro > 0) snprintf(buf, sizeof(buf), "%d ft  %.0f kt  %s", a.alt_baro, a.gs, vs);
    else                snprintf(buf, sizeof(buf), "ground  %.0f kt  %s", a.gs, vs);
    lv_label_set_text(card_stats, buf);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
}

// Tap a data block to track that target; tap the open card to stop tracking.
static void radar_click_cb(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t pt; lv_indev_get_point(indev, &pt);

    bool card_shown = card && !lv_obj_has_flag(card, LV_OBJ_FLAG_HIDDEN);
    if (card_shown && pt.y >= LCD_V_RES - 160) {   // tap on the card -> untrack
        selected_cs[0] = '\0';
        card_refresh();
        lv_obj_invalidate(radar_obj);
        return;
    }
    for (int i = 0; i < g_nhits; i++) {
        const lv_area_t &r = g_hits[i].rect;
        if (pt.x >= r.x1 && pt.x <= r.x2 && pt.y >= r.y1 && pt.y <= r.y2) {
            strncpy(selected_cs, g_hits[i].cs, sizeof(selected_cs) - 1);
            selected_cs[sizeof(selected_cs) - 1] = '\0';
            card_refresh();
            lv_obj_invalidate(radar_obj);
            return;
        }
    }
}

static void block_tick(lv_timer_t *t) {   // rotate the data-block 2nd line
    block_phase ^= 1;
    if (radar_obj) lv_obj_invalidate(radar_obj);
}

static void radar_build_card(void) {
    card = lv_obj_create(radar_obj);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, LCD_H_RES, 160);
    lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);   // taps fall through to radar
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0a0a16), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_90, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_CLOSEST), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_side(card, LV_BORDER_SIDE_TOP, 0);

    // Centred lines: on a round display the card's left/right edges fall outside
    // the circle, so everything is centre-aligned within the safe chord.
    card_call = lv_label_create(card);
    lv_obj_set_style_text_color(card_call, lv_color_hex(COL_YOU), 0);
    lv_obj_set_style_text_font(card_call, &lv_font_montserrat_28, 0);
    lv_obj_align(card_call, LV_ALIGN_TOP_MID, 0, 14);

    card_dist = lv_label_create(card);
    lv_obj_set_style_text_color(card_dist, lv_color_hex(COL_CLOSEST), 0);
    lv_obj_set_style_text_font(card_dist, &lv_font_montserrat_20, 0);
    lv_obj_align(card_dist, LV_ALIGN_TOP_MID, 0, 50);

    card_typereg = lv_label_create(card);
    lv_obj_set_style_text_color(card_typereg, lv_color_hex(0x888899), 0);
    lv_obj_set_style_text_font(card_typereg, &lv_font_montserrat_16, 0);
    lv_obj_align(card_typereg, LV_ALIGN_TOP_MID, 0, 82);

    card_stats = lv_label_create(card);
    lv_obj_set_style_text_color(card_stats, lv_color_hex(COL_CARD_TXT), 0);
    lv_obj_set_style_text_font(card_stats, &lv_font_montserrat_16, 0);
    lv_obj_align(card_stats, LV_ALIGN_TOP_MID, 0, 108);

    lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);   // shown when a closest exists
}

void radar_create(int heading_deg) {
    heading = heading_deg;
    CX = LCD_H_RES / 2; CY = LCD_V_RES / 2; RR = LCD_H_RES / 2 - 6;

    scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);

    radar_obj = lv_obj_create(scr);
    lv_obj_remove_style_all(radar_obj);
    lv_obj_set_size(radar_obj, LCD_H_RES, LCD_V_RES);
    lv_obj_center(radar_obj);
    lv_obj_clear_flag(radar_obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(radar_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(radar_obj, radar_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(radar_obj, radar_click_cb, LV_EVENT_CLICKED, NULL);

    lbl_status = lv_label_create(radar_obj);
    lv_label_set_text(lbl_status, LV_SYMBOL_WIFI " LIVE");
    lv_obj_set_style_text_color(lbl_status, lv_color_hex(0x51CF66), 0);
    lv_obj_set_style_text_font(lbl_status, &lv_font_montserrat_18, 0);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_MID, -70, 26);

    lbl_count = lv_label_create(radar_obj);
    lv_label_set_text(lbl_count, "0 " LV_SYMBOL_GPS);
    lv_obj_set_style_text_color(lbl_count, lv_color_hex(0x888899), 0);
    lv_obj_set_style_text_font(lbl_count, &lv_font_montserrat_18, 0);
    lv_obj_align(lbl_count, LV_ALIGN_TOP_MID, 70, 26);

    radar_build_card();
    lv_timer_create(block_tick, 3000, NULL);   // STARS-style field rotation
}

// ---- display test pattern (color bars + perimeter ring), auto-reverts in 5s ----
static lv_obj_t *test_scr = NULL;
static lv_obj_t *test_prev = NULL;
static void test_revert_cb(lv_timer_t *t) {
    if (!test_scr) return;
    if (test_prev) lv_scr_load(test_prev);
    lv_obj_del(test_scr);
    test_scr = NULL;
}
void radar_display_test(void) {   // caller holds the LVGL lock
    if (test_scr) return;
    test_prev = lv_scr_act();
    test_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(test_scr);
    lv_obj_set_style_bg_color(test_scr, lv_color_black(), 0);

    static const uint32_t bars[8] = {0xFF0000,0x00FF00,0x0000FF,0xFFFFFF,0xFFFF00,0x00FFFF,0xFF00FF,0x808080};
    lv_coord_t bw = LCD_H_RES / 8;
    for (int i = 0; i < 8; i++) {
        lv_obj_t *b = lv_obj_create(test_scr);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, (lv_coord_t)(bw + 1), LCD_V_RES);
        lv_obj_set_pos(b, (lv_coord_t)(i * bw), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(bars[i]), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    }
    lv_obj_t *ring = lv_obj_create(test_scr);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, LCD_H_RES - 2, LCD_V_RES - 2);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(ring, lv_color_white(), 0);
    lv_obj_set_style_border_width(ring, 2, 0);

    lv_obj_t *lbl = lv_label_create(test_scr);
    lv_label_set_text(lbl, "DISPLAY TEST");
    lv_obj_set_style_text_color(lbl, lv_color_black(), 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_bg_color(lbl, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(lbl, 6, 0);
    lv_obj_center(lbl);

    lv_scr_load(test_scr);
    lv_timer_t *t = lv_timer_create(test_revert_cb, 5000, NULL);
    lv_timer_set_repeat_count(t, 1);
}

lv_obj_t *radar_screen(void) { return scr; }
void radar_set_heading(int h) { heading = h; if (radar_obj) lv_obj_invalidate(radar_obj); }
void radar_set_trails(bool on) { show_trails = on; if (radar_obj) lv_obj_invalidate(radar_obj); }
float radar_range_nm(void) { return RADAR_RANGES[zoom_i]; }

void radar_zoom_step(int delta) {
    int n = zoom_i + delta;
    if (n < 0) n = 0;
    if (n > 3) n = 3;
    if (n != zoom_i) { zoom_i = n; lv_obj_invalidate(radar_obj); }
}

void radar_set_range(int nm) {   // snap the scope to a named range (2/5/10/20)
    for (int i = 0; i < 4; i++)
        if ((int)RADAR_RANGES[i] == nm) { zoom_i = i; if (radar_obj) lv_obj_invalidate(radar_obj); return; }
}

void radar_update(const AircraftSet *set, bool ok) {
    data = *set; data_ok = ok;
    if (ok) trails_record(set);

    char buf[64];
    snprintf(buf, sizeof(buf), "%d " LV_SYMBOL_GPS, ok ? set->total : 0);
    lv_label_set_text(lbl_count, buf);
    if (ok) {
        lv_label_set_text(lbl_status, LV_SYMBOL_WIFI " LIVE");
        lv_obj_set_style_text_color(lbl_status, lv_color_hex(0x51CF66), 0);
    } else {
        lv_label_set_text(lbl_status, LV_SYMBOL_WARNING " API");
        lv_obj_set_style_text_color(lbl_status, lv_color_hex(0xFF6B6B), 0);
    }

    card_refresh();
    lv_obj_invalidate(radar_obj);
}
