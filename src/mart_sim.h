// mart_sim.h - platform independent simulation for the Mart desktop pet.
// No Windows headers in here on purpose, so the physics can be unit-tested anywhere.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mart {

constexpr float kPi = 3.14159265358979f;

struct V2 {
    float x = 0, y = 0;
    V2() = default;
    V2(float x_, float y_) : x(x_), y(y_) {}
    V2 operator+(V2 o) const { return {x + o.x, y + o.y}; }
    V2 operator-(V2 o) const { return {x - o.x, y - o.y}; }
    V2 operator*(float s) const { return {x * s, y * s}; }
    V2& operator+=(V2 o) { x += o.x; y += o.y; return *this; }
    V2& operator*=(float s) { x *= s; y *= s; return *this; }
    float len() const { return std::sqrt(x * x + y * y); }
    V2 norm() const { float l = len(); return l > 1e-6f ? V2{x / l, y / l} : V2{}; }
};
inline float dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float wrapPi(float a) {
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

struct Rect {
    float l = 0, t = 0, r = 0, b = 0;
};

struct Rng {
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (next() >> 8) * (1.0f / 16777216.0f); }  // [0,1)
    float range(float a, float b) { return a + (b - a) * f(); }
};

// ---------------------------------------------------------------------------
// Tunables. Pixel values are for a 1080p-tall screen and get multiplied by
// `scale` (= screen height / 1080) so Mart behaves the same on 1440p / 4K.
// ---------------------------------------------------------------------------
struct Config {
    float scale = 1.f;

    // Mart himself
    float martHeight   = 125.f;  // drawn sprite height
    float martMaxSpeed = 150.f;  // px/s, he is slow on purpose
    float martAccel    = 80.f;   // px/s^2
    float martTurnRate = 1.7f;   // rad/s, "slow turning speed" from the wiki

    // Cursor bullet
    float launchSpeed    = 2200.f;  // px/s the cursor is fired at
    float launchJitter   = 0.10f;   // +- radians of random aim error
    float martRecoil     = 260.f;   // px/s Mart gets knocked back
    float hitCooldown    = 1.1f;    // seconds before Mart can hit again
    float releaseSpeed   = 90.f;    // below this the cursor is handed back
    float restitution    = 1.0f;    // 1 = perfectly elastic walls (no friction at all)

    // Wiggle-to-brake
    float brakePerWiggle = 0.62f;   // speed multiplier for every direction reversal
    float wiggleMinSpeed = 160.f;   // px/s of mouse motion that counts as a deliberate stroke

    // Slide mode ("nextbot"): Mart circles the cursor, winds up, then locks on and charges.
    // He steers his velocity directly: fast turning, strong acceleration and hard braking.
    float slideOrbitSpeed  = 520.f;   // px/s while circling
    float slideChargeSpeed = 800.f;   // px/s once locked on
    float slideOrbitRadius = 230.f;   // px, distance he tries to keep while circling
    float slideOrbitTurn   = 5.5f;    // rad/s steering while circling
    float slideChargeTurn  = 7.5f;    // rad/s steering while locked on / charging
    float slideAccel       = 1000.f;  // px/s^2
    float slideChargeAccel = 2800.f;  // px/s^2 during the lunge, so he reaches full speed in a short dash
    float slideBrake       = 2200.f;  // px/s^2 (wind-up stop, slowing down)
    float slideLockTime    = 0.40f;   // s of wind-up before the charge
    float slideOrbitMinT   = 0.9f;    // s, minimum time spent circling before a lock-on
    float slideChargeMaxT  = 1.6f;    // s, give up a charge that misses and circle again
    float slideSweepMin    = 1.5f;    // half-turns around the cursor needed before locking on...
    float slideSweepMax    = 3.0f;    // ...picked at random in this range each time

    float S(float v) const { return v * scale; }
};

// ---------------------------------------------------------------------------
// Wiggle detector. The human's own motion is the difference between where we
// last pinned the cursor and where Windows says it is now. A "wiggle" is a
// fast stroke followed by a fast stroke in roughly the opposite direction.
// ---------------------------------------------------------------------------
struct Wiggle {
    V2 smooth;
    V2 strokeDir;
    bool hasDir = false;
    float sinceMove = 10.f, sinceEvent = 10.f;

