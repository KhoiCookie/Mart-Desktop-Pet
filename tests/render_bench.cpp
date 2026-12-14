// Headless stress benchmark for simulation updates and software rendering.
// Run from the repository root: g++ -O2 -std=c++17 tests/render_bench.cpp -o render_bench && ./render_bench
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
#include "../src/mart_gfx.h"

using namespace mart;
using Clock = std::chrono::steady_clock;

static std::vector<uint8_t> readBlob(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool load(const char* path, std::vector<uint8_t>& bytes, Sprite& sprite) {
    bytes = readBlob(path);
    return !bytes.empty() && parseSprite(bytes.data(), bytes.size(), sprite);
}

static void runCase(int extraCount, const Sprite& base, const Sprite& merge, const Sprite& slide) {
    constexpr int W = 1920, H = 1080, frames = 180;
    Sim sim;
    sim.init(1.f, Rect{0, 0, (float)W, (float)H}, 1750, 940, (float)base.w / base.h);
    sim.slideMode = true;
    sim.mart.pos = V2(380, 420);
    sim.mart.size = 3.f;
    for (int i = 0; i < 9; ++i) sim.slideTrail.push_back(V2(380.f - i * 18.f, 420.f - i * 7.f));
    for (int i = 0; i < extraCount; ++i) {
        int col = i % 6, row = i / 6;
        sim.addMart(V2(180.f + col * 300.f, 180.f + row * 340.f));
    }

    std::vector<uint32_t> pixels((size_t)W * H, 0);
    Canvas cv; cv.px = pixels.data(); cv.w = W; cv.h = H;
    Input in; in.cx = 1750; in.cy = 940; in.hitsEnabled = false; in.monitor = Rect{0, 0, (float)W, (float)H};
    double updateMs = 0, renderMs = 0;
    for (int frame = 0; frame < frames; ++frame) {
        Output out;
        auto t0 = Clock::now();
        sim.update(1.f / 60.f, in, out);
        auto t1 = Clock::now();
        cv.beginFrame();
        renderScene(cv, sim, base, &merge, &slide);
        cv.endFrame();
        auto t2 = Clock::now();
        updateMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
        renderMs += std::chrono::duration<double, std::milli>(t2 - t1).count();
    }
    std::printf("extra=%2d total=%2zu  sim=%6.3f ms/frame  render=%7.3f ms/frame  render-cap=%5.1f fps\n",
                extraCount, sim.extraMarts.size() + 1, updateMs / frames, renderMs / frames,
                1000.0 / (renderMs / frames));
}

int main() {
    std::vector<uint8_t> baseBytes, mergeBytes, slideBytes;
    Sprite base, merge, slide;
    if (!load("assets/frames.bin", baseBytes, base) ||
        !load("assets/merge_frames.bin", mergeBytes, merge) ||
        !load("assets/slide_frames.bin", slideBytes, slide)) {
        std::fprintf(stderr, "Could not load sprite frame blobs from assets/. Run from the repo root.\n");
        return 1;
    }
    std::puts("180-frame 1080p software render stress benchmark (times are CPU milliseconds per frame)");
    for (int n : {0, 1, 4, 8, 16}) runCase(n, base, merge, slide);
}
