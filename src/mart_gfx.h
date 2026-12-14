// mart_gfx.h - tiny software renderer. Draws into a premultiplied ARGB buffer
// (exactly what UpdateLayeredWindow wants) and tracks which rectangle changed.
#pragma once
#include <cstdint>
#include <cstring>
#include "mart_sim.h"

namespace mart {

// Sprite sheet blob made by tools/make_frames.py: 20 byte header, then
// frames * w*h*4 bytes of premultiplied BGRA.
struct Sprite {
    const uint8_t* px = nullptr;
    int w = 0, h = 0, frames = 0, ms = 40;
    const uint8_t* frame(int i) const { return px + (size_t)i * w * h * 4; }
};

inline bool parseSprite(const uint8_t* d, size_t n, Sprite& s) {
    if (n < 20) return false;
    auto rd = [&](size_t o) { uint32_t v; std::memcpy(&v, d + o, 4); return v; };
    if (rd(0) != 0x5452414Du) return false;
    s.w = (int)rd(4); s.h = (int)rd(8); s.frames = (int)rd(12); s.ms = (int)rd(16);
    if (s.w <= 0 || s.h <= 0 || s.frames <= 0) return false;
    if (n < 20 + (size_t)s.w * s.h * 4 * s.frames) return false;
    s.px = d + 20;
    return true;
}

struct IRect {
    int l = 0, t = 0, r = 0, b = 0;
    bool empty() const { return r <= l || b <= t; }
};
inline IRect unite(IRect a, IRect b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return {std::min(a.l, b.l), std::min(a.t, b.t), std::max(a.r, b.r), std::max(a.b, b.b)};
}

struct Col { float r, g, b; };

class Canvas {
public:
    uint32_t* px = nullptr;  // premultiplied 0xAARRGGBB
    int w = 0, h = 0;
    float ox = 0, oy = 0;    // screen coordinate of canvas pixel (0,0)
    IRect cur, last;
    std::vector<IRect> currentRects, previousRects, dirtyRects;

    void beginFrame() {
        dirtyRects = previousRects;
        for (const IRect& r : previousRects)
            for (int y = r.t; y < r.b; ++y)
                std::memset(px + (size_t)y * w + r.l, 0, (size_t)(r.r - r.l) * 4);
        currentRects.clear();
        cur = IRect{};
    }
    // returns the rectangle that changed (old + new), for UpdateLayeredWindow
    IRect endFrame() {
        IRect u = unite(last, cur);
        for (const IRect& r : currentRects) addRect(dirtyRects, r);
        previousRects = currentRects;
        last = cur;
        return u;
    }
    void forceFullRedraw() {
        last = IRect{0, 0, w, h};
        previousRects.assign(1, last);
    }

