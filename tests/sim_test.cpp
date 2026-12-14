// Headless tests for the Mart simulation. Emulates what Windows does with the
// cursor: we pin it every frame, and the human's mouse motion stacks on top.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../src/mart_gfx.h"

using namespace mart;

static int g_fail = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            ++g_fail;                                     \
            std::printf("  FAIL: " __VA_ARGS__);          \
            std::printf("   [%s:%d]\n", __FILE__, __LINE__); \
        }                                                 \
    } while (0)

struct Env {
    Sim sim;
    Rect mon{0, 0, 1920, 1080};
    int cx = 960, cy = 540;
    bool btn = false, hitsOn = true;
    double accX = 0, accY = 0;  // fractional mouse motion
    float t = 0;

    void reset(int x, int y, float aspect = 183.f / 164.f) {
        sim = Sim{};
        cx = x; cy = y; t = 0; accX = accY = 0;
        sim.init(1.0f, mon, cx, cy, aspect);
    }
    // user moves the mouse by (dx,dy) before this frame; Windows clamps to the monitor
    void step(float dt, double dx = 0, double dy = 0) {
        accX += dx; accY += dy;
        int ix = (int)std::lround(accX), iy = (int)std::lround(accY);
        accX -= ix; accY -= iy;
        cx = std::min(std::max(cx + ix, (int)mon.l), (int)mon.r - 1);
        cy = std::min(std::max(cy + iy, (int)mon.t), (int)mon.b - 1);
        Input in; in.cx = cx; in.cy = cy; in.buttonDown = btn; in.hitsEnabled = hitsOn; in.monitor = mon;
        Output out;
        sim.update(dt, in, out);
        if (out.setCursor) { cx = out.x; cy = out.y; }
        t += dt;
    }
    // park Mart right on the cursor so the hit happens next frame
    void putMartOnCursor() {
        sim.mart.pos = V2((float)cx, (float)cy - 0.17f * sim.drawH());
        sim.mart.cooldown = 0;
    }
};

static const float DT = 1.f / 120.f;

static void testFullFlow() {
    std::printf("[1] Mart floats in, hits the cursor, cursor ricochets with sparks\n");
    Env e; e.reset(960, 540);
    float hitTime = -1; int wallHitsAtHit = 0;
    float speed0 = 0; bool speedConst = true, inBounds = true;
    for (int i = 0; i < 120 * 30; ++i) {
        e.step(DT);
        if (e.sim.stats.hits == 1 && hitTime < 0) { hitTime = e.t; wallHitsAtHit = e.sim.stats.wallHits; speed0 = e.sim.bullet.vel.len(); }
        if (e.sim.bullet.active) {
            if (std::fabs(e.sim.bullet.vel.len() - speed0) > speed0 * 0.001f) speedConst = false;
            if (e.cx < 0 || e.cx > 1919 || e.cy < 0 || e.cy > 1079) inBounds = false;
        }
        if (hitTime > 0 && e.t > hitTime + 4.0f) break;
    }
    std::printf("  Mart reached the cursor at t=%.1fs, launch speed %.0f px/s\n", hitTime, speed0);
    CHECK(hitTime > 0, "Mart never reached the cursor");
    CHECK(e.sim.stats.wallHits - wallHitsAtHit >= 4, "expected several ricochets in 4s, got %d", e.sim.stats.wallHits - wallHitsAtHit);
    CHECK(speedConst, "speed changed without any wiggling (should be perfectly elastic)");
    CHECK(inBounds, "cursor left the monitor");
    CHECK(e.sim.stats.sparks > 100, "too few sparks: %d", e.sim.stats.sparks);
    CHECK(e.sim.bullet.active, "cursor should keep ricocheting until the user wiggles");
    std::printf("  wall hits: %d, sparks spawned: %d\n", e.sim.stats.wallHits, e.sim.stats.sparks);
}