    void reset() { *this = Wiggle{}; }

    // returns the number of direction reversals detected this frame
    int update(V2 delta, float dt, float scale, float minSpeed) {
        if (dt < 1e-5f) return 0;
        V2 inst = delta * (1.0f / dt);
        float a = 1.0f - std::exp(-dt / 0.035f);
        smooth = smooth + (inst - smooth) * a;
        sinceMove += dt;
        sinceEvent += dt;
        int events = 0;
        float sp = smooth.len();
        if (sp > minSpeed * scale) {
            V2 d = smooth * (1.0f / sp);
            if (sinceMove > 0.35f) hasDir = false;  // a pause breaks the chain
            sinceMove = 0;
            if (!hasDir) {
                strokeDir = d;
                hasDir = true;
            } else {
                float c = dot(d, strokeDir);
                if (c < -0.35f) {
                    if (sinceEvent > 0.05f) { ++events; sinceEvent = 0; }
                    strokeDir = d;
                } else if (c > 0.5f) {
                    strokeDir = d;  // follow gentle curves so they don't count
                }
            }
        }
        return events;
    }
};

// ---------------------------------------------------------------------------
// Particles
// ---------------------------------------------------------------------------
enum class PK : uint8_t { Spark, Ember, Goo, Mote, Flash, Ring };

struct Particle {
    V2 p, v;
    float life = 0, maxLife = 1, size = 1, drag = 0, grav = 0;
    PK kind = PK::Spark;
    uint8_t r = 255, g = 255, b = 255;
};

enum class SlidePhase : uint8_t { Orbit, Lock, Charge };

// Slide-mode brain state. Every Mart has its own, so several Marts each circle, lock on and charge.
struct SlideAI {
    SlidePhase phase = SlidePhase::Orbit;
    bool ready = false;             // false until slide mode starts a fresh orbit
    float phaseT = 0;               // time in the current phase
    float dir = 1.f;                // +1 / -1: which way he circles
    float radiusK = 1.f;            // per-Mart orbit radius variation so a crowd doesn't share one ring
    float sweep = 0, sweepNeed = 0, lastTheta = 0;  // radians swept around the cursor
};

struct Mart {
    V2 pos;                 // sprite centre (screen px)
    V2 knock;               // recoil velocity, decays quickly
    float ang = kPi / 2;    // heading
    float speed = 0;
    float tilt = 0;
    float sq = 0, sqv = 0;  // squash & stretch spring
    float cooldown = 0;
    float animT = 0;
    float size = 1.f;
    float mergeT = -1.f;
    bool canHit = false;    // set every frame by Sim::update: may this Mart hit the cursor right now?
    SlideAI slide;
    V2 trail[9];            // recent positions, drawn as slide-mode afterimages
    int trailN = 0;
};

struct Bullet {
    bool active = false;
    V2 pos, vel;
    Rect bounds;
    int lastX = 0, lastY = 0;  // where we last pinned the real cursor
    Wiggle wig;
    float trailCarry = 0;
};

struct Input {
    int cx = 0, cy = 0;       // real cursor (screen px)
    bool buttonDown = false;  // any mouse button held
    bool hitsEnabled = true;
    Rect monitor;             // monitor currently under the cursor
};

struct Output {
    bool setCursor = false;
    int x = 0, y = 0;
    bool cursorHit = false, merged = false;
};

struct Stats {
    int hits = 0, wallHits = 0, brakes = 0, releases = 0, sparks = 0;
};

class Sim {
public:
    Config cfg;
    Rng rng;
    Mart mart;
    std::vector<Mart> extraMarts;
    Bullet bullet;
    std::vector<Particle> parts;
    Stats stats;
    float aspect = 1.1f;  // sprite w/h
    float time = 0;
    V2 prevCursor;
    bool slideMode = false;
    float slideTrailT = 0;

    static constexpr size_t kMaxParts = 3500;

