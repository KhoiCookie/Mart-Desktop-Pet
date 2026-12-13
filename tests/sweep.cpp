// Sweep wiggle amplitude/frequency to see how forgiving the detector is.
#include <cstdio>
#include "../src/mart_gfx.h"
using namespace mart;
struct R { float stop; int brakes; };
static R run(double amp, double freq, float dt, float minSpeed) {
    Sim sim; Rect mon{0,0,1920,1080}; sim.init(1.f, mon, 960, 540, 1.116f);
    sim.cfg.wiggleMinSpeed = minSpeed;
    int cx=960, cy=540; double acc=0, prev=0; float t=0;
    sim.mart.pos = V2(960, 540 - 0.17f*sim.drawH());
    auto step=[&](double dx){
        acc+=dx; int ix=(int)std::lround(acc); acc-=ix;
        cx=std::min(std::max(cx+ix,0),1919);
        Input in; in.cx=cx; in.cy=cy; in.monitor=mon; Output o; sim.update(dt,in,o);
        if(o.setCursor){cx=o.x;cy=o.y;} t+=dt; };
    for(int i=0;i<(int)(0.3/dt);++i) step(0);      // fly a moment, no input
    float w0=t;
    for(int i=0;i<(int)(8/dt);++i){
        double x=amp*std::sin(2*kPi*freq*(t-w0)); step(x-prev); prev=x;
        if(!sim.bullet.active) return {t-w0, sim.stats.brakes};
    }
    return {-1, sim.stats.brakes};
}
int main(int argc,char**argv){
    float minSpeed = argc>1 ? (float)atof(argv[1]) : 260.f;
    for (float dt : {1.f/60.f, 1.f/120.f}) {
        std::printf("minSpeed=%.0f  dt=1/%d   rows=amplitude(px) cols=freq(Hz); value = seconds to stop ('--' = never)\n", minSpeed, (int)std::lround(1/dt));
        std::printf("amp\\Hz   2     3     4     6     8    10\n");
        for (double amp : {6.0, 10.0, 15.0, 25.0, 40.0, 70.0}) {
            std::printf("%5.0f ", amp);
            for (double f : {2.0,3.0,4.0,6.0,8.0,10.0}) { R r=run(amp,f,dt,minSpeed); if(r.stop<0) std::printf("   -- "); else std::printf(" %4.1fs", r.stop); }
            std::printf("\n");
        }
    }
}