static void launchReady(Env& e) {
    e.reset(960, 540);
    e.putMartOnCursor();
    e.step(DT);
    for (int i = 0; i < 30; ++i) e.step(DT);  // let it fly a moment
}

static void testWiggleBrakes() {
    std::printf("[2] Wiggling the mouse cancels the velocity\n");
    Env e; launchReady(e);
    CHECK(e.sim.bullet.active, "bullet should be active");
    float w0 = e.t; double prev = 0; float stopAt = -1;
    for (int i = 0; i < 120 * 4; ++i) {
        double ph = 2 * kPi * 5.0 * (e.t - w0);          // 5 Hz wiggle
        double x = 45.0 * std::sin(ph);                  // +-45px
        e.step(DT, x - prev, 0); prev = x;
        if (!e.sim.bullet.active && stopAt < 0) { stopAt = e.t - w0; break; }
    }
    std::printf("  5 Hz / 45px wiggle: cursor released after %.2fs, %d reversals\n", stopAt, e.sim.stats.brakes);
    CHECK(stopAt > 0 && stopAt < 2.0f, "wiggle failed to stop the cursor in time (stopAt=%.2f)", stopAt);
    CHECK(e.cx >= 0 && e.cx < 1920 && e.cy >= 0 && e.cy < 1080, "cursor out of bounds after stop");
    CHECK(e.sim.stats.releases == 1, "expected exactly one release");
}

static void testSlowWiggle() {
    std::printf("[2b] A lazy 2.5 Hz wiggle still works, a diagonal one too\n");
    for (int variant = 0; variant < 2; ++variant) {
        Env e; launchReady(e);
        float w0 = e.t; double prev = 0; float stopAt = -1;
        for (int i = 0; i < 120 * 6; ++i) {
            double x = (variant == 0 ? 80.0 : 40.0) * std::sin(2 * kPi * 2.5 * (e.t - w0));
            e.step(DT, x - prev, variant == 0 ? 0 : x - prev);
            prev = x;
            if (!e.sim.bullet.active && stopAt < 0) stopAt = e.t - w0;
        }
        std::printf("  variant %d stopped after %.2fs\n", variant, stopAt);
        CHECK(stopAt > 0 && stopAt < 4.0f, "slow wiggle variant %d didn't stop (%.2f)", variant, stopAt);
    }
}

static void testNoFalseBraking() {
    std::printf("[3] Normal mouse motion must NOT brake the cursor\n");
    {   // a long straight drag
        Env e; launchReady(e);
        for (int i = 0; i < 120 * 2; ++i) e.step(DT, 7.0, 0);
        CHECK(e.sim.stats.brakes == 0, "straight drag caused %d brake events", e.sim.stats.brakes);
        CHECK(e.sim.bullet.active, "straight drag stopped the cursor");
    }
    {   // a slow lazy sweep back and forth (well under the wiggle speed)
        Env e; launchReady(e);
        float w0 = e.t; double prev = 0;
        for (int i = 0; i < 120 * 4; ++i) {
            double x = 150.0 * std::sin(2 * kPi * 0.3 * (e.t - w0));
            e.step(DT, x - prev, 0); prev = x;
        }
        CHECK(e.sim.stats.brakes == 0, "slow sweep caused %d brake events", e.sim.stats.brakes);
    }
    {   // sensor jitter: +-1px noise
        Env e; launchReady(e);
        for (int i = 0; i < 120 * 3; ++i) e.step(DT, (i % 2) ? 1.0 : -1.0, (i % 3) ? 1.0 : -1.0);
        CHECK(e.sim.stats.brakes == 0, "jitter caused %d brake events", e.sim.stats.brakes);
    }
    {   // a single flick there-and-back then stop (one reversal at most)
        Env e; launchReady(e);
        for (int i = 0; i < 20; ++i) e.step(DT, 8, 0);
        for (int i = 0; i < 20; ++i) e.step(DT, -8, 0);
        for (int i = 0; i < 120; ++i) e.step(DT, 0, 0);
        CHECK(e.sim.stats.brakes <= 1, "single flick-back produced %d reversals", e.sim.stats.brakes);
    }
}

