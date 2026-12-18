#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "kiln_controls.h"
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <string_view>
#include <atomic>
#include <xinput.h>
#include <tlhelp32.h>
#include "default_ini.h"
#include "greeneye.h"
#include "ui_commands.h"
#include "countdown.h"
#include "travel.h"
#include "settings.h"
#include "input_binds.h"
#include "protocol.h"
#include "popup.h"
#include "identity.h"
#include "journey.h"
#include "protection.h"
#include "layout_table.h"

using emb_layout::E; // every game value (layout_table.cpp; the patch simulator replays it against each game build)
// The game client's world and local player handle (0x47d4e0 / 0x466b44 up to 11-04, 0x480af0 / 0x46a154 since 12-01).
#define kClientWorld size_t(E.clientWorld)
#define kClientHandle size_t(E.clientHandle)
namespace {
template<class T> T& at(void* p,size_t n) {return *reinterpret_cast<T*>(static_cast<uint8_t*>(p)+n);}
using MapFn=void(*)(void*,uint8_t*);
using LoopFn=void(*)(void*);
using DispatchFn=void(*)(void*,void*);
using DrawFn=void(*)(void*,const float*,const uint32_t*,const uint64_t*);
using ViewFn=void(*)(void*,void*,uint8_t);
MapFn nextMap=nullptr; LoopFn nextLoop=nullptr; DispatchFn dispatch=nullptr;
// Client flag: the server allows text chat (read from the chat command's own check; 0 = unknown).
int32_t textChatAllowed=0;
LoopFn nextPlay=nullptr;
DrawFn draw=nullptr; ViewFn updateView=nullptr;
void** root=nullptr;
void* currentApp=nullptr;
// UI snapshots and the live game client are distinct objects. Use the command
// loop's live client for world identity, player state, and command dispatch.
void* GameClient(void* app) {
    auto ui=app?at<void*>(app,E.appUi):nullptr;
    return ui?at<void*>(ui,E.uiGameClient):nullptr;
}
teleport::Countdown countdown;
uint64_t frame=0,seen=0;
void* owner=nullptr; void* world=nullptr;
bool lastDown=true, swallow=false, paused=false, broken=false;
bool lastPad=true, padHold=false; // padHold: the running countdown came from a controller
struct Watching {
    void* client{};void* world{};uint64_t nonce{},nextPoll{},deadline{};
    uint32_t entity{};bool remote{};
    teleport::NoticePhase shown=teleport::NoticePhase::failed;unsigned countdown=0;bool prank=false;
    bool pin=false; // aimed at a map pin the host takes: the notices say so
    std::string name; // that pin's name, when known (the notice names it)
} watching;
void Log(const char* message) {greeneye::Host()->log(message);}
bool Down(int key) {return greeneye::input::KeyDown(key);}
bool Cursor(float& x,float& y) {
    HWND w=GetForegroundWindow(); DWORD pid=0; GetWindowThreadProcessId(w,&pid);
    POINT p{}; RECT r{};
    if(pid!=GetCurrentProcessId()||!GetCursorPos(&p)||!ScreenToClient(w,&p)||!GetClientRect(w,&r)||r.right<=0||r.bottom<=0||p.x<0||p.y<0||p.x>=r.right||p.y>=r.bottom) return false;
    x=p.x*(1080.f/r.bottom); y=p.y*(1080.f/r.bottom); return true;
}
// The game numbers its UI commands per build: the chat command's number is read from the game's own chat push.
static bool commandsOk=false;
void SendLine(void* client,std::string_view text) {
    if(!commandsOk) return;
    alignas(8) uint8_t command[0x410]{};command[0]=E.cmdSendChat/*0x74 up to 11-04, 0x78 since*/;command[1]=teleport::kChatType;
    memcpy(command+2,text.data(),text.size());at<uint16_t>(command,0x402)=uint16_t(text.size());
    // The game sends chat only while the server allows text chat, or system lines (type 4).
    // Hidden protocol lines must also reach servers with text chat off, so allow this one send.
    if(!textChatAllowed){dispatch(client,command);return;}
    auto& allowed=at<uint8_t>(client,size_t(textChatAllowed));auto saved=allowed;allowed=1;
    dispatch(client,command);allowed=saved;
}
// A remote host is asked (twice at most) per world whether it runs the mod. Until it answers, the client
// sends no protocol lines: on a host without the mod they would show up as player chat.
enum class HostMod {present,checking,absent};
struct Link {void* client{};void* world{};uint64_t helloAt{},deadline{};int asked{};bool absent{};} link;
HostMod CheckHost(void* client,void* currentWorld) {
    if(teleport::travel::HostsWorld()||teleport::travel::HostAnswered())return HostMod::present;
    auto now=GetTickCount64();
    if(link.client!=client||link.world!=currentWorld||!link.deadline)link={client,currentWorld,now+3000,now+15000};
    // Ask twice (3 s and 9 s after joining), in case the first hello is lost while the world loads.
    if(link.asked<2&&now>=link.helloAt){
        ++link.asked;link.helloAt=now+6000;SendLine(client,teleport::kHello);SendLine(client,teleport::kHello2);SendLine(client,teleport::kHello3);SendLine(client,teleport::kHello4);SendLine(client,teleport::kHello5);
        Log(link.asked==1?"Map Teleport: asking the host whether it runs Embervale Teleport":"Map Teleport: asking the host again");
    }
    if(now<link.deadline)return HostMod::checking;
    if(!link.absent){link.absent=true;Log("Map Teleport: host did not answer; remote teleport off for this world");}
    return HostMod::absent;
}
void Cancel(const char* reason="state reset") {
    if(countdown.active) {char message[160];sprintf_s(message,"Map Teleport: hold ended (%s), elapsed=%llu ms",reason,GetTickCount64()-countdown.started);Log(message);}
    countdown.cancel();owner=nullptr;world=nullptr;padHold=false;
}
void Ring(void*,float x,float y,float progress) {teleport::popup::DrawRing(x,y,progress);}
// Controllers: the game reads them itself, so the mod only watches them through XInput. Holding
// Travel's Pad: part ([Keys] Travel; an old [Controller] Button only turns it off) for one second travels to the middle of
// the map view, which the left stick pans; the game keeps no controller pointer on the map. By default
// LT+RT: the game's zoom buttons. The map zooms in during the hold but keeps its centre, the target. Y,
// the default before, is also the game's Fast Travel on the map, so a file with Button=Y (or any one button) gets LT+RT.
// [Keys] are read again when the .ini changes.
namespace inp=greeneye::input;
inp::Binding travelBinding=inp::MakeBinding("Shift+Mouse1, Pad:LT+RT"),cancelBinding=inp::MakeBinding("Esc, Mouse2");
std::wstring iniWide;std::string iniNarrow;inp::FileWatch iniWatch;
inp::Binding fileTravel=travelBinding;
void ReadBindings() {
    if(iniNarrow.empty()||!iniWatch.Changed(iniNarrow.c_str()))return;
    inp::Binding fallback=inp::MakeBinding("Shift+Mouse1, Pad:LT+RT");
    // An old [Controller] Button line: Off still turns the controller off. Any one button is a press the game acts on
    // as well (Y is its Fast Travel), so it moves over to LT+RT like Y did; another chord goes in [Keys] Travel's Pad: part.
    if(const unsigned button=teleport::ReadControllerButton(iniWide.c_str());!button)fallback.padCount=0; // Off
    else if(button!=XINPUT_GAMEPAD_Y)Log("Map Teleport: [Controller] Button: one button is also a game control, so the controller uses LT+RT; "
        "for another chord write it in [Keys] Travel, e.g. Travel=Shift+Mouse1, Pad:LB+X");
    auto read=[&](const char* name,const inp::Binding& base,const char* written,inp::Binding& out) {
        char text[128]{};std::string why;
        if(!GetPrivateProfileStringA("Keys",name,"",text,sizeof(text),iniNarrow.c_str()))WritePrivateProfileStringA("Keys",name,written,iniNarrow.c_str());
        if(!inp::ParseBinding(text,base,out,&why)){char line[200];sprintf_s(line,"Map Teleport: [Keys] %s: '%s' is not a key or button this mod knows",name,why.c_str());Log(line);}
        // Modifiers alone (Shift, Ctrl+Alt) never fire here: every check needs a key. The keys fall back to the default.
        for(int i=0;i<out.keyCount;++i)if(!out.keys[i].vk) {
            char line[200];sprintf_s(line,"Map Teleport: [Keys] %s: modifiers alone are not a key; the default keys are used",name);Log(line);
            out.keyCount=base.keyCount;for(int k=0;k<base.keyCount;++k)out.keys[k]=base.keys[k];
            break;
        }
    };
    read("Travel",fallback,"Shift+Mouse1",travelBinding);
    fileTravel=travelBinding;
    kiln_controls::link.next=0;
    read("Cancel",inp::MakeBinding("Esc, Mouse2"),"Esc, Mouse2",cancelBinding);
    char line[200];sprintf_s(line,"Map Teleport: travel %s; cancel %s",inp::BindingToText(travelBinding).c_str(),inp::BindingToText(cancelBinding).c_str());Log(line);
}
bool PadDown() {return travelBinding.padCount&&inp::PadHeld(travelBinding,inp::ReadPad());}
bool Foreground() {return inp::GameHasFocus();}
// A Travel key is down; chord: with its modifiers (a modifier let go during the hold doesn't end it).
bool TravelKeyDown(bool* chord=nullptr) {
    bool any=false;
    if(chord)*chord=false;
    for(int i=0;i<travelBinding.keyCount;++i) {
        const inp::KeyChord& key=travelBinding.keys[i];
        if(!key.vk||!Down(key.vk))continue;
        any=true;
        if(chord&&inp::ChordHeld(key,Down))*chord=true;
    }
    return any;
}
bool CancelDown(bool pad) {return inp::KeyOfHeld(cancelBinding,Down,pad);}
// The pin under the cursor (or under the controller's map centre), as a target with its own
// height, so places inside vaults, caves and halls are reached instead of the ground above them.
// The cursor slot (empty map), the map mod's stand-in slot and pins without a height (the
// player's waypoint) are not used: those keep the surface target.
// Asks each loaded module with the named export (The Worst Map Mod; hot reload keeps old copies loaded,
// and only the running one answers 1): 1 an answer in out, 0 none, -1 no module has that export.
std::string askLog; // the copies that answered the last asks (LogStart)
int AskMapMod(const char* name,double* out) {
    using Export=int(*)(double*);
    int answer=-1;
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetCurrentProcessId());
    if(snapshot==INVALID_HANDLE_VALUE)return -1;
    MODULEENTRY32W module{};module.dwSize=sizeof module;
    if(Module32FirstW(snapshot,&module))do {
        auto fn=reinterpret_cast<Export>(GetProcAddress(module.hModule,name));
        if(!fn)continue;
        if(answer<0)answer=0;
        double mine[3]{out[0],out[1],out[2]};
        if(int got=fn(mine);got>=1&&got<=4) {
            // every copy that answers is noted (askLog); the last loaded one, the newest, wins
            if(askLog.size()<400){char note[96];sprintf_s(note," %ls=%d",module.szModule,got);askLog+=note;}
            answer=got;out[0]=mine[0];out[1]=mine[1];out[2]=mine[2];
        }
    } while(Module32NextW(snapshot,&module));
    CloseHandle(snapshot);
    return answer;
}
// The Worst Map Mod picks the hovered pin itself (its own icons, and the game's with its own hit test) and clears the
// game's hover field, so it is asked first through its MapHoveredIcon export: 1 a pin with its position, 0 none, -1 no
// map mod with that export (then the game's hover fields count).
// 2 is a teleport pad on a dungeon map (pinBeside): land beside it, not on it.
bool pinBeside=false,pinClose=false; // 4 from the map mod: a chest, land close beside it
// 3 from the map mod: its 3D dungeon view is up and the cursor points at nothing there (the flat map reading of the
// cursor is wrong in that view: a teleport landed 100 m off, 2026-11-25), so no teleport starts.
bool mapView3D=false;
int mapModAnswer=-1; // the map mod's last MapHoveredIcon answer (LogStart)
int MapModPin(teleport::Destination& out) {
    double xyz[3]{};
    pinBeside=false;pinClose=false;mapView3D=false;askLog.clear();
    int answer=AskMapMod("MapHoveredIcon",xyz);mapModAnswer=answer;
    if(answer==3){mapView3D=true;return 0;}
    if(answer==4){pinBeside=pinClose=true;answer=1;}
    if(answer==2){pinBeside=true;answer=1;}
    if(answer!=1)return answer;
    if(!(std::isfinite(xyz[0])&&std::isfinite(xyz[1])&&std::isfinite(xyz[2])&&xyz[0]>=0&&xyz[1]>0&&xyz[2]>=0&&xyz[0]<100000&&xyz[1]<100000&&xyz[2]<100000))return 0;
    out={int64_t(xyz[0]*4294967296.0),int64_t(xyz[1]*4294967296.0),int64_t(xyz[2]*4294967296.0)};return 1;
}
// On The Worst Map Mod's dungeon map (a vault, a spire, a cave, a Hollow Hall): the height band of the level it shows
// (MapDungeonLevel), so the teleport lands on that level instead of on the ground above the dungeon.
bool tallBand=false; // the last DungeonLevel band was over 64 m (the map shows every floor at once)
bool DungeonLevel(teleport::Level& out) {
    tallBand=false;
    double band[2]{};
    // MapDungeonBand answers only from the running copy (an old hot reload copy's MapDungeonLevel gave a stale band)
    if(AskMapMod("MapDungeonBand",band)!=1)return false;
    if(!(std::isfinite(band[0])&&std::isfinite(band[1])&&band[0]>0&&band[1]>band[0]&&band[1]<100000))return false;
    // The map showing every floor at once gives the whole dungeon's heights, more than the 64 m a level target may
    // span: that one fell back to the surface and landed on the dungeon's roof (2026-11-26). The map shows the top of
    // what is there, so the top 64 m is searched (the highest floor in it); with none there the teleport is cancelled.
    // (HoldTarget narrows it to the floor under the spot, MapDungeonFloor; a spot with none there is no target then)
    tallBand=band[1]-band[0]>64;
    if(tallBand)band[0]=band[1]-64;
    out={int64_t(band[0]*4294967296.0),int64_t(band[1]*4294967296.0)};return true;
}
teleport::Level countdownLevel{}; // the level of the hold in progress (DungeonLevel), sent with its target
std::string countdownName; // the name of the pin held on (MapPinName, or the game's "Tombstone" for a grave)
// The name of the pin The Worst Map Mod gives (its MapHoveredIconName export), empty when it has none.
std::string MapText(const char* exportName) {
    using Export=int(*)(char*,int);
    std::string name;
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetCurrentProcessId());
    if(snapshot==INVALID_HANDLE_VALUE)return name;
    MODULEENTRY32W module{};module.dwSize=sizeof module;
    if(Module32FirstW(snapshot,&module))do {
        auto fn=reinterpret_cast<Export>(GetProcAddress(module.hModule,exportName));
        char text[128]{};
        if(fn&&fn(text,sizeof text)==1&&text[0]){text[sizeof text-1]=0;name=text;} // (the newest copy's, as AskMapMod)
    } while(Module32NextW(snapshot,&module));
    CloseHandle(snapshot);
    for(auto& c:name)if(c=='\n'||c=='\r')c=' ';
    return name;
}
// A name without the map's dash ("Ancient Spire — Springlands" -> "Ancient Spire Springlands")
std::string NoDash(std::string name){
    for(size_t at;(at=name.find(" \xe2\x80\x94 "))!=name.npos;)name.replace(at,5," ");
    return name;
}
std::string MapPinName(){return NoDash(MapText("MapHoveredIconName"));}
// The dungeon map's dungeon by name while you are outside it (MapDungeonName), empty otherwise
std::string MapDungeonName(){
    // the map's title without its dash ("Ancient Spire — Springlands" -> "Ancient Spire Springlands")
    return NoDash(MapText("MapDungeonName"));
}
// "{1} in {2}" (InDungeon) with the pin's name and the dungeon's
std::string PinInDungeon(const std::string& pin,const std::string& dungeon) {
    std::string out=teleport::popup::Say(teleport::text::InDungeon);
    auto put=[&](const char* key,const std::string& value){auto at=out.find(key);if(at!=out.npos)out.replace(at,3,value);};
    put("{1}",pin);put("{2}",dungeon);
    return out;
}
// Your grave (where your body lies) under a spot on the map: the game's grave list (the map's client, game client +0x1f0,
// at +0x3e6a78: slots of 0xA0, position at +0x10), tested here because the map mod's dungeon maps don't give the grave
// its hover. sx, sy: the cursor (or the controller's map centre) in the map widget's pixels.
bool GraveTarget(void* client,float sx,float sy,float ox,float oy,float zoom,float height,teleport::Destination& out) {
    if(!E.grave||!client||!(zoom>0))return false;
    auto* list=static_cast<uint8_t*>(client)+E.uiClient+E.graveList/*0x3e6a78 up to 11-04, 0x3ea048 since*/;
    auto* slots=at<uint8_t*>(list,0);auto count=at<uint64_t>(list,8);
    if(!slots||!count||count>64)return false;
    float best=24.f*24.f;bool found=false;
    for(uint64_t i=0;i<count;++i) {
        auto* slot=slots+i*0xa0;
        teleport::Destination grave{at<int64_t>(slot,0x10),at<int64_t>(slot,0x18),at<int64_t>(slot,0x20)};
        constexpr int64_t bound=100000LL*4294967296LL;
        if(grave.y<=0||grave.y>bound||grave.x<0||grave.z<0||grave.x>bound||grave.z>bound)continue;
        float gx=ox+float(double(grave.x)/4294967296.0)*zoom,gy=oy+(height-float(double(grave.z)/4294967296.0))*zoom;
        float d=(gx-sx)*(gx-sx)+(gy-sy)*(gy-sy);
        if(d<=best){best=d;out=grave;found=true;}
    }
    return found;
}
bool PinTarget(uint8_t* state,teleport::Destination& out) {
    if(int mapMod=MapModPin(out);mapMod>=0)return mapMod==1;
    for(size_t offset:{size_t(0x28),size_t(0x20)}) {
        auto* slot=at<uint8_t*>(state,offset);
        if(!slot||slot==state+0x38)continue;
        if((at<uint32_t>(slot,0)>>16)==0x7ffe)return false;
        teleport::Destination pin{at<int64_t>(slot,0x10),at<int64_t>(slot,0x18),at<int64_t>(slot,0x20)};
        constexpr int64_t bound=100000LL*4294967296LL;
        if(pin.y<=0||pin.y>bound||pin.x<0||pin.z<0||pin.x>bound||pin.z>bound)return false;
        out=pin;return true;
    }
    return false;
}
void LogStart(const char* how,const teleport::Destination& target,bool pin,teleport::Level level={}) {
    {char note[600];sprintf_s(note,"Map Teleport: map mod pin answer %d, name '%.48s'; answered by%.400s",mapModAnswer,countdownName.c_str(),askLog.c_str());Log(note);}
    char line[200];
    if(level)sprintf_s(line,"Map Teleport: countdown started (%s, %s%.1f, %.1f, dungeon level %.1f to %.1f m)",how,level.beside?"pin to land beside, ":pin?"map pin ":"",double(target.x)/4294967296.0,double(target.z)/4294967296.0,double(level.low)/4294967296.0,double(level.high)/4294967296.0);
    else if(pin)sprintf_s(line,"Map Teleport: countdown started (%s, map pin %.1f, %.1f, %.1f)",how,double(target.x)/4294967296.0,double(target.y)/4294967296.0,double(target.z)/4294967296.0);
    else sprintf_s(line,"Map Teleport: countdown started (%s, %.1f, %.1f)",how,double(target.x)/4294967296.0,double(target.z)/4294967296.0);
    Log(line);
}
// The target of a hold at sx, sy: a pin (with its height), else the spot; on a dungeon map also its level. A pin on a
// dungeon map is sent as a level round its height (12 m under to 3 m over), so it never falls back to the surface.
// The dungeon's own scanned floor under a spot of its map (MapDungeonFloor), in metres
bool DungeonFloor(const teleport::Destination& at,double& y) {
    double xyz[3]{double(at.x)/4294967296.0,0,double(at.z)/4294967296.0};
    if(AskMapMod("MapDungeonFloor",xyz)!=1||!std::isfinite(xyz[1])||xyz[1]<=0||xyz[1]>100000)return false;
    y=xyz[1];return true;
}
bool HoldTarget(void* client,uint8_t* state,float sx,float sy,float ox,float oy,float zoom,float height,
                bool spot,const teleport::Destination& spotAt,teleport::Destination& target,teleport::Level& level,bool& pin) {
    countdownName.clear();
    bool beside=false,close=false;
    if(PinTarget(state,target)){pin=true;beside=pinBeside;close=pinClose;countdownName=MapPinName();}
    else if(mapView3D)return false;
    else if(GraveTarget(client,sx,sy,ox,oy,zoom,height,target)){pin=true;countdownName=teleport::popup::Say(teleport::text::Tombstone);}
    else pin=false;
    if(!pin&&!spot)return false;
    level={};
    bool dungeon=DungeonLevel(level);
    if(pin&&(dungeon||beside)){constexpr int64_t metre=4294967296LL;level={target.y-12*metre,target.y+3*metre,beside,close};}
    // A spot on a dungeon map: the floor the dungeon has there (its top one in the band shown), searched 3 m under to
    // 4 m over it; the band alone found a dungeon's roof when the map showed every floor (2026-11-26). With every floor
    // shown and no floor under the spot, nothing is aimed at.
    if(!pin&&dungeon) {
        constexpr int64_t metre=4294967296LL;double floor=0;
        if(DungeonFloor(spotAt,floor)){int64_t y=int64_t(floor*4294967296.0);level={y-3*metre,y+4*metre};}
        else if(tallBand){Log("Map Teleport: no dungeon floor under that spot of the map showing every floor; no teleport");return false;}
    }
    // into a dungeon from outside it: its name too ("Wooden Chest in Hydrodame", or the dungeon alone for a spot)
    if(dungeon)if(auto place=MapDungeonName();!place.empty())countdownName=countdownName.empty()?place:PinInDungeon(countdownName,place);
    return true;
}
bool MapFrame(void* widget,uint8_t* state) {
    if(!kiln_controls::link.enabled||paused||broken) return false;
    bool consecutive=seen+1==frame || seen==frame;
    seen=frame;
    float x=0,y=0; bool chord=false; bool focused=Cursor(x,y), down=TravelKeyDown(&chord), pad=PadDown()&&Foreground();
    if(!consecutive) {Cancel("map frame gap");lastDown=down;lastPad=pad;swallow=false;}
    bool clicked=down&&!lastDown; lastDown=down;
    bool pressed=pad&&!lastPad; lastPad=pad;
    // The live view draws inside this same widget. Returning false passes the
    // frame through to the map renderer, including while the hold is down.
    if((clicked&&chord&&focused)||pressed) {
        double unused[3]{};
        if(teleport::YieldFlatHold(AskMapMod("MapLiveTeleportOwner",unused),false)) {
            Cancel("live map owns hold");
            swallow=false;
            return false;
        }
    }
    if(padHold) {if(!pad) Cancel("controller button released");} // early release cancels
    else if(!down) Cancel("mouse released in map");
    // A mouse hold cancelled while its button is still down (swallow) keeps the click from the map until the button
    // comes up: returning here gave the game its map frame with the left button down, so it could pan or set a marker.
    if(CancelDown(padHold)||(!padHold&&!focused)) {Cancel("map focus or cancel key");if(!pressed&&!swallow)return false;}
    auto* client=GameClient(currentApp);
    auto* currentWorld=client?at<void*>(client,kClientWorld):nullptr;
    auto* view=state?at<uint8_t*>(state,8):nullptr;
    if(!currentWorld||!view) {Cancel("missing world or view");return false;}
    if(countdown.active&&(owner!=state||world!=currentWorld)) Cancel("map owner or world changed");
    float ox=at<float>(view,0x1c8)+at<float>(view,0x188)-at<float>(view,0x1d0);
    float oy=at<float>(view,0x1cc)+at<float>(view,0x18c)-at<float>(view,0x1d4);
    float zoom=at<float>(view,0x10),width=at<float>(view,0x38),height=at<float>(view,0x3c);
    if(clicked&&chord&&focused&&!countdown.active) {
        teleport::Destination target{},spot{};teleport::Level level{};bool pin=false;
        bool onMap=teleport::Convert(x,y,ox,oy,zoom,width,height,spot);
        // The map mod's own reading of the cursor (its position plate) when it has one: this reading of the Windows
        // cursor was 12 to 30 m off on a zoomed-in dungeon map (2026-11-26)
        if(double xz[3]{};AskMapMod("MapCursorSpot",xz)==1&&std::isfinite(xz[0])&&std::isfinite(xz[1])&&xz[0]>=0&&xz[1]>=0&&xz[0]<=width&&xz[1]<=height) {
            char line[160];sprintf_s(line,"Map Teleport: cursor spot %.1f, %.1f (map mod), %.1f, %.1f (own)",xz[0],xz[1],double(spot.x)/4294967296.0,double(spot.z)/4294967296.0);Log(line);
            spot={int64_t(xz[0]*4294967296.0),0,int64_t(xz[1]*4294967296.0)};onMap=true;
        }
        if(HoldTarget(client,state,x,y,ox,oy,zoom,height,onMap,spot,target,level,pin)) {
            if(!pin)target=spot;
            countdown.start(GetTickCount64(),target); countdownLevel=level; owner=state;world=currentWorld;swallow=true;
            LogStart("mouse",target,pin,level);
        }
    } else if(pressed&&!CancelDown(true)&&!countdown.active) {
        teleport::Destination target{},spot{};teleport::Level level{};bool pin=false;
        bool onMap=teleport::MapCentre(at<float>(view,0x30),at<float>(view,0x34),width,height,spot);
        float cx=ox+at<float>(view,0x30)*zoom,cy=oy+at<float>(view,0x34)*zoom;
        if(HoldTarget(client,state,cx,cy,ox,oy,zoom,height,onMap,spot,target,level,pin)) {
            if(!pin)target=spot;
            countdown.start(GetTickCount64(),target); countdownLevel=level; owner=state;world=currentWorld;padHold=true;
            LogStart(pin?"controller":"controller, map centre",target,pin,level);
        }
    }
    bool block=countdown.active||swallow;
    if(block) {
        at<uint8_t>(state,0xf8)=0; at<uint64_t>(state,E.mapState)=0;at<uint64_t>(state,0x28)=0;
        alignas(16) uint8_t action[64]{}; updateView(view,action,1);
    }
    if(!down) swallow=false; // swallow the release frame too
    if(countdown.active&&padHold) Ring(widget,ox+at<float>(view,0x30)*zoom,oy+at<float>(view,0x34)*zoom,countdown.progress(GetTickCount64()));
    else if(countdown.active) Ring(widget,x,y,countdown.progress(GetTickCount64()));
    return block;
}
bool SafeMap(void* widget,uint8_t* state) {
    __try {return MapFrame(widget,state);} __except(EXCEPTION_EXECUTE_HANDLER) {Cancel();broken=true;Log("Map Teleport: disabled after invalid game state");return false;}
}
void MapHook(void* widget,uint8_t* state) {
    greeneye::Lease lease;
    if(!lease || !SafeMap(widget,state)) nextMap(widget,state);
}
void Dispatch(void* client,teleport::Destination target,teleport::Level level={},std::string name={});
// MapTeleportRequest (dev tools: the MCP bridge) leaves a target here; the command loop sends it next frame.
std::atomic<bool> apiPending{false};
teleport::Destination apiTarget{};
teleport::Level apiLevel{}; // MapTeleportRequestAt: the floor to land on
std::string apiName;        // MapTeleportRequestLive: what the notices call the place
void ApiFrame(void* app) {
    if(!apiPending.load(std::memory_order_acquire)) return;
    apiPending.store(false,std::memory_order_relaxed);
    auto* client=GameClient(app);
    if(!kiln_controls::link.enabled||paused||broken||!client||!at<void*>(client,kClientWorld)) {Log("Map Teleport: requested teleport dropped (no world)");return;}
    Log(apiLevel?"Map Teleport: teleport requested to a spot with its height (the map mod's live view)":"Map Teleport: teleport requested by a dev tool");
    Dispatch(client,apiTarget,apiLevel,apiName);apiName.clear();
}
void EndFrame(void* app) {
    if(!kiln_controls::link.enabled||paused||broken) {Cancel();return;}
    float x,y;
    // Recheck LMB here too: it can be released between map rendering and dispatch.
    if(seen!=frame) {Cancel("dispatch without map frame");return;}
    if(padHold){if(!PadDown()||!Foreground()||CancelDown(true)) {Cancel("dispatch focus, controller release or cancel key");return;}}
    else if(!Cursor(x,y)||!TravelKeyDown()||CancelDown(false)) {Cancel("dispatch focus, key release or cancel key");return;}
    // A live pick can arrive on the very frame the flat hold becomes due.
    // Leave ApiFrame the only dispatch even with older map builds.
    if(teleport::YieldFlatHold(-1,apiPending.load(std::memory_order_acquire))) {Cancel("explicit destination queued");swallow=false;return;}
    if(!countdown.due(GetTickCount64())) return;
    auto* client=GameClient(app);
    if(!client||at<void*>(client,kClientWorld)!=world) {Cancel("dispatch world mismatch");return;}
    auto target=countdown.target;auto level=countdownLevel;auto name=countdownName;
    Cancel(); // one dispatch per click, including across subsequent frames
    Dispatch(client,target,level,name);
}
// Queues the local player's teleport to target, as a finished map hold does.
void Dispatch(void* client,teleport::Destination target,teleport::Level level,std::string name) {
    teleport::travel::SetClient(client);
    uint32_t entity=(at<uint32_t>(client,kClientHandle)&0x3f)+1;
    if(watching.nonce){teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::InProgress),2000);return;}
    uint64_t now=GetTickCount64();
    watching={client,at<void*>(client,kClientWorld),0,now+500,now+35000,entity};
    watching.pin=target.y>0;watching.name=name;
    auto submitted=teleport::travel::SubmitLocal(entity,target,level);
    if(submitted==teleport::travel::Submission::queued)watching.nonce=teleport::travel::Latest(entity).nonce;
    else if(submitted==teleport::travel::Submission::rejected) {
        watching={};teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::HostBusy),4000);return;
    } else {
        auto hostMod=CheckHost(client,at<void*>(client,kClientWorld));
        if(hostMod!=HostMod::present){
            watching={};
            teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(hostMod==HostMod::checking?teleport::text::StillChecking:teleport::text::ServerMissing),6000);
            return;
        }
        auto account=teleport::LocalAccount();
        if(!account){watching={};teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::NoAccount),5000);return;}
        static uint64_t lastNonce=0;lastNonce=now>lastNonce?now:lastNonce+1;
        watching.nonce=lastNonce;watching.remote=true;
        teleport::travel::TrackRemote(watching.nonce,account);
        // A dungeon map's target needs a host that takes levels: the surface there is the dungeon's roof or a drop
        // beside it (a surface landing from a dungeon map killed the player, 2026-11-25), so older hosts get none.
        // Hosts without pin support get the surface request for a pin.
        if(level&&(!teleport::travel::HostTakesLevels()||(level.beside&&!teleport::travel::HostTakesBeside()))) {
            watching={};
            teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::LevelsUnsupported),7000);
            return;
        }
        watching.pin=target.y>0&&(level||teleport::travel::HostTakesPins());watching.name=watching.pin||level?name:std::string();
        char text[160];int len=level?
            sprintf_s(text,"/mt%c %llu %lld %lld %lld %lld",level.close&&teleport::travel::HostTakesClose()?'5':level.beside?'4':'3',watching.nonce,target.x,level.low,level.high,target.z):
            watching.pin?
            sprintf_s(text,"/mt2 %llu %lld %lld %lld",watching.nonce,target.x,target.y,target.z):
            sprintf_s(text,"/mt1 %llu %lld %lld",watching.nonce,target.x,target.z);
        if(len<=0)return;
        SendLine(client,{text,size_t(len)});
    }
    // Shift-only confirmation needs no Ctrl-release delay before returning to play.
    alignas(8) uint8_t openPlay[0x410]{};openPlay[0]=0x01;openPlay[1]=1;dispatch(client,openPlay);
    char queued[180];
    sprintf_s(queued,"Map Teleport: travel request queued at %.2f, %.2f; waiting for host terrain resolution",
              double(target.x)/4294967296.0,double(target.z)/4294967296.0);
    Log(queued);
}
#ifdef MAP_TELEPORT_DEV
// Dev builds only: greeneye\map-teleport\portrait-test.txt plays a prank script's three lines and
// the prank's thank-you with the host's reactions, 7 s each, without any teleport. The file's
// first character picks the script (0, 1 or 2; anything else: 0).
void PortraitTest() {
    using namespace teleport;
    static int step=-1;static unsigned scenario=0;static uint64_t next=0,poll=0;
    auto now=GetTickCount64();
    if(step<0){
        auto* host=greeneye::Host();
        if(now<poll||!host||!host->modDir)return;
        poll=now+1000;
        auto path=std::wstring(host->modDir)+L"portrait-test.txt";
        if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)return;
        char first=0;
        FILE* f=nullptr;if(!_wfopen_s(&f,path.c_str(),L"rb")&&f){first=char(fgetc(f));fclose(f);}
        if(!DeleteFileW(path.c_str()))return;
        scenario=first>='0'&&first<='2'?unsigned(first-'0'):0;
        step=0;next=0;char line[80];sprintf_s(line,"Map Teleport: portrait test, script %u",scenario);Log(line);
    }
    if(now<next)return;
    if(step>=4){step=-1;return;}
    popup::Show(popup::Say(text::Title),step<3?text::ScenarioLine(popup::Language(),scenario,unsigned(step)):popup::Say(text::PrankThankYou),7000,true,
        popup::PrankMood(scenario,unsigned(step)));
    ++step;next=now+7000;
}
#endif
void StatusFrame(void* app) {
    using namespace teleport;
#ifdef MAP_TELEPORT_DEV
    PortraitTest();
#endif
    auto current=GameClient(app);
    auto currentWorld=current?at<void*>(current,kClientWorld):nullptr;
    travel::SetClient(currentWorld?current:nullptr);
    // A new session can reuse the old client and world addresses, so forget the old host here.
    if(!currentWorld){watching={};link={};popup::Clear();return;}
    uint32_t entity=(at<uint32_t>(current,kClientHandle)&0x3f)+1;
    if(watching.nonce&&(watching.client!=current||watching.world!=currentWorld)){watching={};travel::TrackRemote(0,LocalAccount());popup::Clear();}
    auto hostMod=CheckHost(current,currentWorld);
    auto send=[&](const char* text){if(hostMod==HostMod::present)SendLine(current,text);};
    if(!watching.nonce) {
        auto local=travel::LocalStatus(entity),remote=travel::RemoteStatus();
        auto active=local.protection&&!Finished(local)?local:remote;
        if(active.nonce&&active.protection&&!Finished(active))watching={current,currentWorld,active.nonce,0,GetTickCount64()+35000,entity,active.nonce==remote.nonce};
        else {
            static uint64_t discovery=0;
            if(GetTickCount64()>=discovery){discovery=GetTickCount64()+2000;send("/mtp1 0");}
            return;
        }
    }
    auto now=GetTickCount64();Status status{watching.nonce};
    if(watching.remote) {
        status=travel::RemoteStatus();
        if(!Finished(status)&&now>=watching.nextPoll&&now<watching.deadline) {
            watching.nextPoll=now+500;
            char text[64];auto ack=travel::ClientProtectionAck();
            if(status.protection&&ack)sprintf_s(text,"/mta1 %llu %u",watching.nonce,ack);
            else sprintf_s(text,"/mtp1 %llu",watching.nonce);
            send(text);
        }
    } else {
        status=travel::LocalStatus(watching.entity);
        if(status.nonce!=watching.nonce)status.phase=NoticePhase::failed;
    }
    watching.prank=watching.prank||status.protection;
    if(status.phase!=watching.shown||status.countdown!=watching.countdown)watching.deadline=now+35000;
    if(!Finished(status)&&now>=watching.deadline) {
        popup::Show(popup::Say(text::Title),popup::Say(status.phase==NoticePhase::waiting?text::SlowPreparing:text::NoArrival),6000);
        if(status.protection){watching.deadline=now+35000;return;}
        watching={};travel::TrackRemote(0,LocalAccount());return;
    }
    if(status.phase!=watching.shown||status.countdown!=watching.countdown) {
        watching.shown=status.phase;watching.countdown=status.countdown;
        std::string_view message;char countdownText[320]{};
        switch(status.phase) {
            case NoticePhase::waiting:
                if(!watching.name.empty()){sprintf_s(countdownText,popup::Say(text::PreparingNamed),watching.name.c_str());message=countdownText;}
                else message=popup::Say(watching.pin?text::PreparingPin:text::Preparing);
                break;
            case NoticePhase::countdown:sprintf_s(countdownText,popup::Say(text::Countdown),status.countdown);message=countdownText;break;
            case NoticePhase::scenic:message=text::ScenarioLine(popup::Language(),status.scenario,0);break;
            case NoticePhase::problem:message=text::ScenarioLine(popup::Language(),status.scenario,1);break;
            case NoticePhase::correction:message=text::ScenarioLine(popup::Language(),status.scenario,2);break;
            case NoticePhase::returning:break; // Keep the preceding text; do not restart its typewriter.
            case NoticePhase::complete:message=popup::Say(watching.prank?text::PrankThankYou:text::ThankYou);break;
            case NoticePhase::failed:message=popup::Say(text::Failed);break;
            case NoticePhase::cancelled:message=popup::Say(text::Cancelled);break;
            case NoticePhase::ascending:popup::Clear();break;
            default:break;
        }
        uint64_t displayMs=Finished(status)?(watching.prank?8000:4000):7000;
        if(status.phase==NoticePhase::countdown)displayMs=2000;
        else if(status.phase==NoticePhase::problem)displayMs=problemMs;
        else if(status.phase==NoticePhase::scenic)displayMs=scenicMs;
        else if(status.phase==NoticePhase::correction)displayMs=correctionMs;
        // The prank's host reacts to each beat of its script (popup::PrankMood).
        unsigned beat=status.phase==NoticePhase::problem?1:status.phase==NoticePhase::correction?2:status.phase==NoticePhase::complete?3:0;
        auto mood=watching.prank?popup::PrankMood(status.scenario,beat):popup::Mood::none;
        if(!message.empty())popup::Show(popup::Say(text::Title),std::string(message),displayMs,status.phase!=NoticePhase::countdown,mood);
    }
    if(Finished(status)){watching={};travel::TrackRemote(0,LocalAccount());}
}
void ResetWatching(){watching={};} // (out of SafeStatus: Watching holds a string, and __try can't unwind one)
void SafeStatus(void* app){__try{StatusFrame(app);}__except(EXCEPTION_EXECUTE_HANDLER){ResetWatching();Log("Map Teleport: notice tracking failed; active protection retained");}}
void SafeEnd(void* app) {__try {EndFrame(app);ApiFrame(app);} __except(EXCEPTION_EXECUTE_HANDLER) {Cancel();broken=true;Log("Map Teleport: dispatch disabled after invalid game state");}}
void LoopHook(void* app) {
    greeneye::Lease lease;
    if(!lease) {nextLoop(app);return;}
    // This consumes UI commands; the map is drawn BETWEEN calls, not inside this function.
    ReadBindings();
    auto& controls=kiln_controls::link;
    if(controls.Poll("map-teleport")) {
        controls.Field(1,controls.enabled);
        bool show=teleport::popup::Banners();
        if(controls.Field(2,show) && WritePrivateProfileStringW(L"Messages",L"ShowBanners",show?L"true":L"false",iniWide.c_str()))
            teleport::popup::Banners(show);
        controls.Key(0,fileTravel,travelBinding);
        controls.Done();
    }
    currentApp=app;
    nextLoop(app); SafeStatus(app); SafeEnd(app); ++frame;
}
void DrawPopup(){__try{teleport::popup::Draw();}__except(EXCEPTION_EXECUTE_HANDLER){teleport::popup::Clear();Log("Map Teleport: native notice rendering failed");}}
void PlayHook(void* self){greeneye::Lease lease;if(lease)DrawPopup();nextPlay(self);}
// A refusal (a teleport still running) keeps the mod running: the loader asks again next frame.
bool Prepare(){paused=true;Cancel();if(watching.nonce||!teleport::travel::Prepare()){paused=false;return false;}teleport::popup::Clear();return true;}
bool Ready(){return true;}
void Resume(){paused=false;lastDown=true;lastPad=true;teleport::travel::Resume();}
}
GREENEYE_MOD_START {
    if(!greeneye::HostHasHooks(host)||!host->find||!host->read) return false;
    greeneye::UseHost(host);
    kiln_controls::Storage(host->modDir,"map-teleport");
    kiln_controls::Import(L"map-teleport.ini");
    kiln_controls::Import(L"map-teleport-history.txt");
    bool serverSide=host->side==kGreeneyeServer;
    // Every game value is found in this build by the layout table; a feature whose values are missing is off.
    {
        layout::Table table(layout::GameSource(host,[](const char* line){Log(line);}),"Embervale Teleport");
        if(serverSide)emb_layout::ResolveServer(table);else emb_layout::ResolveClient(table);
        table.Report();
    }
    if(!E.travel||!E.protection){Log("Map Teleport: teleport is off in this game version (see the layout lines above)");return false;}
    if(!greeneye::ClaimProcess(L"MapTeleport",host)) return false;
    if(host->modDir&&default_ini::WriteIfMissing(kiln_controls::saves+L"map-teleport.ini"))Log("Map Teleport: map-teleport.ini was missing; wrote the defaults");
    if(!teleport::protection::Init(host)){Log("Map Teleport: protection bindings unavailable; disabled");return false;}
    if(!teleport::travel::Init(host)) {Log("Map Teleport: host bindings unavailable; disabled");return false;}
    if(serverSide) {Log("Embervale Teleport 1.1.18: server companion loaded");return true;}
    if(!E.map_){Log("Map Teleport: the map hold is off in this game version; no UI hooks installed");return false;}
    root=E.root;
    if(!E.notice||!teleport::popup::Init(host,root))Log("Map Teleport: notices are off in this game version");
    if(host->modDir) {
        iniWide=kiln_controls::saves+L"map-teleport.ini";
        char narrow[MAX_PATH*3]{};
        WideCharToMultiByte(CP_ACP,0,iniWide.c_str(),-1,narrow,sizeof(narrow),nullptr,nullptr);
        iniNarrow=narrow;
        ReadBindings();
    }
    // cmp byte [rdi+allowed],0 / jne / cmp byte [rdx+1],4 in the chat command.
    textChatAllowed=int32_t(E.chatAllowed);
    if(!textChatAllowed)Log("Map Teleport: chat permission check not found; remote teleport needs text chat on the server");
    dispatch=reinterpret_cast<DispatchFn>(E.send);
    commandsOk=E.remote;
    if(!commandsOk)Log("Map Teleport: requests to the host are off in this game version");
    draw=reinterpret_cast<DrawFn>(E.image);updateView=reinterpret_cast<ViewFn>(E.view);
    auto mapTail=E.map,loop=E.loop,play=E.play;
    nextMap=reinterpret_cast<MapFn>(host->hook(mapTail,reinterpret_cast<void*>(MapHook),16,nullptr,0));
    nextLoop=reinterpret_cast<LoopFn>(host->hook(loop,reinterpret_cast<void*>(LoopHook),13,nullptr,0));
    nextPlay=reinterpret_cast<LoopFn>(host->hook(play,reinterpret_cast<void*>(PlayHook),18,nullptr,0));
    if(!nextMap||!nextLoop||!nextPlay) {paused=true;Log("Map Teleport: hook installation failed");return false;}
    Log("Embervale Teleport 1.1.18: Shift+hold left mouse on world map for one second; early release cancels; no release delay");return true;
}
// Dev tools: teleport the local player to world x / z (metres), landing like a map hold. 1 = queued.
extern "C" __declspec(dllexport) int MapTeleportRequest(double x,double z) {
    if(!(x>=0&&x<=10240&&z>=0&&z<=10240)) return 0;
    apiTarget={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)};apiLevel={};
    apiPending.store(true,std::memory_order_release);
    return 1;
}
// The Worst Map Mod's live view (the real game seen from above): teleport the local player to the spot its pointer is
// on, x / y / z in metres with y the height of the surface there. Lands as a spot on a dungeon map does: on the floor
// found 3 m under to 4 m over that height, never on a roof above it. 1 = queued.
extern "C" __declspec(dllexport) int MapTeleportRequestAt(double x,double y,double z) {
    if(!(x>=0&&x<=10240&&z>=0&&z<=10240&&y>0&&y<100000)) return 0;
    if(!kiln_controls::link.enabled||paused||broken||apiPending.load(std::memory_order_acquire)) return 0;
    constexpr int64_t metre=4294967296LL;
    const int64_t at=int64_t(y*4294967296.0);
    // (1.5 m under to 2.5 m over: the height is the surface the view's own ray met, so the band only has to allow
    // for a step; 3 m under took the room's floor for a chest's ledge 2 m over it, 2026-11-29)
    apiTarget={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)};apiLevel={at-3*metre/2,at+5*metre/2};
    {char line[160];sprintf_s(line,"Map Teleport: live view asks for the spot %.1f, %.1f, %.1f",x,y,z);Log(line);}
    apiPending.store(true,std::memory_order_release);
    return 1;
}
// The live view's pointer on a pin (a chest, a beacon, a pad): to the pin as a hold on it on the map goes, the floor
// 12 m under to 3 m over its height, and with beside set landing beside it, not on it. 1 = queued.
extern "C" __declspec(dllexport) int MapTeleportRequestPin(double x,double y,double z,int beside) {
    if(!(x>=0&&x<=10240&&z>=0&&z<=10240&&y>0&&y<100000)) return 0;
    if(!kiln_controls::link.enabled||paused||broken||apiPending.load(std::memory_order_acquire)) return 0;
    constexpr int64_t metre=4294967296LL;
    const int64_t at=int64_t(y*4294967296.0);
    apiTarget={int64_t(x*4294967296.0),at,int64_t(z*4294967296.0)};apiLevel={at-12*metre,at+3*metre,beside!=0,beside==2}; // (2: a chest, close beside it)
    {char line[160];sprintf_s(line,"Map Teleport: live view asks for the pin at %.1f, %.1f, %.1f%s",x,y,z,beside?" (beside it)":"");Log(line);}
    apiPending.store(true,std::memory_order_release);
    return 1;
}
// The live view's hold, as a hold on the map: kind 0 a spot of ground at its height (the floor 1.5 m under to 2.5 m
// over it), 1 a pin (beside it, the floor 12 m under to 3 m over its height); name the pin's name (or none), place
// the dungeon's (or none), for the notices ("Wooden Chest in Ancient Spire", as from the dungeon map). 1 = queued.
extern "C" __declspec(dllexport) int MapTeleportRequestLive(double x,double y,double z,int kind,const char* name,const char* place) {
    if(!(x>=0&&x<=10240&&z>=0&&z<=10240&&y>0&&y<100000)) return 0;
    if(!kiln_controls::link.enabled||paused||broken||apiPending.load(std::memory_order_acquire)) return 0;
    constexpr int64_t metre=4294967296LL;
    const int64_t at=int64_t(y*4294967296.0);
    if(kind==1||kind==2){apiTarget={int64_t(x*4294967296.0),at,int64_t(z*4294967296.0)};apiLevel={at-12*metre,at+3*metre,true,kind==2};}
    else {apiTarget={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)};apiLevel={at-3*metre/2,at+5*metre/2};}
    std::string pin=name?NoDash(name):std::string(),where=place?NoDash(place):std::string();
    apiName=pin.empty()?where:where.empty()?pin:PinInDungeon(pin,where);
    {char line[260];sprintf_s(line,"Map Teleport: live view asks for the %s at %.1f, %.1f, %.1f (%.120s)",kind==2?"chest":kind==1?"pin":"spot",x,y,z,apiName.c_str());Log(line);}
    apiPending.store(true,std::memory_order_release);
    return 1;
}
// Separate export so older builds never interpret a chest as bare ground.
extern "C" __declspec(dllexport) int MapTeleportRequestLiveChest(double x,double y,double z,const char* name,const char* place) {
    return MapTeleportRequestLive(x,y,z,2,name,place);
}
GREENEYE_MOD_HOT {static const GreeneyeHot api{sizeof(GreeneyeHot),Prepare,Ready,Resume};return &api;}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {if(reason==DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);return TRUE;}
