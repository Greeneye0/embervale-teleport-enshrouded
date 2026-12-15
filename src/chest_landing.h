#pragma once
#include "terrain.h"
#include <cmath>

namespace teleport {
struct ChestPlatform {
    double x,y,z, cx,top,cz;
    bool supports(Destination p) const {
        // Inscribed circle of a whole 4 m tile, independent of rotation.
        double dx=p.x/4294967296.0-cx,dz=p.z/4294967296.0-cz;
        return dx*dx+dz*dz<=1.95*1.95;
    }
};
inline const ChestPlatform* PlatformForChest(Destination chest) {
    static constexpr ChestPlatform platforms[]={
#include "chest_platforms.inc"
    };
    for(const auto& tile:platforms)
        if(std::abs(chest.x/4294967296.0-tile.x)<0.02 &&
           std::abs(chest.y/4294967296.0-tile.y)<0.02 &&
           std::abs(chest.z/4294967296.0-tile.z)<0.02)return &tile;
    return nullptr;
}
// Journal objectives with a dig instruction and a unique matching scene
// chest trigger. Match all three axes so a tower floor cannot qualify.
inline bool DigSite(Destination chest) {
    constexpr double m=4294967296.;
    static constexpr double sites[][3]={
        {3483.489,951.022,4395.538}, // Glennwood's End
        {3179.883,832.766,2047.562}, // Woodgard
        {3564.369,879.436,3489.292}, // Cade Hawthorn's camp
        {7549.735,1656.101,5509.403}, // office balcony
        {5127.368,814.302,4242.873}, // Imperial Gardens
        {8712.493,845.824,2201.284}, // oasis
    };
    for(const auto& site:sites)
        if(std::abs(chest.x/m-site[0])<0.02 && std::abs(chest.y/m-site[1])<0.02 &&
           std::abs(chest.z/m-site[2])<0.02) return true;
    return false;
}

// Only after normal placement fails. Require continuous cover over the
// container and support across the player's footprint on the same surface.
template<class Probe>
Surface DigSiteLanding(Destination chest,Destination& best,double& away,Probe probe) {
    constexpr int64_t m=4294967296LL;
    if(!DigSite(chest))return Surface::invalid;
    auto cover=chest;
    auto result=probe(cover);
    if(result!=Surface::ready)return result;
    if(cover.y<=chest.y+m/2 || cover.y>chest.y+3*m)return Surface::invalid;
    for(double radius:{1.6,0.0}) {
        for(int i=0;i<(radius?8:1);++i) {
            const double angle=i*0.78539816339744831;
            auto point=chest;
            point.x+=int64_t(radius*std::cos(angle)*m);
            point.z+=int64_t(radius*std::sin(angle)*m);
            result=probe(point);
            if(result==Surface::loading)return result;
            if(result!=Surface::ready || std::abs(point.y-cover.y)>m/2 || point.y<=chest.y+m/2)continue;
            bool stable=true;
            for(int j=0;j<4;++j) {
                auto edge=point;
                (j<2?edge.x:edge.z)+=(j%2?1:-1)*m*2/5;
                result=probe(edge);
                if(result==Surface::loading)return result;
                if(result!=Surface::ready || std::abs(edge.y-point.y)>m*3/8){stable=false;break;}
            }
            if(stable){best=point;away=radius;return Surface::ready;}
        }
    }
    return Surface::invalid;
}
// Chest positions are at their bases. Search close to that plane, even on
// stacked floors. A voxel ray can't see the chest itself, so leave room for
// the container and character, and sample the approach and both shoulders.
template<class Probe>
Surface ChestLanding(Destination chest,Destination& best,double& away,Probe probe) {
    constexpr int64_t m=4294967296LL;
    double score=1e9;
    bool found=false;
    for(double radius:{1.6,1.95,2.35,2.8}) {
        if(score<=radius)break;
        for(int i=0;i<16;++i) {
            const double angle=i*0.39269908169872415;
            const double dx=std::cos(angle),dz=std::sin(angle);
            auto offset=[&](double forward,double side) {
                return Destination{chest.x+int64_t((forward*dx-side*dz)*m),chest.y,
                                   chest.z+int64_t((forward*dz+side*dx)*m)};
            };
            auto point=offset(radius,0);
            auto result=probe(point);
            if(result==Surface::loading)return result;
            if(result!=Surface::ready||point.y<chest.y-m||point.y>chest.y+m/2)continue;
            double cost=radius+3*std::abs(double(point.y-chest.y)/m);
            if(cost>=score)continue;
            bool clear=true;
            for(auto sample:{offset(radius-0.4,0),offset(radius+0.4,0),
                             offset(radius,0.4),offset(radius,-0.4),offset(0.9,0)}) {
                result=probe(sample);
                if(result==Surface::loading)return result;
                if(result!=Surface::ready||std::abs(sample.y-point.y)>m*3/8){clear=false;break;}
            }
            if(!clear)continue;
            best=point;away=radius;score=cost;found=true;
            if(cost<=radius+0.02)return Surface::ready;
        }
    }
    return found?Surface::ready:Surface::invalid;
}
}