static void testCorner() {
    std::printf("[4] Corner bounce\n");
    Env e; e.reset(960, 540);
    e.sim.bullet.active = true;
    e.sim.bullet.bounds = e.mon;
    e.sim.bullet.pos = V2(1900, 1060);
    e.sim.bullet.vel = V2(2000, 2000);
    e.sim.bullet.lastX = 1900; e.sim.bullet.lastY = 1060;
    e.cx = 1900; e.cy = 1060;
    int before = e.sim.stats.wallHits;
    e.step(0.02f);
    CHECK(e.sim.stats.wallHits - before == 2, "corner should count two wall hits, got %d", e.sim.stats.wallHits - before);
    CHECK(e.sim.bullet.vel.x < 0 && e.sim.bullet.vel.y < 0, "velocity should be reversed on both axes");
    CHECK(e.cx <= 1919 && e.cy <= 1079, "cursor ended outside the screen");
}

static void testGuards() {
    std::printf("[5] No hit while a mouse button is held; cooldown; tray toggle\n");
    {
        Env e; e.reset(960, 540); e.btn = true;
        e.putMartOnCursor();
        for (int i = 0; i < 120; ++i) e.step(DT);
        CHECK(e.sim.stats.hits == 0, "Mart hit the cursor while a button was held");
        e.btn = false;
        for (int i = 0; i < 20; ++i) e.step(DT);
        CHECK(e.sim.stats.hits == 1, "Mart should hit once the button is released (hits=%d)", e.sim.stats.hits);
    }
    {
        Env e; e.reset(960, 540); e.putMartOnCursor();
        for (int i = 0; i < 12; ++i) e.step(DT);
        CHECK(e.sim.stats.hits == 1, "expected one hit");
        // bullet flying, cooldown running: Mart must not retrigger right away
        for (int i = 0; i < 60; ++i) e.step(DT);
        CHECK(e.sim.stats.hits == 1, "cooldown ignored (hits=%d)", e.sim.stats.hits);
    }
    {
        Env e; launchReady(e);
        e.hitsOn = false;
        e.step(DT);
        CHECK(!e.sim.bullet.active, "disabling hits from the tray should release the cursor");
    }
    {
        Env e; e.reset(960, 540); e.hitsOn = false; e.putMartOnCursor();
        for (int i = 0; i < 240; ++i) e.step(DT);
        CHECK(e.sim.stats.hits == 0, "hits happened while disabled");
    }
}

static void testChaseDoesNotOrbit() {
    std::printf("[6] Mart can catch a cursor that is off to the side\n");
    Env e; e.reset(300, 900);
    e.sim.mart.pos = V2(1500, 200);
    e.sim.mart.ang = 0;  // facing away
    for (int i = 0; i < 120 * 40 && e.sim.stats.hits == 0; ++i) e.step(DT);
    std::printf("  caught after %.1fs\n", e.t);
    CHECK(e.sim.stats.hits == 1, "Mart never caught a stationary cursor within 40s");
}

// ---------------------------------------------------------------------------
// Visual check: dump a strip of frames around a wall impact as a PPM.
// ---------------------------------------------------------------------------
static std::vector<uint8_t> readFile(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}


