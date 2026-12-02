#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <string_view>
#include <atomic>
#include <xinput.h>
#include <tlhelp32.h>
#include "greeneye.h"
#include "countdown.h"
#include "travel.h"
#include "settings.h"
#include "input_binds.h"
#include "protocol.h"
#include "popup.h"
#include "identity.h"
#include "journey.h"
#include "protection.h"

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
    auto ui=app?at<void*>(app,0x358e0):nullptr;
    return ui?at<void*>(ui,0x1b8):nullptr;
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
} watching;
void Log(const char* message) {greeneye::Host()->log(message);}
bool Down(int key) {return greeneye::input::KeyDown(key);}
bool Cursor(float& x,float& y) {
    HWND w=GetForegroundWindow(); DWORD pid=0; GetWindowThreadProcessId(w,&pid);
    POINT p{}; RECT r{};
    if(pid!=GetCurrentProcessId()||!GetCursorPos(&p)||!ScreenToClient(w,&p)||!GetClientRect(w,&r)||r.right<=0||r.bottom<=0||p.x<0||p.y<0||p.x>=r.right||p.y>=r.bottom) return false;
    x=p.x*(1080.f/r.bottom); y=p.y*(1080.f/r.bottom); return true;
}
void SendLine(void* client,std::string_view text) {
    alignas(8) uint8_t command[0x410]{};command[0]=0x78;command[1]=teleport::kChatType;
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
        ++link.asked;link.helloAt=now+6000;SendLine(client,teleport::kHello);SendLine(client,teleport::kHello2);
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
// Travel's Pad: part ([Keys] Travel, or [Controller] Button) for one second travels to the middle of
// the map view, which the left stick pans; the game keeps no controller pointer on the map. By default
// LT+RT: the game's zoom buttons. The map zooms in during the hold but keeps its centre, the target. Y,
// the default before, is also the game's Fast Travel on the map, so a file with Button=Y gets LT+RT too.
// [Keys] are read again when the .ini changes.
namespace inp=greeneye::input;
inp::Binding travelBinding=inp::MakeBinding("Shift+Mouse1, Pad:LT+RT"),cancelBinding=inp::MakeBinding("Esc, Mouse2");
std::wstring iniWide;std::string iniNarrow;inp::FileWatch iniWatch;
void ReadBindings() {
    if(iniNarrow.empty()||!iniWatch.Changed(iniNarrow.c_str()))return;
    inp::Binding fallback=inp::MakeBinding("Shift+Mouse1, Pad:LT+RT");
    if(const unsigned button=teleport::ReadControllerButton(iniWide.c_str());!button)fallback.padCount=0; // Off
    else if(button!=XINPUT_GAMEPAD_Y){fallback.pads[0]=inp::PadChord{};fallback.pads[0].buttons=uint16_t(button);}
    auto read=[&](const char* name,const inp::Binding& base,const char* written,inp::Binding& out) {
        char text[128]{};std::string why;
        if(!GetPrivateProfileStringA("Keys",name,"",text,sizeof(text),iniNarrow.c_str()))WritePrivateProfileStringA("Keys",name,written,iniNarrow.c_str());
        if(!inp::ParseBinding(text,base,out,&why)){char line[200];sprintf_s(line,"Map Teleport: [Keys] %s: '%s' is not a key or button this mod knows",name,why.c_str());Log(line);}
    };
    read("Travel",fallback,"Shift+Mouse1",travelBinding);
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
// The Worst Map Mod picks the hovered pin itself (its own icons, and the game's with its own hit test) and clears the
// game's hover field, so it is asked first through its MapHoveredIcon export: 1 a pin with its position, 0 none, -1 no
// map mod with that export (then the game's hover fields count). Each loaded copy is asked (hot reload keeps old ones
// loaded; only the running one answers 1).
int MapModPin(teleport::Destination& out) {
    using HoveredIcon=int(*)(double*);
    int answer=-1;
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetCurrentProcessId());
    if(snapshot==INVALID_HANDLE_VALUE)return -1;
    MODULEENTRY32W module{};module.dwSize=sizeof module;
    if(Module32FirstW(snapshot,&module))do {
        auto fn=reinterpret_cast<HoveredIcon>(GetProcAddress(module.hModule,"MapHoveredIcon"));
        if(!fn)continue;
        if(answer<0)answer=0;
        double xyz[3]{};
        if(fn(xyz)==1&&std::isfinite(xyz[0])&&std::isfinite(xyz[1])&&std::isfinite(xyz[2])&&xyz[0]>=0&&xyz[1]>0&&xyz[2]>=0&&xyz[0]<100000&&xyz[1]<100000&&xyz[2]<100000) {
            out={int64_t(xyz[0]*4294967296.0),int64_t(xyz[1]*4294967296.0),int64_t(xyz[2]*4294967296.0)};answer=1;break;
        }
    } while(Module32NextW(snapshot,&module));
    CloseHandle(snapshot);
    return answer;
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
void LogStart(const char* how,const teleport::Destination& target,bool pin) {
    char line[160];
    if(pin)sprintf_s(line,"Map Teleport: countdown started (%s, map pin %.1f, %.1f, %.1f)",how,double(target.x)/4294967296.0,double(target.y)/4294967296.0,double(target.z)/4294967296.0);
    else sprintf_s(line,"Map Teleport: countdown started (%s, %.1f, %.1f)",how,double(target.x)/4294967296.0,double(target.z)/4294967296.0);
    Log(line);
}
bool MapFrame(void* widget,uint8_t* state) {
    if(paused||broken) return false;
    bool consecutive=seen+1==frame || seen==frame;
    seen=frame;
    ReadBindings();
    float x=0,y=0; bool chord=false; bool focused=Cursor(x,y), down=TravelKeyDown(&chord), pad=PadDown()&&Foreground();
    if(!consecutive) {Cancel("map frame gap");lastDown=down;lastPad=pad;swallow=false;}
    bool clicked=down&&!lastDown; lastDown=down;
    bool pressed=pad&&!lastPad; lastPad=pad;
    if(padHold) {if(!pad) Cancel("controller button released");} // early release cancels
    else if(!down) Cancel("mouse released in map");
    if(CancelDown(padHold)||(!padHold&&!focused)) {Cancel("map focus or cancel key");if(!pressed)return false;}
    auto* client=GameClient(currentApp);
    auto* currentWorld=client?at<void*>(client,0x480af0):nullptr;
    auto* view=state?at<uint8_t*>(state,8):nullptr;
    if(!currentWorld||!view) {Cancel("missing world or view");return false;}
    if(countdown.active&&(owner!=state||world!=currentWorld)) Cancel("map owner or world changed");
    float ox=at<float>(view,0x1c8)+at<float>(view,0x188)-at<float>(view,0x1d0);
    float oy=at<float>(view,0x1cc)+at<float>(view,0x18c)-at<float>(view,0x1d4);
    float zoom=at<float>(view,0x10),width=at<float>(view,0x38),height=at<float>(view,0x3c);
    if(clicked&&chord&&focused&&!countdown.active) {
        teleport::Destination target{};
        bool pin=PinTarget(state,target);
        if(pin||teleport::Convert(x,y,ox,oy,zoom,width,height,target)) {
            countdown.start(GetTickCount64(),target); owner=state;world=currentWorld;swallow=true;
            LogStart("mouse",target,pin);
        }
    } else if(pressed&&!CancelDown(true)&&!countdown.active) {
        teleport::Destination target{};
        bool pin=PinTarget(state,target);
        if(pin||teleport::MapCentre(at<float>(view,0x30),at<float>(view,0x34),width,height,target)) {
            countdown.start(GetTickCount64(),target); owner=state;world=currentWorld;padHold=true;
            LogStart(pin?"controller":"controller, map centre",target,pin);
        }
    }
    bool block=countdown.active||swallow;
    if(block) {
        at<uint8_t>(state,0xf8)=0; at<uint64_t>(state,0x542e8)=0;at<uint64_t>(state,0x28)=0;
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
void Dispatch(void* client,teleport::Destination target);
// MapTeleportRequest (dev tools: the MCP bridge) leaves a target here; the command loop sends it next frame.
std::atomic<bool> apiPending{false};
teleport::Destination apiTarget{};
void ApiFrame(void* app) {
    if(!apiPending.load(std::memory_order_acquire)) return;
    apiPending.store(false,std::memory_order_relaxed);
    auto* client=GameClient(app);
    if(paused||broken||!client||!at<void*>(client,0x480af0)) {Log("Map Teleport: requested teleport dropped (no world)");return;}
    Log("Map Teleport: teleport requested by a dev tool");
    Dispatch(client,apiTarget);
}
void EndFrame(void* app) {
    if(paused||broken) {Cancel();return;}
    float x,y;
    // Recheck LMB here too: it can be released between map rendering and dispatch.
    if(seen!=frame) {Cancel("dispatch without map frame");return;}
    if(padHold){if(!PadDown()||!Foreground()||CancelDown(true)) {Cancel("dispatch focus, controller release or cancel key");return;}}
    else if(!Cursor(x,y)||!TravelKeyDown()||CancelDown(false)) {Cancel("dispatch focus, key release or cancel key");return;}
    if(!countdown.due(GetTickCount64())) return;
    auto* client=GameClient(app);
    if(!client||at<void*>(client,0x480af0)!=world) {Cancel("dispatch world mismatch");return;}
    auto target=countdown.target;
    Cancel(); // one dispatch per click, including across subsequent frames
    Dispatch(client,target);
}
// Queues the local player's teleport to target, as a finished map hold does.
void Dispatch(void* client,teleport::Destination target) {
    teleport::travel::SetClient(client);
    uint32_t entity=(at<uint32_t>(client,0x46a154)&0x3f)+1;
    if(watching.nonce){teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::InProgress),2000);return;}
    uint64_t now=GetTickCount64();
    watching={client,at<void*>(client,0x480af0),0,now+500,now+35000,entity};
    auto submitted=teleport::travel::SubmitLocal(entity,target);
    if(submitted==teleport::travel::Submission::queued)watching.nonce=teleport::travel::Latest(entity).nonce;
    else if(submitted==teleport::travel::Submission::rejected) {
        watching={};teleport::popup::Show(teleport::popup::Say(teleport::text::Title),teleport::popup::Say(teleport::text::HostBusy),4000);return;
    } else {
        auto hostMod=CheckHost(client,at<void*>(client,0x480af0));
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
        // Hosts without pin support (older Embervale Teleport) get the surface request.
        char text[128];int len=target.y>0&&teleport::travel::HostTakesPins()?
            sprintf_s(text,"/mt2 %llu %lld %lld %lld",watching.nonce,target.x,target.y,target.z):
            sprintf_s(text,"/mt1 %llu %lld %lld",watching.nonce,target.x,target.z);
        if(len<=0)return;
        SendLine(client,{text,size_t(len)});
    }
    // Shift-only confirmation needs no Ctrl-release delay before returning to play.
    alignas(8) uint8_t openPlay[0x410]{};openPlay[0]=0x01;openPlay[1]=1;dispatch(client,openPlay);
    Log("Map Teleport: travel request queued; waiting for host terrain resolution");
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
    auto currentWorld=current?at<void*>(current,0x480af0):nullptr;
    travel::SetClient(currentWorld?current:nullptr);
    // A new session can reuse the old client and world addresses, so forget the old host here.
    if(!currentWorld){watching={};link={};popup::Clear();return;}
    uint32_t entity=(at<uint32_t>(current,0x46a154)&0x3f)+1;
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
        std::string_view message;char countdownText[96]{};
        switch(status.phase) {
            case NoticePhase::waiting:message=popup::Say(text::Preparing);break;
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
void SafeStatus(void* app){__try{StatusFrame(app);}__except(EXCEPTION_EXECUTE_HANDLER){watching={};Log("Map Teleport: notice tracking failed; active protection retained");}}
void SafeEnd(void* app) {__try {EndFrame(app);ApiFrame(app);} __except(EXCEPTION_EXECUTE_HANDLER) {Cancel();broken=true;Log("Map Teleport: dispatch disabled after invalid game state");}}
void LoopHook(void* app) {
    greeneye::Lease lease;
    if(!lease) {nextLoop(app);return;}
    // This consumes UI commands; the map is drawn BETWEEN calls, not inside this function.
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
    auto* exe=reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(exe+reinterpret_cast<IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    bool serverSide=host->side==kGreeneyeServer;
    // Every hook and call is found by signature, and bindings that do not match turn the mod off.
    // Other builds (patches, repacks with a changed header) run when the signatures match.
    if(nt->FileHeader.TimeDateStamp!=(serverSide?0x6b0e847bu:0x6b0edfc6u) || nt->OptionalHeader.SizeOfImage!=(serverSide?0x1dfd000u:0x2a7c000u)) {
        char line[160];sprintf_s(line,"Map Teleport: untested game build (stamp %08lx, size %lx); running if its signatures match",
            nt->FileHeader.TimeDateStamp,nt->OptionalHeader.SizeOfImage);Log(line);
    }
    if(!greeneye::ClaimProcess(L"MapTeleport",host)) return false;
    if(!teleport::protection::Init(host)){Log("Map Teleport: protection bindings unavailable; disabled");return false;}
    if(!teleport::travel::Init(host)) {Log("Map Teleport: host bindings unavailable; disabled");return false;}
    if(serverSide) {Log("Embervale Teleport 1.1.14: server companion loaded");return true;}
    auto mapTail=host->find("48 8D AC 24 ?? F8 FF FF 48 81 EC ?? 08 00 00 48 8B 05 ?? ?? ?? ?? 4C 8B ?? 4C 8B ?? 08 33 C9 48 8B F2",nullptr);
    auto loop=host->find("40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1 48 81 EC A8 00 00 00 48 8D 81 B8 55 03 00",nullptr);
    auto send=host->find("4C 8B DC 55 56 57 49 8D AB ?? ?? FF FF 48 81 EC ?? ?? 00 00 0F B6 02 48 8B F2 FF C8",nullptr);
    auto image=host->find("4D 8B 09 45 8B 00 E9 ?? ?? ?? ?? CC",nullptr);
    auto view=host->find("48 8B C4 48 89 58 20 55 56 57 41 56 41 57 48 8D 68 98 48 81 EC 40 01 00 00",nullptr);
    auto play=host->find("4C 8B DC 55 49 8D AB E8 FD FF FF 48 81 EC 10 03 00 00",nullptr);
    if(!mapTail||!loop||!send||!image||!view||!play) {Log("Map Teleport: unsupported game signatures; no UI hooks installed");return false;}
    int32_t displacement=0;host->read(mapTail+0x12,&displacement,4);
    root=reinterpret_cast<void**>(mapTail+0x16+displacement);
    if(!teleport::popup::Init(host,root)){Log("Map Teleport: native notice bindings unavailable");return false;}
    if(host->modDir) {
        iniWide=std::wstring(host->modDir)+L"\\map-teleport.ini";
        char narrow[MAX_PATH*3]{};
        WideCharToMultiByte(CP_ACP,0,iniWide.c_str(),-1,narrow,sizeof(narrow),nullptr,nullptr);
        iniNarrow=narrow;
        ReadBindings();
    }
    // cmp byte [rdi+allowed],0 / jne / cmp byte [rdx+1],4 in the chat command (0x78).
    if(auto check=host->find("80 BF ?? ?? ?? ?? 00 75 ?? 80 7A 01 04",nullptr))host->read(check+2,&textChatAllowed,4);
    if(textChatAllowed<=0||textChatAllowed>0x800000){textChatAllowed=0;Log("Map Teleport: chat permission check not found; remote teleport needs text chat on the server");}
    dispatch=reinterpret_cast<DispatchFn>(send);draw=reinterpret_cast<DrawFn>(image);updateView=reinterpret_cast<ViewFn>(view);
    nextMap=reinterpret_cast<MapFn>(host->hook(mapTail-16,reinterpret_cast<void*>(MapHook),16,nullptr,0));
    nextLoop=reinterpret_cast<LoopFn>(host->hook(loop,reinterpret_cast<void*>(LoopHook),13,nullptr,0));
    nextPlay=reinterpret_cast<LoopFn>(host->hook(play,reinterpret_cast<void*>(PlayHook),18,nullptr,0));
    if(!nextMap||!nextLoop||!nextPlay) {paused=true;Log("Map Teleport: hook installation failed");return false;}
    Log("Embervale Teleport 1.1.14: Shift+hold left mouse on world map for one second; early release cancels; no release delay");return true;
}
// Dev tools: teleport the local player to world x / z (metres), landing like a map hold. 1 = queued.
extern "C" __declspec(dllexport) int MapTeleportRequest(double x,double z) {
    if(!(x>=0&&x<=10240&&z>=0&&z<=10240)) return 0;
    apiTarget={int64_t(x*4294967296.0),0,int64_t(z*4294967296.0)};
    apiPending.store(true,std::memory_order_release);
    return 1;
}
GREENEYE_MOD_HOT {static const GreeneyeHot api{sizeof(GreeneyeHot),Prepare,Ready,Resume};return &api;}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {if(reason==DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);return TRUE;}