    // ---- primitives (all coordinates in SCREEN space) ----
    void disc(float cx, float cy, float rad, Col c, float alpha) {
        cx -= ox; cy -= oy;
        IRect bb = clip((int)std::floor(cx - rad - 1), (int)std::floor(cy - rad - 1),
                        (int)std::ceil(cx + rad + 1), (int)std::ceil(cy + rad + 1));
        if (bb.empty()) return;
        mark(bb);
        for (int y = bb.t; y < bb.b; ++y)
            for (int x = bb.l; x < bb.r; ++x) {
                float d = std::sqrt((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
                float cov = clampf(rad + 0.5f - d, 0.f, 1.f);
                if (cov > 0) put(x, y, c, alpha * cov);
            }
    }

    void glow(float cx, float cy, float rad, Col c, float alpha) {
        cx -= ox; cy -= oy;
        IRect bb = clip((int)std::floor(cx - rad), (int)std::floor(cy - rad),
                        (int)std::ceil(cx + rad), (int)std::ceil(cy + rad));
        if (bb.empty()) return;
        mark(bb);
        float r2 = rad * rad;
        for (int y = bb.t; y < bb.b; ++y)
            for (int x = bb.l; x < bb.r; ++x) {
                float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
                float f = 1.f - (dx * dx + dy * dy) / r2;
                if (f <= 0) continue;
                put(x, y, c, alpha * f * f);
            }
    }

    void ring(float cx, float cy, float rad, float thick, Col c, float alpha) {
        cx -= ox; cy -= oy;
        float R = rad + thick + 1;
        IRect bb = clip((int)std::floor(cx - R), (int)std::floor(cy - R), (int)std::ceil(cx + R), (int)std::ceil(cy + R));
        if (bb.empty()) return;
        mark(bb);
        for (int y = bb.t; y < bb.b; ++y)
            for (int x = bb.l; x < bb.r; ++x) {
                float d = std::sqrt((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
                float cov = clampf(thick * 0.5f + 0.5f - std::fabs(d - rad), 0.f, 1.f);
                if (cov > 0) put(x, y, c, alpha * cov);
            }
    }

    // anti-aliased capsule from a to b
    void streak(V2 a, V2 b, float halfW, Col c, float alpha) {
        a.x -= ox; a.y -= oy; b.x -= ox; b.y -= oy;
        float m = halfW + 1.5f;
        IRect bb = clip((int)std::floor(std::min(a.x, b.x) - m), (int)std::floor(std::min(a.y, b.y) - m),
                        (int)std::ceil(std::max(a.x, b.x) + m), (int)std::ceil(std::max(a.y, b.y) + m));
        if (bb.empty()) return;
        mark(bb);
        V2 ab = b - a;
        float ab2 = std::max(dot(ab, ab), 1e-6f);
        for (int y = bb.t; y < bb.b; ++y)
            for (int x = bb.l; x < bb.r; ++x) {
                V2 p(x + 0.5f - a.x, y + 0.5f - a.y);
                float t = clampf(dot(p, ab) / ab2, 0.f, 1.f);
                V2 q = p - ab * t;
                float cov = clampf(halfW + 0.5f - q.len(), 0.f, 1.f);
                if (cov > 0) put(x, y, c, alpha * cov);
            }
    }

    // Draw one sprite frame centred on (cx,cy) at a final size of dw x dh pixels,
    // rotated by rot radians. 2x2 supersampled so downscaling stays smooth.
    void sprite(const Sprite& s, int fi, float cx, float cy, float dw, float dh, float rot, float alpha, bool fast = false) {
        cx -= ox; cy -= oy;
        float cs = std::cos(rot), sn = std::sin(rot);
        float hw = dw * 0.5f, hh = dh * 0.5f;
        float ex = std::fabs(cs) * hw + std::fabs(sn) * hh;
        float ey = std::fabs(sn) * hw + std::fabs(cs) * hh;
        IRect bb = clip((int)std::floor(cx - ex) - 1, (int)std::floor(cy - ey) - 1,
                        (int)std::ceil(cx + ex) + 1, (int)std::ceil(cy + ey) + 1);
        if (bb.empty()) return;
        mark(bb);
        const uint8_t* src = s.frame(((fi % s.frames) + s.frames) % s.frames);
        float kx = s.w / dw, ky = s.h / dh;
        static const float off[4][2] = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}};
        // Supersampling helps when reducing a sprite. At larger sizes, one
        // bilinear sample per output pixel is already smooth and avoids doing
        // four full texture samples for every pixel of a giant Mart.
        const bool supersample = !fast && dw < s.w && dh < s.h;
        const int sampleCount = supersample ? 4 : 1;
        if (!supersample) {
            // In the fast path, inverse-transform one scanline start and step
            // through texture space linearly instead of repeating two matrix
            // multiplies for every output pixel.
            const float du = cs * kx, dv = -sn * ky;
            const float k = alpha;
            for (int y = bb.t; y < bb.b; ++y) {
                float dy = y + 0.5f - cy;
                float dx = bb.l + 0.5f - cx;
                float u = (cs * dx + sn * dy + hw) * kx;
                float v = (-sn * dx + cs * dy + hh) * ky;
                for (int x = bb.l; x < bb.r; ++x, u += du, v += dv) {
                    if (u < -1.f || v < -1.f || u > s.w + 1.f || v > s.h + 1.f) continue;
                    float acc[4] = {0, 0, 0, 0};
                    bilinear(src, s.w, s.h, u, v, acc);
                    if (acc[3] <= 0.f) continue;
                    uint32_t a = clamp8(acc[3] * k), r = clamp8(acc[2] * k);
                    uint32_t g = clamp8(acc[1] * k), b = clamp8(acc[0] * k);
                    px[(size_t)y * w + x] = over(px[(size_t)y * w + x], (a << 24) | (r << 16) | (g << 8) | b);
                }
            }
            return;
        }
        for (int y = bb.t; y < bb.b; ++y)
            for (int x = bb.l; x < bb.r; ++x) {
                float acc[4] = {0, 0, 0, 0};
                for (int si = 0; si < sampleCount; ++si) {
                    float oxs = supersample ? off[si][0] : 0.5f;
                    float oys = supersample ? off[si][1] : 0.5f;
                    float dx = x + oxs - cx, dy = y + oys - cy;
                    float lx = cs * dx + sn * dy;
                    float ly = -sn * dx + cs * dy;
                    float u = (lx + hw) * kx, v = (ly + hh) * ky;
                    if (u < -1.f || v < -1.f || u > s.w + 1.f || v > s.h + 1.f) continue;
                    bilinear(src, s.w, s.h, u, v, acc);
                }
                if (acc[3] <= 0.f) continue;
                float k = alpha / sampleCount;
                uint32_t a = clamp8(acc[3] * k), r = clamp8(acc[2] * k), g = clamp8(acc[1] * k), b = clamp8(acc[0] * k);
                px[(size_t)y * w + x] = over(px[(size_t)y * w + x], (a << 24) | (r << 16) | (g << 8) | b);
            }
    }

private:
    static uint32_t clamp8(float v) { return v <= 0 ? 0u : (v >= 255.f ? 255u : (uint32_t)(v + 0.5f)); }

    static uint32_t over(uint32_t d, uint32_t s) {
        uint32_t sa = s >> 24;
        if (sa == 255) return s;
        if (sa == 0) return d;
        uint32_t ia = 255 - sa;
        auto ch = [&](int sh) {
            uint32_t v = ((s >> sh) & 255) + ((((d >> sh) & 255) * ia + 127) / 255);
            return v > 255 ? 255u : v;
        };
        return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
    }

    // c = straight colour 0..255, a = 0..1 opacity
    void put(int x, int y, Col c, float a) {
        a = clampf(a, 0.f, 1.f);
        uint32_t A = clamp8(255.f * a);
        if (A == 0) return;
        uint32_t s = (A << 24) | (clamp8(c.r * a) << 16) | (clamp8(c.g * a) << 8) | clamp8(c.b * a);
        uint32_t& d = px[(size_t)y * w + x];
        d = over(d, s);
    }

    static void bilinear(const uint8_t* src, int W, int H, float u, float v, float out[4]) {
        u -= 0.5f; v -= 0.5f;
        int x0 = (int)std::floor(u), y0 = (int)std::floor(v);
        float fx = u - x0, fy = v - y0;
        float wt[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        int xs[4] = {x0, x0 + 1, x0, x0 + 1}, ys[4] = {y0, y0, y0 + 1, y0 + 1};
        for (int i = 0; i < 4; ++i) {
            if (xs[i] < 0 || ys[i] < 0 || xs[i] >= W || ys[i] >= H) continue;
            const uint8_t* p = src + ((size_t)ys[i] * W + xs[i]) * 4;
            out[0] += p[0] * wt[i]; out[1] += p[1] * wt[i]; out[2] += p[2] * wt[i]; out[3] += p[3] * wt[i];
        }
    }

    IRect clip(int l, int t, int r, int b) const {
        return {std::max(l, 0), std::max(t, 0), std::min(r, w), std::min(b, h)};
    }
    static void addRect(std::vector<IRect>& rects, IRect r) {
        if (r.empty()) return;
        // Join overlapping or adjacent damage so a Mart's glow and sprite
        // become one update while distant Marts keep independent rectangles.
        for (size_t i = 0; i < rects.size();) {
            const IRect& q = rects[i];
            if (r.l <= q.r + 2 && r.r + 2 >= q.l && r.t <= q.b + 2 && r.b + 2 >= q.t) {
                r = unite(r, q);
                rects[i] = rects.back();
                rects.pop_back();
                i = 0;
            } else ++i;
        }
        if (rects.size() >= 24) {
            for (const IRect& q : rects) r = unite(r, q);
            rects.clear();
        }
        rects.push_back(r);
    }
    void mark(IRect r) { cur = unite(cur, r); addRect(currentRects, r); }
};

// ---------------------------------------------------------------------------
// Draw everything: ground effects -> Mart -> sparks on top.
// ---------------------------------------------------------------------------
inline Col lerpCol(Col a, Col b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

inline Col sparkColour(float t) {  // t = remaining life 1..0
    const Col hot{255, 250, 210}, mid{255, 165, 45}, cool{215, 65, 20};
    if (t > 0.65f) return hot;
    if (t > 0.30f) return lerpCol(mid, hot, (t - 0.30f) / 0.35f);
    return lerpCol(cool, mid, t / 0.30f);
}

inline void renderScene(Canvas& cv, const Sim& sim, const Sprite& spr, const Sprite* mergeSpr = nullptr, const Sprite* slideSpr = nullptr) {
    const float S = sim.cfg.scale;

    // The slide art is a different shape from the idle art (wider, shorter) but was drawn on the
    // same 200x200 canvas at the same scale. Sim sizes Mart from the idle sprite's aspect, so size
    // the slide sprite relative to the idle one, otherwise it gets squeezed into the idle box.
    const float slideKx = (slideSpr && spr.w > 0) ? (float)slideSpr->w / (float)spr.w : 1.f;
    const float slideKy = (slideSpr && spr.h > 0) ? (float)slideSpr->h / (float)spr.h : 1.f;

    for (const Particle& p : sim.parts) {
        float t = p.life / p.maxLife;
        Col c{(float)p.r, (float)p.g, (float)p.b};
        switch (p.kind) {
            case PK::Flash:
                cv.glow(p.p.x, p.p.y, p.size * (1.25f - 0.45f * t), {255, 230, 170}, 0.95f * t);
                break;
            case PK::Ring:
                cv.ring(p.p.x, p.p.y, p.size * (1.f - t * t), std::max(1.f, 3.f * S * t), c, 0.85f * t);
                break;
            case PK::Mote:
                cv.disc(p.p.x, p.p.y, p.size * (0.4f + 0.6f * t), c, 0.65f * t);
                break;
            case PK::Goo:
                cv.disc(p.p.x, p.p.y, p.size * (0.6f + 0.4f * t), c, std::min(1.f, t * 3.f));
                break;
            default: break;
        }
    }

    // Mart (with the faint light he gives off in the game)
    const bool fastCrowd = !sim.extraMarts.empty();
    const bool crowded = sim.extraMarts.size() >= 3;
    auto drawMart = [&](const Mart& m) {
        float dh = sim.drawH(m), dw = sim.drawW(m);
        if (&m == &sim.mart || !crowded)
            cv.glow(m.pos.x, m.pos.y + 0.1f * dh,
                    std::min(dw * 0.85f, sim.drawW() * 0.85f), {90, 190, 255}, 0.10f);
        const Sprite* activeSprite = &spr;
        float kx = 1.f, ky = 1.f;
        int frame = spr.ms > 0 ? (int)(m.animT * 1000.f / spr.ms) : 0;
        if (mergeSpr && mergeSpr->frames > 0 && m.mergeT >= 0.f &&
            m.mergeT < mergeSpr->frames * mergeSpr->ms / 1000.f) {
            activeSprite = mergeSpr;
            frame = mergeSpr->ms > 0 ? (int)(m.mergeT * 1000.f / mergeSpr->ms) : 0;
        }
        if (sim.slideMode && slideSpr && slideSpr->frames > 0) {
            activeSprite = slideSpr;
            kx = slideKx; ky = slideKy;
            frame = slideSpr->ms > 0 ? (int)(m.animT * 1000.f / slideSpr->ms) : 0;
        }
        float sx = 1.f + m.sq * 0.5f, sy = 1.f - m.sq * 0.5f;
        cv.sprite(*activeSprite, frame, m.pos.x, m.pos.y, dw * kx * sx, dh * ky * sy, m.tilt, 1.f, fastCrowd);
    };
    if (sim.slideMode && slideSpr && slideSpr->frames > 0) {
        // Afterimages for every sliding Mart (shorter when it's a crowd, to keep the frame cheap).
        auto drawTrail = [&](const Mart& m) {
            size_t trailCount = m.size >= 2.3f ? 2 : (m.size >= 1.5f ? 4 : 9);
            if (crowded) trailCount = std::min<size_t>(trailCount, 3);
            size_t n = (size_t)m.trailN;
            size_t first = n > trailCount ? n - trailCount : 0;
            int trailFrame = (int)(m.animT * 1000.f / std::max(1, slideSpr->ms));
            float trailScale = m.size >= 2.3f ? 0.68f : 1.f;
            for (size_t i = first; i < n; ++i) {
                float alpha = 0.30f * (float)(i - first + 1) / (float)(n - first + 1);
                cv.sprite(*slideSpr, trailFrame, m.trail[i].x, m.trail[i].y,
                          sim.drawW(m) * slideKx * trailScale, sim.drawH(m) * slideKy * trailScale,
                          m.tilt, alpha, fastCrowd);
            }
        };
        drawTrail(sim.mart);
        for (const Mart& m : sim.extraMarts) drawTrail(m);
    }
    drawMart(sim.mart);
    for (const Mart& m : sim.extraMarts) drawMart(m);

    for (const Particle& p : sim.parts) {
        float t = p.life / p.maxLife;
        if (p.kind == PK::Spark) {
            Col c = sparkColour(t);
            float a = std::min(1.f, t * 2.2f);
            V2 tail = p.p - p.v * 0.028f;
            if ((p.p - tail).len() < 2.f * S) tail = p.p - p.v.norm() * 2.f * S;
            float hw = p.size * 0.5f * (0.5f + 0.5f * t);
            cv.glow(p.p.x, p.p.y, p.size * 3.4f, c, 0.30f * a);
            cv.streak(tail, p.p, std::max(0.6f, hw), c, a);
        } else if (p.kind == PK::Ember) {
            float flick = 0.75f + 0.25f * std::sin(p.life * 55.f + p.size * 9.f);
            Col c = sparkColour(t * 0.8f);
            cv.glow(p.p.x, p.p.y, p.size * 2.6f, c, 0.55f * t * flick);
            cv.disc(p.p.x, p.p.y, p.size * 0.55f, {255, 235, 190}, 0.9f * t * flick);
        }
    }
}

}  // namespace mart