    void init(float scale, Rect startMonitor, int cx, int cy, float spriteAspect) {
        cfg.scale = scale;
        aspect = spriteAspect;
        // Mart floats in from just above the top edge of the monitor the cursor is on.
        mart.pos = V2((startMonitor.l + startMonitor.r) * 0.5f, startMonitor.t - drawH());
        mart.ang = kPi / 2;
        prevCursor = V2((float)cx, (float)cy);
        rng.s ^= (uint32_t)(cx * 73856093u) ^ (uint32_t)(cy * 19349663u);
    }

    float S(float v) const { return cfg.S(v); }
    float drawH() const { return S(cfg.martHeight); }
    float drawW() const { return drawH() * aspect; }
    float drawH(const Mart& m) const { return drawH() * m.size; }
    float drawW(const Mart& m) const { return drawW() * m.size; }
    V2 bodyCenter() const { return bodyCenter(mart); }
    V2 bodyCenter(const Mart& m) const { return m.pos + V2(0, 0.17f * drawH(m)); }
    bool busy() const { return bullet.active || !parts.empty(); }

    void addMart(V2 pos) {
        Mart m; m.pos = pos; m.ang = kPi / 2; extraMarts.push_back(m);
    }

    void update(float dt, const Input& in, Output& out) {
        out = Output{};
        dt = clampf(dt, 0.0f, 0.05f);
        time += dt;

        if (!in.hitsEnabled && bullet.active) bullet.active = false;  // tray toggle = instant release

        bool stepped = false;
        if (bullet.active) { stepBullet(dt, in, out); stepped = true; }

        V2 cursor = bullet.active ? bullet.pos : V2((float)in.cx, (float)in.cy);
        const bool hitsOk = in.hitsEnabled && !in.buttonDown;

        mart.canHit = hitsOk && mart.cooldown <= 0;
        stepMart(mart, dt, cursor, mart.canHit);
        for (Mart& m : extraMarts) {
            m.canHit = slideMode && hitsOk && m.cooldown <= 0;  // extra Marts only hit while sliding
            if (slideMode) {
                stepMart(m, dt, cursor, m.canHit);  // same slide brain as the main Mart
                continue;
            }
            V2 to = cursor - bodyCenter(m);
            float want = std::atan2(to.y, to.x), diff = wrapPi(want - m.ang);
            m.ang += clampf(diff, -cfg.martTurnRate * dt, cfg.martTurnRate * dt);
            m.speed += clampf(S(cfg.martMaxSpeed) - m.speed, -S(cfg.martAccel) * 2.5f * dt, S(cfg.martAccel) * dt);
            m.knock *= std::exp(-3.2f * dt);
            m.pos += (V2(std::cos(m.ang), std::sin(m.ang)) * m.speed + m.knock) * dt;
            m.animT += dt;
            m.cooldown = std::max(0.f, m.cooldown - dt);
            if (m.mergeT >= 0.f) m.mergeT += dt;
        }
        // Marts only merge when they are NOT sliding: a sliding Mart is a nextbot, not a blob.
        if (!slideMode) {
            size_t martCountBeforeMerge = extraMarts.size();
            mergeTouchingMarts();
            out.merged = extraMarts.size() < martCountBeforeMerge;
        }

        auto tryHit = [&](Mart& m) {
            if (!m.canHit || !ellipseHit(m, prevCursor, cursor)) return false;
            launch(m, cursor, in);
            out.cursorHit = true;
            if (!stepped) { stepBullet(dt, in, out); stepped = true; }
            return true;
        };
        if (!tryHit(mart) && slideMode)
            for (Mart& m : extraMarts) if (tryHit(m)) break;
        prevCursor = cursor;

        updateParticles(dt);
        if (slideMode) {
            slideTrailT += dt;
            if (slideTrailT >= 0.045f) {
                slideTrailT = 0;
                auto push = [](Mart& m) {
                    if (m.trailN == 9) { for (int i = 1; i < 9; ++i) m.trail[i - 1] = m.trail[i]; m.trailN = 8; }
                    m.trail[m.trailN++] = m.pos;
                };
                push(mart);
                for (Mart& m : extraMarts) push(m);
            }
        } else {
            slideTrailT = 0;
            mart.trailN = 0;
            for (Mart& m : extraMarts) m.trailN = 0;
        }
    }

