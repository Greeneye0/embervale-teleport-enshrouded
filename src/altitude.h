#pragma once
#include "countdown.h"
#include <cstring>
#include <algorithm>

namespace teleport {
struct WorldBounds {Destination minimum{},maximum{};};
// Native SceneResetPlayersOutOfBounds uses fixed 32.32 metre coordinates.
// This reads the first, world-wide box copied by native e998d0; it does
// not substitute voxel-grid height or a hard-coded world ceiling.
inline bool ReadWorldBounds(const void* manager,WorldBounds& out) {
    if(!manager)return false;
    auto bytes=static_cast<const uint8_t*>(manager);
    const uint8_t* boxes=nullptr;uint64_t count=0;
    memcpy(&boxes,bytes+0xb0,sizeof boxes);memcpy(&count,bytes+0xb8,sizeof count);
    if(!boxes||!count||count>4096)return false;
    WorldBounds value;
    memcpy(&value.minimum,boxes,24);memcpy(&value.maximum,boxes+24,24);
    constexpr int64_t limit=100000LL*4294967296LL;
    const int64_t low[]={value.minimum.x,value.minimum.y,value.minimum.z};
    const int64_t high[]={value.maximum.x,value.maximum.y,value.maximum.z};
    for(unsigned i=0;i<3;++i)if(low[i]<-limit||high[i]>limit||low[i]>=high[i])return false;
    out=value;return true;
}
inline bool HighDestination(WorldBounds bounds,Destination ground,Destination& out) {
    constexpr int64_t metre=4294967296LL;
    // Four metres of headroom below the reset box; require an actual aerial trip.
    // Native enforcement and the actor's origin still require live validation.
    if(ground.x<=bounds.minimum.x||ground.x>=bounds.maximum.x||
       ground.z<=bounds.minimum.z||ground.z>=bounds.maximum.z||
       ground.y<bounds.minimum.y||ground.y>=bounds.maximum.y)return false;
    if(bounds.maximum.y-ground.y<=12*metre)return false;
    out=ground;out.y=bounds.maximum.y-4*metre;return true;
}
// Ground from the terrain ray must lie inside the out-of-bounds box, at least four metres
// under its ceiling, and clearly below where the ray started: a hit at the start means a
// freshly loaded cell answered before it held real terrain. Landing above the box sends the
// player to their altar, so such a hit is rechecked instead of used.
inline bool PlausibleGround(bool boundsKnown,const WorldBounds& bounds,Destination ground,int64_t rayTop) {
    constexpr int64_t metre=4294967296LL;
    if(rayTop&&ground.y>=rayTop-metre)return false;
    if(boundsKnown&&(ground.y<=bounds.minimum.y||ground.y>=bounds.maximum.y-4*metre))return false;
    return true;
}
// A floor for a map pin (y = the pin's height): the ray must have started in open air, with
// at least two metres between its start and the hit, and the hit must lie between 7.5 m under
// and 3 m over the pin. Anything else (a start inside rock, a roof far above a vault's pin, a
// drop far below it) is not the pin's floor.
inline bool FloorFits(int64_t low,int64_t high,int64_t rayTop,int64_t floor){
    constexpr int64_t metre=4294967296LL;
    return rayTop-floor>=2*metre&&floor>=low&&floor<=high;
}
inline bool PinFloorFits(int64_t pinY,int64_t rayTop,int64_t floor){
    constexpr int64_t metre=4294967296LL;
    // 7.5 m: a place's pin can float over its ground (a Hollow Halls entrance 2.5 m, refused by the old 2 m limit,
    // 2026-12-17); kept under the 8 m where the game's fall damage starts.
    return FloorFits(pinY-metre*15/2,pinY+3*metre,rayTop,floor)&&rayTop-floor>=metre*5/2;
}
// Where the rays for a floor start: over a pin 2.5, 4 and 6 m above it (a start inside rock moves
// up); in a level, from 2.5 m over its top down to 2 m over its bottom, every 3 m (a start inside
// the slab between two levels moves down into the level). Returns the count (at most 24).
inline int FloorStarts(int64_t pinY,Level level,double* out) {
    constexpr double metre=4294967296.0;
    int n=0;
    if(level.close) {
        // /mt5 encodes the chest base three metres below high. Try a
        // lower start too for a tight ceiling. Never search lower storeys.
        const double base=double(level.high)/metre-3.0;
        out[0]=base+2.55;out[1]=base+2.05;out[2]=base+1.55;
        return 3;
    }
    if(level) {
        for(double y=double(level.high)/metre+2.5;y>=double(level.low)/metre+2.0&&n<24;y-=3.0)out[n++]=y;
        return n;
    }
    for(double lift:{2.5,4.0,6.0})out[n++]=double(pinY)/metre+lift;
    return n;
}
// Two ground readings on consecutive ticks must agree within half a metre.
inline bool SameGround(int64_t a,int64_t b){constexpr int64_t half=4294967296LL/2;return (a>b?a-b:b-a)<=half;}
// The top surface can be the floor of a narrow pit (a shaft in a ruin, a crevice) while the
// map shows the ground around it. ring holds the surfaces on a circle around the target
// (valid=false where none was usable). When at least seven of the eight stand 20 m or more
// above the centre, the target is a pit: land on its rim, at the ring surface closest to the
// median of those, so a tower beside the pit is not chosen. Returns that index, or -1.
// Checked on the game's own voxel data: about 1 in 2000 random points is such a pit.
inline int PitRim(int64_t centre,const int64_t* ring,const bool* valid,size_t n) {
    constexpr int64_t metre=4294967296LL;
    int64_t high[16];size_t count=0;
    for(size_t i=0;i<n&&i<16;++i)if(valid[i]&&ring[i]>=centre+20*metre)high[count++]=ring[i];
    if(count<7)return -1;
    std::sort(high,high+count);auto median=high[count/2];
    int best=-1;
    for(size_t i=0;i<n&&i<16;++i) {
        if(!valid[i]||ring[i]<centre+20*metre)continue;
        auto d=ring[i]>median?ring[i]-median:median-ring[i];
        if(best<0){best=int(i);continue;}
        auto b=ring[size_t(best)]>median?ring[size_t(best)]-median:median-ring[size_t(best)];
        if(d<b)best=int(i);
    }
    return best;
}
}
