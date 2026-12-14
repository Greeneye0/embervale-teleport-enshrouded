#pragma once
#include <cmath>
#include <cstdint>
namespace teleport {
struct Destination { int64_t x, y, z; };
// A height band to land in (32.32 metres; low 0: none): the level a dungeon map shows.
// A dungeon map's height band to land in. beside: the spot is a teleport pad, so land beside it, never on it (it
// could set the pad off): its own column and anything under 3 m from it are left out (travel PinFloor).
// close: with beside, a chest: land about 2 m from it (a pad or trap keeps 3 m off).
struct Level { int64_t low{}, high{}; bool beside{}, close{}; explicit operator bool() const { return low>0&&high>low; } };
inline bool Convert(float sx,float sy,float ox,float oy,float zoom,float width,float height,Destination& out) {
    if (!std::isfinite(zoom)||zoom<=0 || !std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0||width>100000||height>100000) return false;
    double x=(double(sx)-ox)/zoom, z=height-(double(sy)-oy)/zoom;
    if (!std::isfinite(x)||!std::isfinite(z)||x<0||z<0||x>width||z>height) return false;
    out={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)}; return true;
}
// The middle of the map view in map units (x right, y down from the top edge), as a world
// destination: x stays, z counts up from the map's bottom edge.
inline bool MapCentre(float mx,float my,float width,float height,Destination& out) {
    if(!std::isfinite(mx)||!std::isfinite(my)||!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0||width>100000||height>100000)return false;
    double x=mx,z=double(height)-my;
    if(x<0||z<0||x>width||z>height)return false;
    out={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)};return true;
}
// MapLiveTeleportOwner returns 1 for live, 2 for flat. Older builds
// have no export (-1) and can still queue a live pick before dispatch.
inline bool YieldFlatHold(int ownerAnswer,bool explicitPending) {
    return ownerAnswer==1 || explicitPending;
}
struct Countdown {
    bool active=false;
    uint64_t started=0;
    Destination target{};
    void cancel() {active=false;}
    void start(uint64_t now,Destination p) {active=true;started=now;target=p;}
    bool due(uint64_t now) const {return active&&now>=started&&now-started>=1000;}
    float progress(uint64_t now) const {return now<started?0:float(now-started>=1000?1000:now-started)/1000;}
};
}