    void mergeTouchingMarts() {
        if (extraMarts.empty()) return;
        std::vector<Mart> all; all.reserve(extraMarts.size() + 1); all.push_back(mart);
        all.insert(all.end(), extraMarts.begin(), extraMarts.end());
        for (size_t i = 0; i < all.size(); ++i) for (size_t j = i + 1; j < all.size();) {
            float reach = 0.42f * (drawW(all[i]) + drawW(all[j]));
            if ((bodyCenter(all[i]) - bodyCenter(all[j])).len() > reach) { ++j; continue; }
            Mart& a = all[i]; Mart b = all[j];
            float volume = a.size*a.size*a.size + b.size*b.size*b.size;
            a.pos = (a.pos * (a.size*a.size*a.size) + b.pos * (b.size*b.size*b.size)) * (1.f / volume);
            a.size = std::min(3.f, std::cbrt(volume));
            a.mergeT = 0.f;
            all.erase(all.begin() + j);
        }
        mart = all.front(); extraMarts.assign(all.begin() + 1, all.end());
    }

    // ---- Mart ------------------------------------------------------------
    void beginOrbit(Mart& m, V2 bc, V2 target) {
        SlideAI& a = m.slide;
        a.phase = SlidePhase::Orbit;
        a.phaseT = 0;
        a.sweep = 0;
        a.dir = rng.f() < 0.5f ? -1.f : 1.f;
        a.radiusK = rng.range(0.85f, 1.2f);
        a.sweepNeed = rng.range(cfg.slideSweepMin, cfg.slideSweepMax) * kPi;
        V2 r = bc - target;
        a.lastTheta = std::atan2(r.y, r.x);
    }

    // Slide-mode brain. Fills in how this Mart wants to steer this frame.
    //   Orbit : circle the cursor at ~slideOrbitRadius until he has swept enough of a circle
    //   Lock  : brake, face the cursor and wind up (a short, readable telegraph)
    //   Charge: home in on the cursor at full speed until he hits (or misses and re-circles)
    void slideAI(Mart& m, float dt, V2 target, bool canHit, float& want, float& turn, float& wantSpeed,
                 float& accUp, float& accDown) {
        SlideAI& ai = m.slide;
        V2 bc = bodyCenter(m);
        if (!ai.ready) { beginOrbit(m, bc, target); ai.ready = true; }
        ai.phaseT += dt;
        // No lock-on while the cursor is flying around as a bullet: he can't catch it anyway,
        // so he keeps circling/tailing it until the user has wiggled it back under control.
        canHit = canHit && !bullet.active;

        V2 r = bc - target;
        float d = r.len();
        float R = S(cfg.slideOrbitRadius) * ai.radiusK;
        V2 radial = d > 1e-3f ? r * (1.f / d) : V2(std::cos(m.ang), std::sin(m.ang));  // away from cursor
        V2 toCursor = radial * -1.f;

        accUp = S(cfg.slideAccel);
        accDown = S(cfg.slideBrake);

        switch (ai.phase) {
        case SlidePhase::Orbit: {
            // count how much of a circle he has actually gone around (only while close enough to count)
            float theta = std::atan2(r.y, r.x);
            if (d < R * 1.6f) ai.sweep += std::fabs(wrapPi(theta - ai.lastTheta));
            ai.lastTheta = theta;

            V2 desired;
            if (d > R * 1.8f) {
                desired = toCursor;  // too far away to circle: close the gap first
            } else {
                V2 tang(-radial.y * ai.dir, radial.x * ai.dir);
                float err = clampf((R - d) / R, -1.f, 1.f);  // >0 means he is too close
                desired = (tang + radial * (err * 1.6f)).norm();
            }
            want = std::atan2(desired.y, desired.x);
            turn = cfg.slideOrbitTurn;
            wantSpeed = S(cfg.slideOrbitSpeed);
            if (canHit && ai.phaseT >= cfg.slideOrbitMinT && ai.sweep >= ai.sweepNeed) {
                ai.phase = SlidePhase::Lock;
                ai.phaseT = 0;
                m.sqv -= 5.f;  // little crouch: the wind-up
            }
            break;
        }
        case SlidePhase::Lock:
            want = d > 1e-3f ? std::atan2(toCursor.y, toCursor.x) : m.ang;
            turn = cfg.slideChargeTurn;
            wantSpeed = S(30.f);
            if (!canHit) beginOrbit(m, bc, target);
            else if (ai.phaseT >= cfg.slideLockTime) {
                ai.phase = SlidePhase::Charge;
                ai.phaseT = 0;
                m.sqv += 7.f;  // lunge
            }
            break;
        case SlidePhase::Charge:
            want = d > 1e-3f ? std::atan2(toCursor.y, toCursor.x) : m.ang;
            turn = cfg.slideChargeTurn;
            wantSpeed = S(cfg.slideChargeSpeed);
            accUp = S(cfg.slideChargeAccel);
            // hit (cooldown starts), button held, or he missed: back to circling
            if (!canHit || ai.phaseT >= cfg.slideChargeMaxT) beginOrbit(m, bc, target);
            break;
        }
    }