static void testSlideNextbot() {
    std::printf("[6] Slide mode: circles the cursor, winds up, locks on and charges\n");
    for (int seed = 0; seed < 5; ++seed) {
        Env e; e.reset(960, 540);
        e.sim.rng.s ^= (uint32_t)(seed * 2654435761u);
        e.sim.slideMode = true;
        // start him a bit away from the (stationary) cursor so he has to come in first
        e.sim.mart.pos = V2(960.f - 700.f, 540.f - 300.f);
        const Config& c = e.sim.cfg;
        const float R = c.slideOrbitRadius;
        bool sawOrbit = false, sawLock = false, sawCharge = false;
        float sweep = 0, lastTheta = 0; bool haveTheta = false;
        float sweepAtLock = -1, minLockSpeed = 1e9f, peakChargeSpeed = 0, maxSpeed = 0;
        float minD = 1e9f, maxD = 0;  // orbit radius while circling (after settling in)
        float hitT = -1; bool finite = true;
        for (int i = 0; i < 120 * 25 && hitT < 0; ++i) {
            e.step(DT);
            const Mart& m = e.sim.mart;
            V2 r = e.sim.bodyCenter() - V2((float)e.cx, (float)e.cy);
            float d = r.len(), th = std::atan2(r.y, r.x);
            if (!std::isfinite(m.pos.x) || !std::isfinite(m.pos.y) || !std::isfinite(m.speed)) finite = false;
            maxSpeed = std::max(maxSpeed, m.speed);
            auto ph = e.sim.mart.slide.phase;
            if (ph == SlidePhase::Orbit) {
                if (d < R * 1.6f) {
                    if (haveTheta) sweep += std::fabs(wrapPi(th - lastTheta));
                    if (sweep > kPi) { sawOrbit = true; minD = std::min(minD, d); maxD = std::max(maxD, d); }
                }
            } else if (ph == SlidePhase::Lock) {
                if (!sawLock) sweepAtLock = sweep;
                sawLock = true;
                minLockSpeed = std::min(minLockSpeed, m.speed);
            } else if (ph == SlidePhase::Charge) {
                sawCharge = true;
                peakChargeSpeed = std::max(peakChargeSpeed, m.speed);
            }
            lastTheta = th; haveTheta = true;
            if (e.sim.stats.hits >= 1) hitT = e.t;
        }
        std::printf("  seed %d: circled %.1f half-turns, orbit radius %.0f-%.0f px, wind-up speed %.0f, charge peak %.0f px/s, hit at %.1fs\n",
                    seed, sweepAtLock / kPi, minD, maxD, minLockSpeed, peakChargeSpeed, hitT);
        CHECK(finite, "seed %d: position went non-finite", seed);
        CHECK(sawOrbit && sawLock && sawCharge, "seed %d: missing phase (orbit %d, lock %d, charge %d)", seed, sawOrbit, sawLock, sawCharge);
        CHECK(sweepAtLock >= c.slideSweepMin * kPi * 0.8f, "seed %d: locked on after only %.1f half-turns", seed, sweepAtLock / kPi);
        CHECK(minD > R * 0.7f && maxD < R * 1.5f, "seed %d: orbit radius drifted (%.0f-%.0f vs %.0f)", seed, minD, maxD, R);
        CHECK(minLockSpeed < c.slideOrbitSpeed * 0.35f, "seed %d: no wind-up braking (min speed %.0f)", seed, minLockSpeed);
        CHECK(peakChargeSpeed > c.slideOrbitSpeed * 1.15f, "seed %d: charge not faster than circling (%.0f)", seed, peakChargeSpeed);
        CHECK(maxSpeed <= c.slideChargeSpeed * 1.02f, "seed %d: exceeded top speed (%.0f)", seed, maxSpeed);
        CHECK(hitT > 0 && hitT < 20.f, "seed %d: never connected with the cursor (t=%.1f)", seed, hitT);
    }
}

static void testSlideRecirclesAfterHit() {
    std::printf("[6b] Slide mode: after a hit he circles again instead of dive-bombing; leaving slide resets\n");
    Env e; e.reset(960, 540);
    e.sim.slideMode = true;
    e.putMartOnCursor();
    e.sim.mart.slide.phase = SlidePhase::Charge; e.sim.mart.slide.ready = true;
    e.step(DT);
    CHECK(e.sim.stats.hits == 1, "expected the parked Mart to hit immediately");
    for (int i = 0; i < 10; ++i) e.step(DT);
    CHECK(e.sim.mart.slide.phase == SlidePhase::Orbit, "should be circling after a hit (phase %d)", (int)e.sim.mart.slide.phase);
    e.sim.slideMode = false;
    e.step(DT);
    CHECK(!e.sim.mart.slide.ready, "leaving slide mode should reset the AI");
}

