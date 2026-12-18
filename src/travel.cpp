#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_RAND_S
#include "kiln_controls.h"
#include <span>
#include "travel.h"
#include "protocol.h"
#include "terrain.h"
#include "chest_landing.h"
#include "terrain_probe.h"
#include "arrival.h"
#include "altitude.h"
#include "settings.h"
#include "history.h"
#include "protection.h"
#include "identity.h"
#include "native_signatures.h"
#include "direct_signatures.h"
#include "layout_table.h"
#include <atomic>
#include <mutex>
#include <string_view>
#include <cstdio>
#include <cstdlib>

namespace teleport::travel {
#ifdef MAP_TELEPORT_TEST
uint64_t TestClock();
#define GetTickCount64 TestClock
#endif
namespace {
template<class T> T& at(void* p,size_t offset) {return *reinterpret_cast<T*>(static_cast<uint8_t*>(p)+offset);}
using Next=bool(*)(void*,void*,size_t);
using Entity=uint32_t*(*)(void*,uint32_t*);
using Dirty=void(*)(void*,uint64_t,uint64_t,uint64_t,uint16_t,uint8_t);
using Receive=void(*)(void*);
using GroundQuery=void*(*)(void*,void*,void*);
GroundQuery groundQuery{};
using SetBounds=void(*)(void*,void*);
using Append=uint8_t*(*)(uint8_t*,void*,uint8_t,uint64_t*,uint32_t,uint32_t,uint32_t,uint64_t,uint64_t*);
Next playerFirst{},playerMore{},applyFirst{},applyMore{};
SetBounds setBounds{};
Settings settings{};
History history;
std::atomic<uint64_t> localAccount{};
std::atomic<uint32_t> localEntity{};
WorldBounds bounds{};
bool boundsKnown=false;
Entity entityOf{}; Dirty dirty{}; TerrainRay ray{}; Receive receive{}; Append append{};
std::atomic<void*> client{};
std::atomic<void*> server{};
std::atomic<bool> hostAnswered{},hostPins{},hostLevels{},hostBeside{},hostClose{};
std::atomic<bool> paused{false},faulted{false};
std::mutex lock;
enum class Stage { none, resolving, injecting, armed, applying, cancelling, journey };
struct Pending {
    Stage stage{}; uint32_t entity{}; uint64_t account{},nonce{},expires{};
    void* storage{}; Destination target{};
    bool deluxe{};
    Journey trip{};bool journaled{},clientReady{},clientRestored{},recovery{};
    uint64_t retryAfter{};
    uint64_t armedAt{};bool applied{}; // when the game accepted the cast; whether its Teleport arrived
    int64_t groundY{},groundX{},groundZ{};bool groundRead{},groundLogged{},pitChecked{};uint64_t pitSince{}; // ground confirmation, see Ground()
    int64_t pinX{},pinY{},pinZ{}; // a map pin (pinY 0: none) or a level's spot; Ground() looks for the floor near it first
    Level level{}; // a dungeon map's level: the floor is searched in this band instead of round pinY
    uint8_t transform[56]{};bool haveTransform=false;
};
Pending requests[16]{};
Result results[16]{};
Status remoteStatus{};
uint64_t remoteAccount{};
uint64_t completedRemote[16]{};unsigned completedCursor=0;
void* predictedStorage{};uint32_t predictedEntity{};unsigned predictionAck{};
uint64_t predictedLandingSince{};
struct World {void* storage{};void* terrain{};uint64_t seen{};uint8_t realm{};};
World hostWorld{};
World terrainSources[16]{};
// Separate from authoritative teleport state: native material queries also
// expose client-world terrain on dedicated-server clients. Only a matching,
// recently observed registry may use these samples.
World probeTerrainSources[16]{};
struct Injection {void* input{};void* control{};void* command{};void* storage{};uint32_t entity{},consumed{};uint8_t saved[12]{};uint8_t refusal{},mode{};};
thread_local Injection injection;
using QueueCommand=void*(*)(void*,void*,uint8_t,uint32_t,uint32_t);
using NotifyTeleport=bool(*)(void*,uint32_t,uint32_t);
QueueCommand queueCommand{};NotifyTeleport notifyTeleport{};
struct Application {void* position{};void* storage{};uint32_t entity{};uint64_t nonce{};Destination destination{};};
thread_local Application application;
void Record(const Pending& p,Outcome outcome) {
    for(auto& result:results)if(result.entity==p.entity){result={p.entity,p.nonce,p.target,outcome,p.account};return;}
    for(auto& result:results)if(!result.entity){result={p.entity,p.nonce,p.target,outcome,p.account};return;}
}
void Log(const char* s) {greeneye::Host()->log(s);}
void* Storage(void* ctx) {return at<void*>(at<void*>(ctx,0),0x30);}
bool Authority(void* ctx) {return at<uint8_t>(at<void*>(ctx,0),0xa1)==0;}
uint32_t Id(void* ctx) {uint32_t result=0;return *entityOf(ctx,&result);}
void Mark(void* wrapper) {
    if(auto tracker=at<void*>(wrapper,0x28))
        dirty(tracker,at<uint64_t>(wrapper,8),at<uint64_t>(wrapper,16),at<uint64_t>(wrapper,24),at<uint16_t>(wrapper,32),at<uint8_t>(wrapper,34));
}
uint32_t SenderEntity(uint64_t account) {
    auto s=static_cast<uint8_t*>(server.load());if(!account)return 0;
    if(account==localAccount.load())return localEntity.load();
    for(int i=0;s&&i<16;++i) {
        auto slot=s+0x1e0+i*0x148;
        if(at<uint32_t>(slot,0)&&at<uint64_t>(slot,0x48)==account) return at<uint32_t>(slot,0x18);
    }
    return 0;
}
uint64_t AccountOf(uint32_t id) {
    if(id==localEntity.load()&&localAccount.load())return localAccount.load();
    auto s=static_cast<uint8_t*>(server.load());
    for(int i=0;s&&i<16;++i){auto slot=s+0x1e0+i*0x148;if(at<uint32_t>(slot,0)&&at<uint32_t>(slot,0x18)==id)return at<uint64_t>(slot,0x48);}
    return 0;
}
bool Remote(const Pending& p){return p.account&&p.account!=localAccount.load();}
NoticePhase PhaseOf(Outcome o) {
    return o==Outcome::arrived?NoticePhase::complete:o==Outcome::pending?NoticePhase::waiting:o==Outcome::cancelled?NoticePhase::cancelled:NoticePhase::failed;
}
Status Describe(const Pending& p) {
    Status status{p.nonce};
    if(p.journaled||p.recovery) {
        status.protection=true;status.ground=p.journaled?p.trip.ground:p.target;status.scenario=p.trip.scenario;
        status.phase=NoticePhase(unsigned(p.trip.phase));
        if(p.trip.phase==Phase::complete)status.phase=NoticePhase::complete;
        if(p.trip.phase==Phase::countdown)status.countdown=p.trip.countdown(GetTickCount64());
        if(status.phase==NoticePhase::countdown&&!status.countdown)status.countdown=1;
    }
    return status;
}
void Recover(Pending& p) {
    if(p.journaled){p.trip.recover();p.stage=Stage::journey;p.retryAfter=GetTickCount64()+1000;p.expires=GetTickCount64()+30000;}
    else{Record(p,Outcome::failed);p={};}
}
double Metres(int64_t v){return double(v)/4294967296.;}
// Decided once per request: look 4, 6 and 8 m around the target; when it is the floor of a
// narrow pit, move the target to the rim (see PitRim). Ring rays start 64 m above the floor,
// enough to tell a rim 20 m up and far fewer cells to load than a ray from the sky; one that
// starts inside solid ground counts as 64 m higher. Ring cells get eight seconds to load,
// then a missing one counts as unknown. False while ring cells are still loading.
bool Opening(Pending& p,Destination first,Destination& target) {
    if(p.pitChecked)return true;
    constexpr int64_t metre=4294967296LL;
    auto now=GetTickCount64();if(!p.pitSince)p.pitSince=now;
    bool patient=now-p.pitSince<8000;
    double start=Metres(target.y+64*metre);
    for(double radius:{4.0,6.0,8.0}) {
        Destination ring[8];int64_t heights[8]{};bool valid[8]{};
        for(size_t i=0;i<8;++i) {
            double angle=double(i)*0.78539816339744831;
            ring[i]=first;ring[i].x+=int64_t(radius*std::cos(angle)*4294967296.0);ring[i].z+=int64_t(radius*std::sin(angle)*4294967296.0);
            int64_t top=0;auto surface=TopSurface(ray,hostWorld.terrain,hostWorld.realm,ring[i],nullptr,&top,start);
            if(surface==Surface::loading){if(patient)return false;continue;}
            if(surface==Surface::ready&&ring[i].y>=top-metre){ring[i].y=top;valid[i]=true;}
            else valid[i]=surface==Surface::ready&&PlausibleGround(boundsKnown,bounds,ring[i],0);
            heights[i]=ring[i].y;
        }
        auto best=PitRim(target.y,heights,valid,8);
        if(best<0)continue;
        char line[200];sprintf_s(line,"Map Teleport: target is the floor of a pit (%.1f m, ground around it %.1f m within %.0f m); landing on the rim at %.1f, %.1f",
            Metres(target.y),Metres(ring[best].y),radius,Metres(ring[best].x),Metres(ring[best].z));
        Log(line);
        target=ring[best];p.pitChecked=true;return true;
    }
    p.pitChecked=true;return true;
}
// The floor in one column: rays from FloorStarts down, the first surface FloorFits accepts (round a
// pin: 7.5 m under to 3 m over it; in a level: inside its band).
Surface PinColumn(const Pending& p,Destination& at,const char** reason,const ChestPlatform* platform=nullptr,bool cover=false) {
    constexpr int64_t metre=4294967296LL;
    double starts[24];int n=FloorStarts(p.pinY,p.level,starts);
    int64_t low=p.level.low,high=p.level.high;
    if(cover){starts[0]=Metres(high)+2.5;n=1;}
    for(int i=0;i<n;++i) {
        auto probe=at;int64_t top=0;
        auto surface=TopSurface(ray,hostWorld.terrain,hostWorld.realm,probe,reason,&top,starts[i]);
        if(surface==Surface::loading)return surface;
        if(surface!=Surface::ready)continue;
        // A voxel ray passes through a placed boardwalk. Use its known top
        // only over its footprint and only with a complete, clear ray.
        if(platform&&platform->supports(probe))
            probe.y=std::max(probe.y,int64_t(platform->top*metre));
        if(p.level ? !FloorFits(low,high,top,probe.y) : !PinFloorFits(p.pinY,top,probe.y))continue;
        if(boundsKnown&&!PlausibleGround(true,bounds,probe,0))continue;
        at=probe;return Surface::ready;
    }
    return Surface::invalid;
}
// One ray on a voxel seam can miss the ground under part of the player.
// Verify the footprint from the same clear height, then spawn slightly
// above its highest contact. Explicit dungeon bands and chests have their
// own placement rules.
Surface SupportedPin(const Pending& p,Destination& at,const char** reason) {
    auto result=PinColumn(p,at,reason);
    if(result!=Surface::ready||p.level)return result;
    constexpr int64_t m=4294967296LL;
    int64_t highest=at.y,lowest=at.y;
    for(int i=0;i<4;++i) {
        auto edge=at;
        (i<2?edge.x:edge.z)+=(i%2?1:-1)*m*2/5;
        result=TopSurface(ray,hostWorld.terrain,hostWorld.realm,edge,reason,nullptr,Metres(at.y)+2.5);
        if(result!=Surface::ready)return result;
        highest=std::max(highest,edge.y);lowest=std::min(lowest,edge.y);
        if(highest-lowest>m/4)return Surface::invalid;
    }
    at.y=highest+m/4;
    return PlausibleGround(boundsKnown,bounds,at,0)?Surface::ready:Surface::invalid;
}
// A map pin's floor, or a floor in a dungeon map's level. The spot's own column first; a pin inside
// rock (a fossil in a cave wall, an ore vein) or a spot on a wall has no open floor over it, so then
// rings 2 to 9 m around it, eight points each: the nearest ring with a floor, and on it the floor
// nearest the pin's height (a level: its top). Always searched from the spot itself (p.pinX/pinZ),
// so the second reading repeats the first. Read twice, like Ground(). Invalid means no usable floor;
// cancel the request instead of falling back to an unchecked surface.
Surface PinFloor(Pending& p,Destination& target,const char** reason) {
    constexpr int64_t metre=4294967296LL;
    // beside a teleport pad: aim at the pad's own height (the band's top is 3 m over it), never on it
    const int64_t aim=p.level.beside?p.level.high-3*metre:p.level?p.level.low+(p.level.high-p.level.low)/2:p.pinY;
    Destination spot{p.pinX,aim,p.pinZ},best{};bool found=false;double away=0;
    Surface surface=Surface::invalid;
    if(p.level.close) {
        const auto* platform=PlatformForChest(spot);
        surface=ChestLanding(spot,best,away,[&](Destination& point){return PinColumn(p,point,reason,platform);});
        if(surface==Surface::invalid) {
            surface=DigSiteLanding(spot,best,away,[&](Destination& point){return PinColumn(p,point,reason,nullptr,true);});
            if(surface==Surface::ready&&!p.groundRead)Log("Map Teleport: verified ground over buried chest");
        }
        if(surface==Surface::ready&&platform&&platform->supports(best)&&!p.groundRead)
            Log("Map Teleport: chest landing over a mapped boardwalk");
        if(surface==Surface::loading){p.groundRead=false;return surface;}
        found=surface==Surface::ready;
    } else if(!p.level.beside) {
        auto here=spot;surface=SupportedPin(p,here,reason);
        if(surface==Surface::loading){p.groundRead=false;return surface;}
        if(surface==Surface::ready){best=here;found=true;}
    }
    // Ordinary pins and pads retain the wider search.
    static constexpr double kRings[]={2.0,3.5,5.0,7.0,9.0},kBesideRings[]={3.0,4.0,5.0,7.0,9.0};
    std::span<const double> rings=p.level.beside?std::span<const double>(kBesideRings):std::span<const double>(kRings);
    for(double radius:rings) {
        if(found||p.level.close)break;
        for(size_t i=0;i<8;++i) {
            double angle=double(i)*0.78539816339744831;
            auto point=spot;point.x+=int64_t(radius*std::cos(angle)*4294967296.0);point.z+=int64_t(radius*std::sin(angle)*4294967296.0);
            surface=SupportedPin(p,point,reason);
            if(surface==Surface::loading){p.groundRead=false;return surface;}
            if(surface!=Surface::ready)continue;
            auto off=[&](const Destination& d){return d.y>aim?d.y-aim:aim-d.y;};
            if(!found||off(point)<off(best)){best=point;found=true;away=radius;}
        }
    }
    if(!found) {
        {   // what the spot's own column holds, ray by ray (start: hit, or why none), for a failed search
            char rays[480];int used=sprintf_s(rays,"Map Teleport: rays at the spot:");
            double starts[24];int n=FloorStarts(p.pinY,p.level,starts);
            for(int i=0;i<n&&used>0&&used<int(sizeof rays)-40;++i) {
                auto probe=spot;int64_t top=0;const char* why=nullptr;
                auto got=TopSurface(ray,hostWorld.terrain,hostWorld.realm,probe,&why,&top,starts[i]);
                int add=got==Surface::ready?sprintf_s(rays+used,sizeof rays-used," %.1f->%.1f",starts[i],Metres(probe.y)):
                                             sprintf_s(rays+used,sizeof rays-used," %.1f->none",starts[i]);
                if(add<=0)break;used+=add;
            }
            Log(rays);
        }
        char line[200];
        // From a dungeon map the top surface is the roof of the dungeon or a drop beside it (a teleport there
        // killed the player, 2026-11-25): the request is cancelled instead.
        if(p.level.close)sprintf_s(line,"Map Teleport: no supported landing beside chest at %.1f m; teleport cancelled",Metres(aim));
        else if(p.level)sprintf_s(line,"Map Teleport: no open floor in the dungeon level (%.1f to %.1f m, within 9 m); teleport cancelled",Metres(p.level.low),Metres(p.level.high));
        else sprintf_s(line,"Map Teleport: no open floor near the map pin (%.1f m, within 9 m); teleport cancelled",Metres(p.pinY));
        Log(line);
        p.groundRead=false;return Surface::invalid;
    }
    if(p.level.close||!p.level) {
        if(best.x!=p.groundX||best.z!=p.groundZ)p.groundRead=false;
        p.groundX=best.x;p.groundZ=best.z;
    }
    target=best;
    if(!p.groundRead||!SameGround(p.groundY,target.y)){p.groundRead=true;p.groundY=target.y;return Surface::checking;}
    if(!p.groundLogged) {
        char line[200];
        if(p.level.beside)sprintf_s(line,"Map Teleport: pin to land beside at %.1f m (a pad, chest or trap); landing on the floor at %.1f m, %.2f m from it",Metres(aim),Metres(target.y),away);
        else if(p.level)sprintf_s(line,"Map Teleport: dungeon level %.1f to %.1f m; landing on the floor at %.1f m, %.0f m from the spot",Metres(p.level.low),Metres(p.level.high),Metres(target.y),away);
        else sprintf_s(line,"Map Teleport: map pin at %.1f m; landing on the floor at %.1f m, %.0f m from the pin",Metres(p.pinY),Metres(target.y),away);
        Log(line);p.groundLogged=true;
    }
    return Surface::ready;
}
// The ground under p.target, checked twice before use. A hit above the world limit or at
// the ray's start is cast again from four metres under the limit; landing above the limit
// would send the player to their altar. Readings must agree on two consecutive ticks, so a
// value read the moment terrain cells finish loading is never used on its own.
Surface Ground(Pending& p,Destination& target,const char** reason=nullptr) {
    if(p.pinY||p.level){
        auto surface=PinFloor(p,target,reason);
        if(reason&&surface==Surface::invalid)*reason=p.level.close?"no supported landing beside chest":
            p.level?"no open floor in the dungeon level":"no supported ground near the pin";
        return surface;
    }
    int64_t top=0;auto first=target;
    auto surface=TopSurface(ray,hostWorld.terrain,hostWorld.realm,target,reason,&top);
    if(surface==Surface::ready&&!PlausibleGround(boundsKnown,bounds,target,top)) {
        int64_t from=boundsKnown?bounds.maximum.y-4*4294967296LL:top-2*4294967296LL;
        auto suspect=target;target=first;int64_t again=0;
        surface=TopSurface(ray,hostWorld.terrain,hostWorld.realm,target,reason,&again,Metres(from));
        bool fixed=surface==Surface::ready&&PlausibleGround(boundsKnown,bounds,target,again);
        if(!p.groundLogged) {
            char line[256];sprintf_s(line,"Map Teleport: ground at %.1f m is above the world limit (%s%.1f m) or at the ray start (%.1f m); recheck from %.1f m %s %.1f m",
                Metres(suspect.y),boundsKnown?"":"unknown, ",boundsKnown?Metres(bounds.maximum.y):0.,Metres(top),Metres(again),fixed?"found ground at":"found nothing usable; last",Metres(target.y));
            Log(line);p.groundLogged=true;
        }
        if(!fixed)surface=Surface::loading; // try again next tick until the request expires
    }
    if(surface!=Surface::ready){p.groundRead=false;return surface;}
    if(!Opening(p,first,target)){p.groundRead=false;return Surface::loading;}
    if(!p.groundRead||!SameGround(p.groundY,target.y)){p.groundRead=true;p.groundY=target.y;return Surface::checking;}
    return surface;
}
bool Retire(Pending& p) {
    if((p.journaled||p.recovery)&&!protection::Disable(p.storage,p.entity))return false;
    Record(p,Outcome::failed);p={};return true;
}
bool Queue(uint32_t entity,uint64_t account,Request request) {
    if(paused||faulted||!entity||entity>16)return false;
    std::lock_guard guard(lock);
    if(settings.prank&&(!account||!history.ready()))return false;
    uint64_t now=GetTickCount64();
    for(auto& p:requests) {
        if(p.stage!=Stage::none&&p.entity==entity)return false;
    }
    for(auto& p:requests) {
        if(p.stage==Stage::none) {
            p={Stage::resolving,entity,account,request.nonce,now+30000,nullptr,request.position,settings.deluxe};
            p.pinY=request.position.y>0?request.position.y:0;p.pinX=request.position.x;p.pinZ=request.position.z;
            p.level=request.level?request.level:Level{};if(p.level)p.pinY=0;
            if(auto visit=history.find(account);visit&&!visit->complete){p.recovery=true;p.target=visit->ground;p.pinY=0;p.level={};}
            Record(p,Outcome::pending);return true;
        }
    }
    return false;
}
// Called before the first iterator call, even when the world has no Teleport component.
// The iterator owns a registry, not the enclosing ECS world. Its native
// terrain getter reads +0x478; the enclosing world's +0xe16238 getter must
// never be applied to this registry pointer.
void ObserveWorld(void* ctx,void* descriptors) {
    (void)descriptors;
    if(!Authority(ctx))return;
    auto realm=at<uint8_t>(at<void*>(ctx,0),0xbb);
    std::lock_guard guard(lock);
    auto storage=Storage(ctx);
    void* terrain=storage?at<void*>(storage,0x478):nullptr;
    if(terrain&&(!at<void*>(terrain,0x1bf8)||at<uint64_t>(terrain,0x1c00)>256||realm>=at<uint64_t>(terrain,0x1c00)))terrain=nullptr;
    if(terrain&&hostWorld.terrain!=terrain)Log("Map Teleport: registry supplied terrain resource");
    for(auto& p:requests)if(p.stage!=Stage::none) {
        if(p.storage&&p.storage!=storage)Retire(p);
        else if(p.account&&SenderEntity(p.account)!=p.entity) {
            if(p.stage==Stage::armed||p.stage==Stage::cancelling){p.stage=Stage::cancelling;if(p.journaled)protection::Disable(p.storage,p.entity);}
            else Retire(p);
        }
    }
    hostWorld={storage,terrain,GetTickCount64(),realm};
}
void CaptureTerrain(void* descriptors) {
    auto ctx=at<void*>(descriptors,0);if(!Authority(ctx))return;
    World source{Storage(ctx),at<void*>(descriptors,0xf8),GetTickCount64(),at<uint8_t>(at<void*>(ctx,0),0xbb)};
    if(!source.terrain)return;
    std::lock_guard guard(lock);
    for(auto& saved:terrainSources)if(saved.storage==source.storage&&saved.realm==source.realm){saved=source;return;}
    for(size_t i=0;i<std::size(terrainSources);++i){auto& saved=terrainSources[i];if(!saved.storage||source.seen-saved.seen>=2000){bool fresh=!saved.storage&&source.storage;saved=source;if(fresh){char text[96];sprintf_s(text,"Map Teleport: terrain source %zu registered",i);Log(text);}return;}}
}
void CaptureProbeTerrain(void* descriptors) {
    if(!descriptors)return;
    auto ctx=at<void*>(descriptors,0);if(!ctx||!at<void*>(ctx,0))return;
    World source{Storage(ctx),at<void*>(descriptors,0xf8),GetTickCount64(),at<uint8_t>(at<void*>(ctx,0),0xbb)};
    if(!source.storage||!source.terrain)return;
    std::lock_guard guard(lock);
    for(auto& saved:probeTerrainSources)if(saved.storage==source.storage&&saved.realm==source.realm){saved=source;return;}
    for(auto& saved:probeTerrainSources)if(!saved.storage||source.seen-saved.seen>2000){saved=source;return;}
}
void SafeCaptureTerrain(void* descriptors) {
    __try{CaptureProbeTerrain(descriptors);CaptureTerrain(descriptors);}__except(EXCEPTION_EXECUTE_HANDLER){Log("Map Teleport: terrain capture unavailable");}
}
void* GroundHook(void* result,void* material,void* descriptors) {
    greeneye::Lease lease;if(lease)SafeCaptureTerrain(descriptors);
    return groundQuery(result,material,descriptors);
}
// The native travel gate (also used by fast travel) answers 1 = travel disabled in this area
// (mode byte not 0/1), 2 = falling, 4 = under water. Map teleport goes anyway, so the game's
// own action, animation included, runs as usual. Only the action this mod injected is affected.
using Gate=uint8_t*(*)(uint8_t*,char,uint64_t);Gate gate{};
uint8_t* GateHook(uint8_t* out,char mode,uint64_t flags) {
    greeneye::Lease lease;auto result=gate(out,mode,flags);
    if(lease&&injection.input&&*result){injection.refusal=*result;injection.mode=uint8_t(mode);*result=0;}
    return result;
}
void FinishInjection() {
    auto saved=injection;injection={};if(!saved.input)return;
    bool taken=at<uint32_t>(saved.control,0x54)!=saved.consumed; // the game consumed the injected action
    // Restore the real input and its consumed version before processing the next player.
    // This prevents the temporary action from replaying an older network input next frame.
    memcpy(static_cast<uint8_t*>(saved.input)+0x174,saved.saved,12);
    at<uint32_t>(saved.control,0x54)=saved.consumed;
    bool accepted=at<uint32_t>(saved.command,8)==0x1cc90f15;
    std::lock_guard guard(lock);
    for(auto& p:requests)if(p.entity==saved.entity&&p.storage==saved.storage&&p.stage==Stage::injecting) {
        if(accepted){p.stage=Stage::armed;p.armedAt=GetTickCount64();}else Recover(p);
        p.expires=GetTickCount64()+30000;
        if(saved.refusal) {
            std::string why;
            for(auto [bit,text]:{std::pair{1,"travel disabled here"},{2,"falling"},{4,"under water"}})if(saved.refusal&bit)why+=(why.empty()?"":", ")+std::string(text);
            char line[200];sprintf_s(line,"Map Teleport: game travel gate refused (%s; area mode %u); teleporting anyway",why.c_str(),unsigned(saved.mode));
            Log(line);
        }
        Log(accepted?"Map Teleport: native travel action accepted":taken?"Map Teleport: native travel action rejected after it was taken; no movement requested":
            "Map Teleport: native travel action not taken (character busy); no movement requested");
    }
}
void Player(void* ctx,void* descriptors) {
    if(faulted)return;
    auto id=Id(ctx);auto storage=Storage(ctx);uint64_t now=GetTickCount64();
    std::lock_guard guard(lock);
    if(!Authority(ctx)) {
        if(id!=localEntity.load())return;
        Status prediction=remoteStatus;Pending* localTrip=nullptr;
        for(auto& p:requests)if(p.stage!=Stage::none&&p.entity==id&&p.account==localAccount.load()&&p.journaled){localTrip=&p;prediction=Describe(p);break;}
        if(predictedStorage&&(predictedStorage!=storage||predictedEntity!=id)) {
            if(!protection::Disable(predictedStorage,predictedEntity))return;
            predictedStorage=nullptr;predictionAck=0;
        }
        if(prediction.protection&&!Finished(prediction)) {
            if(predictionAck==2&&prediction.phase==NoticePhase::restoring)return;
            if(!protection::Enable(storage,id))return;
            predictedStorage=storage;predictedEntity=id;
            if(prediction.phase==NoticePhase::returning||prediction.phase==NoticePhase::restoring)
                protection::RestoreGlider(storage,id);
            if(protection::Observed(storage,id)){predictionAck=1;if(localTrip)localTrip->clientReady=true;}
            if(prediction.phase!=NoticePhase::restoring)predictedLandingSince=0;
            if(prediction.phase==NoticePhase::restoring) {
                bool landedNear=protection::Grounded(storage,id);
                if(!landedNear)predictedLandingSince=0;
                else if(!predictedLandingSince)predictedLandingSince=now;
                else if(now-predictedLandingSince>=2000&&protection::Disable(storage,id)){predictedStorage=nullptr;predictionAck=2;if(localTrip)localTrip->clientRestored=true;}
            }
        }
        return;
    }
    if(hostWorld.storage&&hostWorld.storage!=storage) {
        for(auto& p:requests)if(p.stage!=Stage::none)Retire(p);
        hostWorld.terrain=nullptr;
    }
    hostWorld.storage=storage;hostWorld.seen=now;
    // Pending journal records survive disconnection, character changes and restarts.
    // Re-resolve their ground height in the currently loaded world before moving.
    auto account=AccountOf(id);bool active=false;
    for(auto& p:requests)if(p.stage!=Stage::none&&p.entity==id)active=true;
    auto visit=account?history.find(account):nullptr;
    if(!active&&visit&&!visit->complete)for(auto& p:requests)if(p.stage==Stage::none) {
        p={Stage::resolving,id,account,now,now+30000,storage,visit->ground,false};p.recovery=true;Record(p,Outcome::pending);break;
    }
    for(auto& p:requests) {
        if(p.stage==Stage::none||p.entity!=id)continue;
        if(p.storage&&p.storage!=storage){Retire(p);continue;}
        if(p.account&&SenderEntity(p.account)!=id) {
            Record(p,Outcome::failed);
            if(p.stage==Stage::armed||p.stage==Stage::cancelling){p.stage=Stage::cancelling;if(p.journaled)protection::Disable(p.storage,p.entity);}
            else Retire(p);
            continue;
        }
        // The cast takes about four seconds before the game applies its Teleport. Jumping or
        // dodging out of the cast cancels it, and no Teleport ever arrives: let the player go after
        // seven seconds, leaving a slow cast (a busy server) almost three seconds to spare.
        if((p.stage==Stage::armed||p.stage==Stage::cancelling)&&!p.journaled&&!p.applied&&p.armedAt&&now-p.armedAt>=7000) {
            Log("Map Teleport: cast interrupted before the teleport; request dropped");
            if(p.stage==Stage::armed)Record(p,Outcome::cancelled);
            p={};continue;
        }
        if((p.journaled&&p.stage==Stage::journey)||p.recovery)p.expires=now+30000;
        if(p.expires<=now) {
            Record(p,Outcome::failed);
            // Retain ownership of an emitted native action until Apply can
            // cancel it. Forgetting it here would let it execute unmodified.
            if(p.stage==Stage::resolving)Recover(p);else p.stage=Stage::cancelling;
            continue;
        }
        if(p.stage!=Stage::resolving&&p.stage!=Stage::journey)continue;
        p.storage=storage;
        if(p.recovery&&!protection::Enable(storage,id))continue;
        bool wantsPrank=p.recovery||(settings.prank&&p.account&&history.ready()&&!history.find(p.account));
        if(p.stage==Stage::resolving&&wantsPrank&&!p.journaled) {
            Destination ground=p.target,high{};
            const char* terrainReason=nullptr;
            auto surface=Ground(p,ground,&terrainReason);
            if(surface==Surface::checking)continue;
            if(surface==Surface::loading){
                if(now>=p.retryAfter){Log(hostWorld.terrain?"Map Teleport: prank preparation waiting for terrain cells":"Map Teleport: prank preparation waiting for terrain resource");p.retryAfter=now+5000;}
                continue;
            }
            if(surface!=Surface::ready){
                if(now>=p.retryAfter){char message[256];sprintf_s(message,"Map Teleport: terrain preflight blocked: %s; realm=%u destination=%.3f,%.3f,%.3f",terrainReason,unsigned(hostWorld.realm),double(ground.x)/4294967296.,double(ground.y)/4294967296.,double(ground.z)/4294967296.);Log(message);p.retryAfter=now+5000;}
                if(!p.recovery){Record(p,Outcome::failed);p={};}continue;
            }
            if(!p.recovery&&(!boundsKnown||!HighDestination(bounds,ground,high))){Log("Map Teleport: prank cancelled; scene bounds unavailable or destination outside bounds");Record(p,Outcome::failed);p={};continue;}
            if(!p.recovery&&!history.begin(p.account,ground)){Record(p,Outcome::failed);p={};continue;}
            p.journaled=true;p.trip.ground=ground;p.trip.high=high;p.trip.mode=TravelMode::prank;p.trip.protectedFall=true;
            unsigned choice=0;if(rand_s(&choice)!=0)choice=unsigned(now^(p.account>>16)^p.nonce);
            p.trip.scenario=settings.testScenario>=0?unsigned(settings.testScenario):choice%3;p.stage=Stage::journey;
        }
        if(p.journaled) {
            if(!protection::Enable(storage,id)||!protection::Observed(storage,id))continue;
            if(p.trip.phase==Phase::idle) {
                if(Remote(p)&&!p.clientReady)continue;
                p.trip.begin(TravelMode::prank,p.trip.scenario,now,p.trip.ground,p.trip.high,true);
                if(p.recovery)p.trip.recover();
            }
            if(p.recovery||p.trip.phase==Phase::returning||p.trip.phase==Phase::restoring)
                protection::RestoreGlider(storage,id);
            if(p.trip.phase==Phase::restoring) {
                if(now-p.trip.since<2000||!protection::Grounded(storage,id))continue;
                if((Remote(p)||predictedStorage)&&!p.clientRestored)continue;
                if(!protection::Disable(storage,id))continue;
                if(!history.finish(p.account))continue;
                p.trip.restored();Record(p,Outcome::arrived);p={};continue;
            }
            p.trip.tick(now);
            if(!p.trip.needsTravel()||now<p.retryAfter)continue;
            p.target=p.trip.destination();
        }
        if(p.journaled&&p.trip.phase==Phase::returning&&p.haveTransform) {
            // Native teleport events queue a Teleport component directly (270650).
            // Keep the exact native orientation/scale from the outbound hop;
            // only change its absolute position. Native Apply still performs
            // movement, replication, velocity reset and arrival confirmation.
            auto queue=at<void*>(at<void*>(ctx,0),8);
            if(!queue){p.retryAfter=now+1000;continue;}
            if(!notifyTeleport(queue,id,id)){p.retryAfter=now+1000;continue;}
            auto command=queueCommand(queue,static_cast<uint8_t*>(queue)+0x10,3,0xbc,id);
            if(!command){p.retryAfter=now+1000;continue;}
            at<uint32_t>(command,0xc)=0x23384d40;
            at<uint16_t>(command,0x4c)=0x50;
            memcpy(static_cast<uint8_t*>(command)+0x6c,p.transform,sizeof p.transform);
            memcpy(static_cast<uint8_t*>(command)+0x6c,&p.target,sizeof p.target);
            p.stage=Stage::armed;p.expires=now+30000;
            Log("Map Teleport: protected return queued directly without spell channel");
            continue;
        }
        // Read/write accesses from the verified player-system descriptor layout.
        void* input=at<void*>(descriptors,0x80);
        void* control=at<void*>(descriptors,0x2f8);
        void* command=at<void*>(descriptors,0xe8);
        if(!input||!control||!command){Recover(p);continue;}
        // Respect an already queued native travel request.
        if(at<uint32_t>(input,0x17c)!=at<uint32_t>(control,0x54)) {if(!p.journaled){Record(p,Outcome::failed);p={};}continue;}
        injection={input,control,command,storage,id,at<uint32_t>(control,0x54),{}};
        memcpy(injection.saved,static_cast<uint8_t*>(input)+0x174,12);
        at<uint32_t>(input,0x174)=id; // valid entity target; final position supplied at native apply
        // TeleporterType::Normal selects the native spell-effect asset; None
        // starts the actor animation without the regular teleport visuals.
        at<uint8_t>(input,0x178)=1;
        at<uint32_t>(input,0x17c)=injection.consumed+1;
        p.stage=Stage::injecting;
        return;
    }
}
bool Apply(void* ctx,void* descriptors) {
    if(faulted||!Authority(ctx))return true;
    auto id=Id(ctx);auto storage=Storage(ctx);
    std::lock_guard guard(lock);
    for(auto& p:requests) {
        if((p.stage!=Stage::armed&&p.stage!=Stage::cancelling)||p.entity!=id||p.storage!=storage)continue;
        void* wrapper=static_cast<uint8_t*>(descriptors)+0x100;
        void* component=at<void*>(wrapper,0);
        if(!component||at<uint8_t>(component,0x48))return true;
        p.applied=true;
        uint32_t relative=at<uint32_t>(component,0x38);
        if(relative&&relative!=id){Recover(p);return true;}
        if(p.stage==Stage::cancelling||p.expires<=GetTickCount64()||(p.account&&SenderEntity(p.account)!=id)) {
            Mark(wrapper);at<uint8_t>(component,0x48)=1;Recover(p);
            Log("Map Teleport: request expired; movement cancelled");return true;
        }
        if(hostWorld.storage!=storage)return false;
        auto surface=p.journaled?Surface::ready:Ground(p,p.target);
        if(surface==Surface::checking)return false; // confirm the ground on the next tick
        if(surface==Surface::loading) {
            if(GetTickCount64()>=p.retryAfter) {
                Log(hostWorld.terrain?"Map Teleport: waiting for terrain ray cells to load":"Map Teleport: waiting for terrain resource from ECS world registry");
                p.retryAfter=GetTickCount64()+5000;
            }
            return false; // defer this entity, as native spawn queries do
        }
        if(surface==Surface::invalid) {
            Mark(wrapper);at<uint8_t>(component,0x48)=1;Record(p,Outcome::failed);p={};
            Log("Map Teleport: no terrain surface; movement cancelled");return true;
        }
        // A sky drop would leave a chest inside a tower or vault unreachable.
        if(p.deluxe&&!p.journaled&&!p.level.close) {
            // Use the scene reset bounds, never the terrain grid's ceiling.
            // A newly loaded companion may not have observed scene setup yet.
            if(!boundsKnown||!HighDestination(bounds,p.target,p.target)) {
                Mark(wrapper);at<uint8_t>(component,0x48)=1;Record(p,Outcome::failed);p={};
                Log("Map Teleport: deluxe cancelled; verified scene bounds unavailable or destination outside bounds");return true;
            }
        }
        if(p.journaled&&!p.haveTransform){memcpy(p.transform,component,sizeof p.transform);p.haveTransform=true;}
        Mark(wrapper);
        memcpy(component,&p.target,sizeof(p.target));
        at<uint32_t>(component,0x38)=0;
        at<uint8_t>(component,0x49)=0;
        // Position is descriptor +0x10 (local_2c8 relative to local_2d8 in
        // native apply). Inspect it before the next iterator advances; never
        // treat writing the Teleport component as proof of arrival.
        application={at<void*>(descriptors,0x10),storage,id,p.nonce,p.target};
        p.stage=Stage::applying;
        char line[200];sprintf_s(line,"Map Teleport: terrain destination supplied at %.1f, %.1f, %.1f (world limit %s%.1f m); awaiting native position update",
            Metres(p.target.x),Metres(p.target.y),Metres(p.target.z),boundsKnown?"":"unknown, ",boundsKnown?Metres(bounds.maximum.y):0.);
        Log(line);return true;
    }
    return true;
}
void FinishApplication() {
    auto done=application;application={};if(!done.entity)return;
    Destination actual{};bool arrived=false;
    if(done.position){memcpy(&actual,done.position,sizeof actual);arrived=ArrivedAt(actual,done.destination);}
    std::lock_guard guard(lock);
    for(auto& p:requests)if(p.stage==Stage::applying&&p.entity==done.entity&&p.storage==done.storage&&p.nonce==done.nonce) {
        if(p.journaled) {
            if(arrived){p.trip.arrived(GetTickCount64());p.stage=Stage::journey;}else Recover(p);
        }else{Record(p,arrived?Outcome::arrived:Outcome::failed);p={};}
        Log(arrived?"Map Teleport: native position confirms arrival":"Map Teleport: native position did not reach requested destination");
    }
}
void Fault() {faulted=true;Log("Map Teleport: host travel disabled after invalid native state");}
int NativeFault(const char* stage,EXCEPTION_POINTERS* exception) {
    auto record=exception->ExceptionRecord;
    auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto address=reinterpret_cast<uintptr_t>(record->ExceptionAddress);
    char message[256];
    sprintf_s(message,"Map Teleport: native fault in %s: code=%08lx address=%p exeOffset=%llx access=%llu target=%llx",
        stage,record->ExceptionCode,record->ExceptionAddress,static_cast<unsigned long long>(address-base),
        record->NumberParameters?static_cast<unsigned long long>(record->ExceptionInformation[0]):0,
        record->NumberParameters>1?static_cast<unsigned long long>(record->ExceptionInformation[1]):0);
    Log(message);return EXCEPTION_EXECUTE_HANDLER;
}
void SafeObserve(void* c,void* d){__try{ObserveWorld(c,d);}__except(NativeFault("observe world",GetExceptionInformation())){Fault();}}
void SafeFinish(){__try{FinishInjection();}__except(NativeFault("restore input",GetExceptionInformation())){Fault();}}
void SafePlayer(void* c,void* d){__try{Player(c,d);}__except(NativeFault("player",GetExceptionInformation())){Fault();}}
bool SafeApply(void* c,void* d){__try{return Apply(c,d);}__except(NativeFault("apply destination",GetExceptionInformation())){Fault();return true;}}
void SafeFinishApplication(){__try{FinishApplication();}__except(NativeFault("confirm arrival",GetExceptionInformation())){Fault();}}
bool PlayerFirst(void* c,void* d,size_t n) {greeneye::Lease lease;
    // Resolve terrain before the first teleport, and retire disconnected
    // players even when this iteration yields no remaining player entities.
    if(lease&&!faulted)SafeObserve(c,nullptr);
    bool ok=playerFirst(c,d,n);if(lease&&ok)SafePlayer(c,d);return ok;}
bool PlayerMore(void* c,void* d,size_t n) {greeneye::Lease lease;if(lease)SafeFinish();bool ok=playerMore(c,d,n);if(lease&&ok)SafePlayer(c,d);return ok;}
bool ApplyFirst(void* c,void* d,size_t n) {greeneye::Lease lease;if(lease&&!faulted)SafeObserve(c,d);bool ok=applyFirst(c,d,n);while(lease&&ok&&!SafeApply(c,d))ok=applyFirst(c,d,n);return ok;}
bool ApplyMore(void* c,void* d,size_t n) {greeneye::Lease lease;if(lease)SafeFinishApplication();bool ok=applyMore(c,d,n);while(lease&&ok&&!SafeApply(c,d))ok=applyMore(c,d,n);return ok;}
void ReceiveHook(void* s) {greeneye::Lease lease;if(lease)server=s;receive(s);}
void CaptureBounds(void* manager) {
    WorldBounds value{};bool valid=ReadWorldBounds(manager,value);
    std::lock_guard guard(lock);boundsKnown=valid;if(valid)bounds=value;
    Log(valid?"Map Teleport: scene height limits captured":"Map Teleport: scene height limits unavailable");
}
void ClearBounds(){std::lock_guard guard(lock);boundsKnown=false;}
void SafeBounds(void* manager){__try{CaptureBounds(manager);}__except(EXCEPTION_EXECUTE_HANDLER){ClearBounds();}}
void BoundsHook(void* manager,void* configuration) {
    greeneye::Lease lease;setBounds(manager,configuration);if(lease)SafeBounds(manager);
}
// 0: ordinary chat, 1: replace on host, 2: consume on client/host.
int HostChat(void* store,uint8_t type,uint64_t* text,uint32_t senderHandle,uint64_t account,char* answer,size_t capacity) {
    auto cl=client.load();
    if(type!=kChatType||!text||!text[0]||text[1]>160)return 0;
    std::string_view line(reinterpret_cast<const char*>(text[0]),size_t(text[1]));
    if(cl&&store==at<void*>(cl,emb_layout::E.clientStore)) {
        if(!line.starts_with("/mts1 "))return 0;
        // The server stamps the native player handle and account ID on replies.
        // That account ID is NOT the Steam ID returned by LocalAccount(). Use
        // the full native handle (including generation), never just its slot.
        auto ownHandle=at<uint32_t>(cl,emb_layout::E.clientHandle);
        if(!ownHandle||senderHandle!=ownHandle||!account)return 2;
        if(line==kHelloReply){if(!hostAnswered.exchange(true))Log("Map Teleport: host answered; remote teleport enabled");return 2;}
        if(line==kHelloReply2){hostAnswered=true;if(!hostPins.exchange(true))Log("Map Teleport: host takes map pin targets");return 2;}
        if(line==kHelloReply3){hostAnswered=true;if(!hostLevels.exchange(true))Log("Map Teleport: host takes dungeon level targets");return 2;}
        if(line==kHelloReply4){hostAnswered=true;if(!hostBeside.exchange(true))Log("Map Teleport: host takes teleport pad targets");return 2;}
        if(line==kHelloReply5){hostAnswered=true;if(!hostClose.exchange(true))Log("Map Teleport: host takes chest targets");return 2;}
        Status status{};if(ParseStatus(line,status)) {
            std::lock_guard guard(lock);
            for(auto completed:completedRemote)if(completed&&completed==status.nonce)return 2;
            bool recover=!remoteStatus.nonce&&status.protection;
            if(recover||(status.nonce==remoteStatus.nonce&&!Finished(remoteStatus))) {
                if(status.phase!=remoteStatus.phase||status.nonce!=remoteStatus.nonce) {
                    char message[128];sprintf_s(message,"Map Teleport: host status accepted nonce=%llu phase=%u",status.nonce,unsigned(status.phase));Log(message);
                }
                remoteStatus=status;
                if(Finished(status))completedRemote[completedCursor++%16]=status.nonce;
            }
        }
        return 2;
    }
    // Never relay client-supplied responses as if they originated on the host.
    if(line.starts_with("/mts1 "))return 2;
    if(line==kHello){memcpy(answer,kHelloReply.data(),kHelloReply.size());answer[kHelloReply.size()]=0;return 1;}
    if(line==kHello2){memcpy(answer,kHelloReply2.data(),kHelloReply2.size());answer[kHelloReply2.size()]=0;return 1;}
    if(line==kHello3){memcpy(answer,kHelloReply3.data(),kHelloReply3.size());answer[kHelloReply3.size()]=0;return 1;}
    if(line==kHello4){memcpy(answer,kHelloReply4.data(),kHelloReply4.size());answer[kHelloReply4.size()]=0;return 1;}
    if(line==kHello5){memcpy(answer,kHelloReply5.data(),kHelloReply5.size());answer[kHelloReply5.size()]=0;return 1;}
    uint64_t nonce=0;NoticePhase phase=NoticePhase::failed;Status reply{};
    if(line.starts_with("/mtp1 ")||line.starts_with("/mta1 ")) {
        unsigned acknowledgement=0;
        if(line.starts_with("/mta1 ")) {
            auto last=line.rfind(' ');if(last==std::string_view::npos||last+2!=line.size()||(line.back()!='1'&&line.back()!='2'))return 2;
            acknowledgement=unsigned(line.back()-'0');
            auto value=line.substr(6,last-6);auto parsed=std::from_chars(value.data(),value.data()+value.size(),nonce);
            if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||!nonce)return 2;
        }else if(line!="/mtp1 0"&&!ParsePoll(line,nonce))return 2;
        auto id=SenderEntity(account);std::lock_guard guard(lock);
        for(auto& p:requests)if(p.stage!=Stage::none&&p.entity==id&&p.account==account&&(!nonce||p.nonce==nonce)) {
            if(acknowledgement==1)p.clientReady=true;
            if(acknowledgement==2&&p.trip.phase==Phase::restoring)p.clientRestored=true;
            reply=Describe(p);nonce=p.nonce;break;
        }
        for(auto result:results)if(id&&result.entity==id&&result.account==account&&result.nonce==nonce) {
            phase=PhaseOf(result.outcome);break;
        }
    } else if(line.starts_with("/mt1 ")||line.starts_with("/mt2 ")||line.starts_with("/mt3 ")||line.starts_with("/mt4 ")||line.starts_with("/mt5 ")) {
        Request r;if(!ParseRequest(line,r))return 2;
        nonce=r.nonce;if(Queue(SenderEntity(account),account,r))phase=NoticePhase::waiting;
    } else return 0;
    if(!nonce)return 2;
    if(reply.protection)sprintf_s(answer,capacity,"/mts1 %llu %u %u %u 1 %lld %lld %lld",nonce,unsigned(reply.phase),reply.scenario,reply.countdown,reply.ground.x,reply.ground.y,reply.ground.z);
    else sprintf_s(answer,capacity,"/mts1 %llu %u 0 0",nonce,unsigned(phase));return 1;
}
int SafeChat(void* s,uint8_t t,uint64_t* text,uint32_t handle,uint64_t a,char* answer,size_t capacity){__try{return HostChat(s,t,text,handle,a,answer,capacity);}__except(EXCEPTION_EXECUTE_HANDLER){Fault();return 0;}}
uint8_t* AppendHook(uint8_t* result,void* store,uint8_t type,uint64_t* text,uint32_t a,uint32_t b,uint32_t c,uint64_t account,uint64_t* time) {
    greeneye::Lease lease;char answer[160]{};
    int action=lease?SafeChat(store,type,text,c,account,answer,sizeof answer):0;
    if(action==2){memset(result,0,8);return result;}
    if(action==1) {uint64_t replacement[]={reinterpret_cast<uint64_t>(answer),strlen(answer)};return append(result,store,type,replacement,a,b,c,account,time);}
    return append(result,store,type,text,a,b,c,account,time);
}
bool CallMatches(const GreeneyeHost* host,uint8_t* site,uint8_t* expected) {
    uint8_t bytes[5];host->read(site,bytes,5);int32_t rel;memcpy(&rel,bytes+1,4);
    return bytes[0]==0xe8&&site+5+rel==expected;
}
}
bool Init(const GreeneyeHost* host) {
    if(host->modDir)settings=ReadSettings((kiln_controls::saves+L"map-teleport.ini").c_str());
    if(host->modDir&&!history.open(kiln_controls::saves+L"map-teleport-history.txt"))Log("Map Teleport: history unavailable; first-use travel will fail closed");
    // Everything from the layout table (layout_table.cpp): the hook sites are the calls to the component iterator.
    using emb_layout::E;
    if(!E.travel)return false;
    entityOf=reinterpret_cast<Entity>(E.entity);dirty=reinterpret_cast<Dirty>(E.dirty);ray=reinterpret_cast<TerrainRay>(E.ray);
    queueCommand=reinterpret_cast<QueueCommand>(E.queueTeleport);notifyTeleport=reinterpret_cast<NotifyTeleport>(E.notify);
    // Optional: without the gate the game's own travel restrictions still apply.
    if(E.gate_)gate=reinterpret_cast<Gate>(host->redirectCall(E.gateCall,reinterpret_cast<void*>(GateHook)));
    if(!gate)Log("Map Teleport: travel gate not found; the game's travel restrictions apply to map teleport");
    playerFirst=reinterpret_cast<Next>(host->redirectCall(E.playerFirst,reinterpret_cast<void*>(PlayerFirst)));
    playerMore=reinterpret_cast<Next>(host->redirectCall(E.playerMore,reinterpret_cast<void*>(PlayerMore)));
    applyFirst=reinterpret_cast<Next>(host->redirectCall(E.applyFirst,reinterpret_cast<void*>(ApplyFirst)));
    applyMore=reinterpret_cast<Next>(host->redirectCall(E.applyMore,reinterpret_cast<void*>(ApplyMore)));
    receive=reinterpret_cast<Receive>(host->hook(E.receive,reinterpret_cast<void*>(ReceiveHook),13,nullptr,0));
    append=reinterpret_cast<Append>(host->hook(E.chatAppend,reinterpret_cast<void*>(AppendHook),13,nullptr,0));
    setBounds=reinterpret_cast<SetBounds>(host->hook(E.limits,reinterpret_cast<void*>(BoundsHook),19,nullptr,0));
    groundQuery=reinterpret_cast<GroundQuery>(host->hook(E.ground,reinterpret_cast<void*>(GroundHook),13,nullptr,0));
    bool ok=playerFirst&&playerMore&&applyFirst&&applyMore&&receive&&append&&setBounds&&groundQuery;paused=!ok;return ok;
}
bool Local(uint32_t entity,Destination position) {
    return SubmitLocal(entity,position)==Submission::queued;
}
Submission SubmitLocal(uint32_t entity,Destination position,Level level) {
    {std::lock_guard guard(lock);if(!hostWorld.storage||GetTickCount64()-hostWorld.seen>2000)return Submission::remote;}
    return Queue(entity,localAccount.load(),{GetTickCount64(),position,level})?Submission::queued:Submission::rejected;
}
bool HostsWorld(){std::lock_guard guard(lock);return hostWorld.storage&&GetTickCount64()-hostWorld.seen<=2000;}
int ProbeTerrain(TerrainProbe* probe) {
    if(!probe||probe->size!=sizeof(TerrainProbe)||probe->version!=1)return 0;
    probe->state=TerrainProbeState::unavailable;probe->height=0;probe->sourceAgeMs=0;probe->realm=0;
    strcpy_s(probe->reason,"no fresh native terrain source for this registry");
    if(!probe->registry||!std::isfinite(probe->x)||!std::isfinite(probe->z)||!std::isfinite(probe->startY)||
       probe->x<3724.5||probe->x>3764.5||probe->z<1407.5||probe->z>1447.5||probe->startY<824||probe->startY>861) {
        probe->state=TerrainProbeState::invalid;strcpy_s(probe->reason,"probe outside authorized test-base limits");return 1;
    }
    std::lock_guard guard(lock);
    if(paused||faulted||!ray){strcpy_s(probe->reason,"terrain module is not ready");return 1;}
    const uint64_t now=GetTickCount64();World source{};unsigned matches=0;
    for(const auto& saved:probeTerrainSources)if(saved.storage==probe->registry&&saved.terrain&&now>=saved.seen&&now-saved.seen<=2000){source=saved;++matches;}
    // A caller without a realm identifier must never silently choose one.
    if(matches!=1){if(matches>1)strcpy_s(probe->reason,"multiple terrain realms match this registry");return 1;}
    probe->realm=source.realm;probe->sourceAgeMs=now-source.seen;
    Destination point{int64_t(probe->x*4294967296.0),0,int64_t(probe->z*4294967296.0)};
    const char* reason=nullptr;int64_t top=0;
    auto surface=TopSurface(ray,source.terrain,source.realm,point,&reason,&top,probe->startY);
    if(reason)strcpy_s(probe->reason,reason);
    if(surface==Surface::loading){probe->state=TerrainProbeState::loading;return 1;}
    if(surface!=Surface::ready||!PlausibleGround(boundsKnown,bounds,point,top)) {
        probe->state=TerrainProbeState::invalid;
        if(surface==Surface::ready)strcpy_s(probe->reason,"terrain hit is at ray start or outside world height limits");
        return 1;
    }
    probe->state=TerrainProbeState::ready;probe->height=Metres(point.y);return 1;
}
int SafeProbeTerrain(TerrainProbe* probe) {
    __try{return ProbeTerrain(probe);}__except(EXCEPTION_EXECUTE_HANDLER){
        // This query is diagnostic; it must not cancel or fault teleport state.
        return 0;
    }
}
bool HostAnswered(){return hostAnswered.load();}
bool HostTakesPins(){return hostPins.load();}
bool HostTakesLevels(){return hostLevels.load();}
bool HostTakesBeside(){return hostBeside.load();}
bool HostTakesClose(){return hostClose.load();}
void SetClient(void* c){
    auto previous=client.exchange(c);
    if(previous!=c){hostAnswered=false;hostPins=false;hostLevels=false;hostBeside=false;hostClose=false;}
    if(c){localEntity=(at<uint32_t>(c,emb_layout::E.clientHandle)&0x3f)+1;if(previous!=c){localAccount=LocalAccount();SafeBounds(emb_layout::E.clientBounds?at<void*>(c,emb_layout::E.clientBounds):nullptr);std::lock_guard guard(lock);remoteAccount=localAccount;}}
    else{localEntity=0;localAccount=0;std::lock_guard guard(lock);for(auto& source:probeTerrainSources)source={};if(predictedStorage&&protection::Disable(predictedStorage,predictedEntity)){predictedStorage=nullptr;predictionAck=0;}remoteStatus={};}
}
Result Latest(uint32_t entity){std::lock_guard guard(lock);for(auto result:results)if(result.entity==entity)return result;return {};}
void TrackRemote(uint64_t nonce,uint64_t account){std::lock_guard guard(lock);remoteStatus={nonce};remoteAccount=account;if(!predictedStorage)predictionAck=0;}
Status RemoteStatus(){std::lock_guard guard(lock);return remoteStatus;}
Status LocalStatus(uint32_t entity){std::lock_guard guard(lock);for(auto& p:requests)if(p.stage!=Stage::none&&p.entity==entity)return Describe(p);for(auto r:results)if(r.entity==entity)return {r.nonce,PhaseOf(r.outcome)};return {};}
unsigned ClientProtectionAck(){std::lock_guard guard(lock);return predictionAck;}
bool Prepare() {
    paused=true;std::lock_guard guard(lock);
    // An expired request may still own a native Teleport component. Let the
    // native iterator cancel/finish it before allowing the hook to unload.
    bool busy=protection::Busy();
    for(auto& p:requests)if(p.stage!=Stage::none)busy=true;
    if(busy)paused=false; // not swapped now: keep running until asked again
    return !busy;
}
void Resume(){paused=false;}
}

extern "C" __declspec(dllexport) int MapTeleportTerrainProbe(teleport::TerrainProbe* probe) {
    greeneye::Lease lease;if(!lease)return 0;
    return teleport::travel::SafeProbeTerrain(probe);
}