    void stepMart(Mart& m, float dt, V2 target, bool canHit) {
        V2 to = target - bodyCenter(m);
        float dist = to.len();
        float want = dist > 1e-3f ? std::atan2(to.y, to.x) : m.ang;
        float diff = wrapPi(want - m.ang);
        float turn = cfg.martTurnRate;
        float wantSpeed = S(cfg.martMaxSpeed);
        float accUp = S(cfg.martAccel), accDown = accUp * 2.5f;

        if (slideMode) {
            slideAI(m, dt, target, canHit, want, turn, wantSpeed, accUp, accDown);
            diff = wrapPi(want - m.ang);
        } else {
            m.slide.ready = false;  // next slide session starts with a fresh orbit
            // Slow down when he has to turn sharply close to the target, otherwise a
            // turn-rate-limited chaser can orbit its target forever.
            if (dist < S(240.f)) wantSpeed *= 0.3f + 0.7f * std::max(0.f, std::cos(diff));
            // When he can't hit (cooldown / you're holding a button) he just hovers near you.
            if (!canHit) wantSpeed *= clampf((dist - S(40.f)) / S(160.f), 0.12f, 1.f);
        }

        float maxTurn = turn * dt;
        m.ang += clampf(diff, -maxTurn, maxTurn);
        m.speed += clampf(wantSpeed - m.speed, -accDown * dt, accUp * dt);

        V2 v(std::cos(m.ang) * m.speed, std::sin(m.ang) * m.speed);
        m.knock *= std::exp(-3.2f * dt);
        m.pos += (v + m.knock) * dt;

        float vx = v.x + m.knock.x;
        float tiltT = clampf(vx / S(cfg.martMaxSpeed), -1.f, 1.f) * 0.20f;
        m.tilt += (tiltT - m.tilt) * (1.f - std::exp(-6.f * dt));

        // squash & stretch spring
        m.sqv += (-180.f * m.sq - 9.f * m.sqv) * dt;
        m.sq += m.sqv * dt;

        m.animT += dt;
        if (m.mergeT >= 0.f) m.mergeT += dt;
        m.cooldown = std::max(0.f, m.cooldown - dt);
    }

    // Is the cursor segment a->b inside Mart's body ellipse?
    bool ellipseHit(V2 a, V2 b) const { return ellipseHit(mart, a, b); }
    bool ellipseHit(const Mart& m, V2 a, V2 b) const {
        V2 c = bodyCenter(m);
        float rx = 0.37f * drawW(m), ry = 0.30f * drawH(m);
        float len = (b - a).len();
        int steps = std::max(1, (int)std::ceil(len / S(6.f)));
        for (int i = 0; i <= steps; ++i) {
            V2 p = a + (b - a) * ((float)i / steps);
            float dx = (p.x - c.x) / rx, dy = (p.y - c.y) / ry;
            if (dx * dx + dy * dy <= 1.f) return true;
        }
        return false;
    }