static void testSlideDoesNotMerge() {
    std::printf("[6c] Slide mode: Marts never merge; normal mode still merges them\n");
    for (int slide = 0; slide < 2; ++slide) {
        Env e; e.reset(960, 540);
        e.sim.slideMode = slide == 1;
        e.sim.mart.pos = V2(300.f, 300.f);
        e.sim.addMart(V2(310.f, 300.f));   // overlapping on purpose
        e.sim.addMart(V2(290.f, 305.f));
        bool merged = false;
        for (int i = 0; i < 120 * 3; ++i) {
            e.step(DT);
            if (e.sim.extraMarts.size() < 2) merged = true;
        }
        std::printf("  slide=%d: extras left %zu, merged=%d\n", slide, e.sim.extraMarts.size(), (int)merged);
        if (slide) CHECK(!merged && e.sim.extraMarts.size() == 2, "Marts merged while sliding");
        else CHECK(merged, "normal mode should still merge touching Marts");
    }
}

static void testSlideAllMartsAreNextbots() {
    std::printf("[6d] Slide mode: every Mart runs the slide brain, and any of them can land the hit\n");
    Env e; e.reset(960, 540);
    e.sim.slideMode = true;
    e.sim.mart.pos = V2(150.f, 150.f);
    e.sim.addMart(V2(1700.f, 150.f));
    e.sim.addMart(V2(150.f, 950.f));
    e.sim.addMart(V2(1700.f, 950.f));
    std::vector<bool> locked(4, false);
    float maxSpeed = 0; bool finite = true;
    for (int i = 0; i < 120 * 12 && e.sim.stats.hits == 0; ++i) {
        e.step(DT);
        auto look = [&](const Mart& m, int k) {
            if (!m.slide.ready) return;
            if (m.slide.phase != SlidePhase::Orbit) locked[k] = true;
            maxSpeed = std::max(maxSpeed, m.speed);
            if (!std::isfinite(m.pos.x) || !std::isfinite(m.pos.y)) finite = false;
        };
        look(e.sim.mart, 0);
        for (size_t k = 0; k < e.sim.extraMarts.size(); ++k) look(e.sim.extraMarts[k], (int)k + 1);
    }
    CHECK(finite, "a Mart went non-finite");
    CHECK(e.sim.extraMarts.size() == 3, "expected 3 extra Marts, got %zu", e.sim.extraMarts.size());
    for (const Mart& m : e.sim.extraMarts) CHECK(m.slide.ready, "an extra Mart never started the slide AI");
    int started = 0; for (bool b : locked) started += b;
    std::printf("  %d of 4 Marts reached lock/charge before the first hit (hits=%d, top speed %.0f)\n",
                started, e.sim.stats.hits, maxSpeed);
    CHECK(e.sim.stats.hits == 1, "nobody hit the cursor");

    // An EXTRA Mart parked on the cursor in charge phase must be able to land the hit by itself.
    Env f; f.reset(960, 540);
    f.sim.slideMode = true;
    f.sim.mart.pos = V2(100.f, 100.f);           // main Mart far away
    f.sim.addMart(V2(960.f, 540.f - 0.17f * f.sim.drawH()));
    f.sim.extraMarts[0].slide.phase = SlidePhase::Charge; f.sim.extraMarts[0].slide.ready = true;
    f.step(DT);
    CHECK(f.sim.stats.hits == 1, "an extra Mart sitting on the cursor should hit it");
    CHECK(f.sim.extraMarts[0].cooldown > 0.f, "the extra Mart that hit should be on cooldown");
    CHECK(f.sim.mart.cooldown == 0.f, "the main Mart must not be put on cooldown by someone else's hit");

    // Extra Marts must not hit in normal mode (unchanged behaviour)
    Env g; g.reset(960, 540);
    g.sim.mart.pos = V2(100.f, 100.f);
    g.sim.addMart(V2(960.f, 540.f - 0.17f * g.sim.drawH()));
    g.step(DT);
    CHECK(g.sim.stats.hits == 0, "extra Marts should not hit outside slide mode");
}