    // ---- cursor bullet ---------------------------------------------------
    void launch(Mart& m, V2 cursor, const Input& in) {
        V2 n = (cursor - bodyCenter(m)).norm();
        if (n.len() < 0.5f) n = V2(std::cos(m.ang), std::sin(m.ang));
        float j = rng.range(-cfg.launchJitter, cfg.launchJitter);
        float c = std::cos(j), s = std::sin(j);
        n = V2(n.x * c - n.y * s, n.x * s + n.y * c);

        if (!bullet.active) {
            bullet.bounds = in.monitor;
            bullet.lastX = in.cx;
            bullet.lastY = in.cy;
            bullet.wig.reset();
            bullet.trailCarry = 0;
        }
        bullet.active = true;
        bullet.pos = cursor;
        bullet.vel = n * S(cfg.launchSpeed);

        m.knock += n * (-S(cfg.martRecoil));
        m.sqv += 6.f;
        m.cooldown = cfg.hitCooldown;
        ++stats.hits;
        spawnGoo(cursor, n);
    }

    void stepBullet(float dt, const Input& in, Output& out) {
        Bullet& b = bullet;

        // How far did the human move the mouse since we last pinned the cursor?
        V2 ud((float)(in.cx - b.lastX), (float)(in.cy - b.lastY));
        int ev = b.wig.update(ud, dt, cfg.scale, cfg.wiggleMinSpeed);
        if (ev > 0) {
            b.vel *= std::pow(cfg.brakePerWiggle, (float)ev);
            stats.brakes += ev;
            spawnBrake(b.pos);
        }

        advance(dt);

        if (b.vel.len() < S(cfg.releaseSpeed)) {
            b.active = false;
            ++stats.releases;
        }

        b.lastX = (int)std::lround(b.pos.x);
        b.lastY = (int)std::lround(b.pos.y);
        out.setCursor = true;
        out.x = b.lastX;
        out.y = b.lastY;
    }

    // Move the bullet and ricochet off the monitor edges (handles corners and
    // multiple bounces in a single frame).
    void advance(float dt) {
        Bullet& b = bullet;
        const float L = b.bounds.l, R = b.bounds.r - 1, T = b.bounds.t, B = b.bounds.b - 1;
        const float INF = 1e30f;
        float remaining = dt;
        for (int it = 0; it < 8 && remaining > 1e-6f; ++it) {
            V2 np = b.pos + b.vel * remaining;
            float tx = INF, ty = INF;
            if (b.vel.x < 0 && np.x < L) tx = (L - b.pos.x) / b.vel.x;
            else if (b.vel.x > 0 && np.x > R) tx = (R - b.pos.x) / b.vel.x;
            if (b.vel.y < 0 && np.y < T) ty = (T - b.pos.y) / b.vel.y;
            else if (b.vel.y > 0 && np.y > B) ty = (B - b.pos.y) / b.vel.y;
            float t = std::min(tx, ty);
            if (t >= INF) {
                emitTrail(b.pos, np);
                b.pos = np;
                break;
            }
            t = std::max(t, 0.f);
            V2 hit = b.pos + b.vel * t;
            emitTrail(b.pos, hit);
            b.pos = hit;
            remaining -= t;
            bool hx = tx <= ty + 1e-6f, hy = ty <= tx + 1e-6f;
            V2 v0 = b.vel;
            if (hx) {
                wallImpact(hit, V2(v0.x < 0 ? 1.f : -1.f, 0.f), v0);
                b.vel.x = -b.vel.x * cfg.restitution;
            }
            if (hy) {
                wallImpact(hit, V2(0.f, v0.y < 0 ? 1.f : -1.f), v0);
                b.vel.y = -b.vel.y * cfg.restitution;
            }
        }
        b.pos.x = clampf(b.pos.x, L, R);
        b.pos.y = clampf(b.pos.y, T, B);
    }

    // ---- effects ---------------------------------------------------------
    void emit(PK k, V2 p, V2 v, float life, float size, float drag, float grav,
              uint8_t r = 255, uint8_t g = 255, uint8_t bl = 255) {
        if (parts.size() >= kMaxParts) return;
        Particle q;
        q.kind = k; q.p = p; q.v = v; q.life = q.maxLife = life;
        q.size = size; q.drag = drag; q.grav = grav; q.r = r; q.g = g; q.b = bl;
        parts.push_back(q);
    }

    void wallImpact(V2 p, V2 n, V2 vel) {
        ++stats.wallHits;
        float sn = std::fabs(dot(vel, n));
        float k = clampf(sn / S(cfg.launchSpeed), 0.15f, 1.5f);
        int count = (int)(24 + 44 * std::min(k, 1.2f));
        float baseAng = std::atan2(n.y, n.x);
        V2 tang = vel - n * dot(vel, n);

        for (int i = 0; i < count; ++i) {
            float a = baseAng + rng.range(-1.2f, 1.2f);
            float sp = S(rng.range(220.f, 950.f)) * (0.45f + 0.55f * k);
            V2 v = V2(std::cos(a), std::sin(a)) * sp + tang * rng.range(0.15f, 0.45f);
            emit(PK::Spark, p, v, rng.range(0.30f, 0.95f), S(rng.range(1.2f, 2.3f)), 1.6f, S(1000.f));
        }
        for (int i = 0; i < 8; ++i) {  // slow glowing embers
            float a = baseAng + rng.range(-1.4f, 1.4f);
            V2 v = V2(std::cos(a), std::sin(a)) * S(rng.range(60.f, 240.f));
            emit(PK::Ember, p, v, rng.range(0.9f, 1.7f), S(rng.range(1.6f, 2.8f)), 2.2f, S(260.f));
        }
        emit(PK::Flash, p, V2(), 0.16f, S(70.f) * (0.6f + 0.4f * k), 0, 0);
        emit(PK::Ring, p, V2(), 0.28f, S(95.f) * (0.6f + 0.4f * k), 0, 0, 255, 205, 130);
        stats.sparks += count;
    }

    void spawnGoo(V2 p, V2 n) {
        float base = std::atan2(n.y, n.x);
        for (int i = 0; i < 16; ++i) {
            float a = base + rng.range(-1.0f, 1.0f);
            V2 v = V2(std::cos(a), std::sin(a)) * S(rng.range(150.f, 520.f));
            emit(PK::Goo, p, v, rng.range(0.4f, 0.8f), S(rng.range(2.5f, 5.0f)), 0.9f, S(1400.f), 70, 175, 225);
        }
        emit(PK::Ring, p, V2(), 0.22f, S(60.f), 0, 0, 140, 215, 255);
    }

    void spawnBrake(V2 p) {
        for (int i = 0; i < 6; ++i) {
            float a = rng.range(0.f, 2 * kPi);
            emit(PK::Mote, p, V2(std::cos(a), std::sin(a)) * S(rng.range(120.f, 260.f)),
                 0.3f, S(2.6f), 4.f, 0, 170, 230, 255);
        }
        emit(PK::Ring, p, V2(), 0.22f, S(44.f), 0, 0, 120, 220, 255);
    }

    void emitTrail(V2 a, V2 b) {
        Bullet& bl = bullet;
        V2 d = b - a;
        float len = d.len();
        if (len < 1e-3f) return;
        float step = S(14.f);
        float pos = step - bl.trailCarry;
        V2 dir = d * (1.f / len);
        while (pos <= len) {
            V2 p = a + dir * pos;
            emit(PK::Mote, p, V2(rng.range(-20.f, 20.f), rng.range(-20.f, 20.f)) * cfg.scale,
                 0.28f, S(2.4f), 3.f, 0, 150, 215, 255);
            pos += step;
        }
        bl.trailCarry = len - (pos - step);
    }

    void updateParticles(float dt) {
        for (size_t i = 0; i < parts.size();) {
            Particle& p = parts[i];
            p.life -= dt;
            if (p.life <= 0) {
                parts[i] = parts.back();
                parts.pop_back();
                continue;
            }
            p.v *= std::exp(-p.drag * dt);
            p.v.y += p.grav * dt;
            p.p += p.v * dt;
            ++i;
        }
    }
};

}  // namespace mart