static void dumpFrames(const char* blobPath, const char* outPrefix) {
    static std::vector<uint8_t> blob = readFile(blobPath);
    Sprite spr;
    if (!parseSprite(blob.data(), blob.size(), spr)) { std::printf("bad sprite blob\n"); ++g_fail; return; }
    Env e; e.reset(960, 540, (float)spr.w / spr.h);
    // a small "desktop" so we can see the overlay on top of something
    const int W = 1920, H = 1080;
    std::vector<uint32_t> buf((size_t)W * H, 0);
    Canvas cv; cv.px = buf.data(); cv.w = W; cv.h = H;

    // Fire from Mart toward the left wall so the impact is clearly visible.
    e.putMartOnCursor();
    e.step(DT);
    e.sim.bullet.vel = V2(-2200, -300);
    e.sim.mart.pos = V2(780, 520);  // keep him in view on the left-centre
    e.sim.mart.cooldown = 99;
    // dt steps until the first wall hit
    int impactFrame = -1;
    for (int i = 0; i < 600; ++i) {
        int before = e.sim.stats.wallHits;
        e.step(DT);
        if (e.sim.stats.wallHits > before) { impactFrame = i; break; }
    }
    std::printf("  first wall impact after %d frames at cursor (%d,%d)\n", impactFrame, e.cx, e.cy);
    CHECK(impactFrame >= 0, "no impact for frame dump");

    int dumps[] = {1, 8, 22, 50};
    int di = 0;
    for (int f = 0; f <= 50; ++f) {
        if (f > 0) e.step(DT);
        cv.beginFrame();
        renderScene(cv, e.sim, spr);
        IRect d = cv.endFrame();
        if (f == 20) std::printf("  dirty rect at +20 frames: %dx%d (full screen would be %dx%d)\n", d.r - d.l, d.b - d.t, W, H);
        if (di < 4 && f == dumps[di]) {
            char name[256]; std::snprintf(name, sizeof name, "%s_%d.ppm", outPrefix, di);
            FILE* fp = std::fopen(name, "wb");
            std::fprintf(fp, "P6\n%d %d\n255\n", W, H);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    // composite premultiplied overlay over a fake dark-purple desktop
                    uint32_t p = buf[(size_t)y * W + x];
                    float a = (p >> 24) / 255.f;
                    float bgr = 30 + 25.f * y / H, bgg = 14 + 8.f * y / H, bgb = 60 + 30.f * x / W;
                    float r = ((p >> 16) & 255) + bgr * (1 - a), g = ((p >> 8) & 255) + bgg * (1 - a), b = (p & 255) + bgb * (1 - a);
                    uint8_t px3[3] = {(uint8_t)std::min(255.f, r), (uint8_t)std::min(255.f, g), (uint8_t)std::min(255.f, b)};
                    std::fwrite(px3, 1, 3, fp);
                }
            std::fclose(fp);
            ++di;
        }
    }
}

int main(int argc, char** argv) {
    testFullFlow();
    testWiggleBrakes();
    testSlowWiggle();
    testNoFalseBraking();
    testCorner();
    testGuards();
    testChaseDoesNotOrbit();
    testSlideNextbot();
    testSlideRecirclesAfterHit();
    testSlideDoesNotMerge();
    testSlideAllMartsAreNextbots();
    if (argc >= 3) { std::printf("[7] frame dump\n"); dumpFrames(argv[1], argv[2]); }
    std::printf(g_fail ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
