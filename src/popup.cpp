#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "kiln_controls.h"
#include "popup.h"
#include "settings.h"
#include "layout_table.h"
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>
#include <wincodec.h>
#pragma comment(lib,"windowscodecs.lib")
#pragma comment(lib,"ole32.lib")

namespace teleport::popup {
namespace {
struct Text {const char* bytes;size_t length;uint64_t hash;};
Text MakeText(const char* s){Text t{s,strlen(s),0xcbf29ce484222325ull};for(size_t i=0;i<t.length;++i)t.hash=(t.hash^uint8_t(s[i]))*0x100000001b3ull;return t;}
template<class T>T& at(void* p,size_t n){return *reinterpret_cast<T*>(static_cast<uint8_t*>(p)+n);}
using Begin=void(*)(void*,uint64_t);using End=void(*)(void*);using Size=void(*)(void*,uint64_t);
using Layer=void*(*)(void*,const Text*,uint8_t,uint32_t,int32_t,uint32_t);
using Named=void*(*)(void*,const Text*);using Opaque=void*(*)(void*);
using Label=void(*)(uint8_t*,const Text*,const uint8_t*,uint8_t);
using DrawImage=void(*)(void*,const float*,const uint32_t*,const uint64_t*);
using LocaText=Text*(*)(Text*,uint32_t);LocaText loca{};
// FbUiLocaLinks (assets + 0x10) -> rpgTerms (+0x40) -> rarityLegendary (+0x1dd0): a 16-byte key.
#define kLocaLegendary size_t(emb_layout::E.locaLegendary) // keen::FbUiLocaRpgTerms.rarityLegendary, by name
std::atomic<int> forced{-1},detected{-1}; // -1: not known yet (English)
uint64_t nextDetect=0;
Begin begin{};End end{},endLayer{},endLabel{};Size size{};Layer layer{};Named named{};Opaque opaque{};Label label{};DrawImage draw{};
void** root=nullptr;
std::mutex mutex;std::string heading,body;uint64_t until=0,started=0,revealMs=0;bool ready=false;
std::atomic<bool> showBanners{true};
Mood hostMood=Mood::none;
uint64_t Pack(float x,float y){float xy[]={x,y};uint64_t value;memcpy(&value,xy,8);return value;}
struct Widget {alignas(16) uint8_t raw[0x80]{};void* handle(){return at<void*>(raw,8);}};
struct Box {
    Widget widget;
    Box(float x,float y,float w,float h){begin(widget.raw,0);size(widget.handle(),Pack(w,h));at<uint64_t>(widget.handle(),0x70)=Pack(x,y);}
    ~Box(){end(widget.raw);}
};
void Fill(Box& box,uint32_t color) {
    uint32_t image=0;struct Color {uint32_t rgba;float brightness;} c{color,1};uint64_t packed;memcpy(&packed,&c,8);
    draw(box.widget.raw,static_cast<float*>(static_cast<void*>(static_cast<uint8_t*>(box.widget.handle())+0x114)),&image,&packed);
}
void Line(const std::string& value,void* assets,uint32_t color,uint64_t visible=~uint64_t(0)) {
    auto text=MakeText(value.c_str());alignas(16) uint8_t buffer[0x400]{};
    label(buffer,&text,static_cast<uint8_t*>(assets)+emb_layout::E.smallText/*0x10bbc up to 11-04, 0x111e4 since*/,0);
    buffer[0x3d]=1;at<uint32_t>(buffer,0xb0)=color;at<float>(buffer,0xb4)=1;
    // Native EndLabel uses +0xa0 as its visible-glyph limit (normally -1).
    // Shape and measure the complete line once, then reveal glyphs without
    // changing its geometry, kerning, baseline or widget identity each frame.
    at<uint64_t>(buffer,0xa0)=visible;
    endLabel(buffer);
}
void Log(const char* s){if(auto* host=greeneye::Host())host->log(s);}
uint32_t Fnv1a32(const uint8_t* p,size_t n){uint32_t h=0x811c9dc5u;for(size_t i=0;i<n;++i)h=(h^p[i])*0x1000193u;return h;}
// The game's language can change while it runs; look at its word for "Legendary" once a second.
void DetectLanguage(void* assets) {
    auto now=GetTickCount64();
    if(!loca||!assets||now<nextDetect)return;
    nextDetect=now+1000;
    Text result=MakeText("");loca(&result,Fnv1a32(static_cast<uint8_t*>(assets)+kLocaLegendary,16));
    if(!result.bytes||!result.length)return;
    std::string word(result.bytes,(std::min)(result.length,size_t(64)));text::Lang lang;
    if(!text::Detect(word,lang)||int(lang)==detected.load())return;
    detected=int(lang);
    char line[160];sprintf_s(line,"Map Teleport: notices in %s (the game's \"Legendary\": %s)",text::kCodes[size_t(lang)],word.c_str());Log(line);
}
// From the layout table (layout_table.cpp).
template<class T>bool Bind(T& out,uint8_t* found){out=reinterpret_cast<T>(found);return out!=nullptr;}

// --- The host's portrait (as Hollow Halls Progression's loading pictures) ---
// The game's dynamic RGBA8 UI texture uploader: asked every frame with a stable key, it only
// refreshes a resident texture and returns its id; an evicted one is uploaded again.
struct TextureDesc {uint8_t flags,pad0[7];const void* pixels;uint64_t byteSize,keyLo,keyHi,keySub;uint32_t width,height;uint8_t format,pad1[7];};
static_assert(sizeof(TextureDesc)==0x40,"the uploader takes a 0x40-byte descriptor");
using UiCtx=void*(*)();using Upload=uint32_t(*)(void*,const TextureDesc*);
using DrawSub=void(*)(void*,const float*,uint32_t,uint64_t,uint64_t,uint64_t);
UiCtx uiCtx{};Upload upload{};DrawSub drawSub{};
const uint64_t textureSalt=GetTickCount64(); // a reloaded copy keys its own texture
struct Picture {uint32_t width{},height{};std::vector<uint8_t> rgba;};
constexpr const wchar_t* kPortraits[]={L"host-portrait.png",L"host-worried.png",L"host-sheepish.png",L"host-wink.png",L"host-alarmed.png",L"host-smug.png",L"host-puzzled.png"}; // Mood::smile on
std::mutex portraitMutex;Picture portraits[std::size(kPortraits)]; // decoded once, off the game thread
bool LoadRgba(const wchar_t* path,uint32_t& width,uint32_t& height,std::vector<uint8_t>& rgba) {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    IWICImagingFactory* factory{};IWICBitmapDecoder* decoder{};IWICBitmapFrameDecode* frame{};IWICFormatConverter* converter{};
    UINT w{},h{};
    bool ok=SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))&&
        SUCCEEDED(factory->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder))&&
        SUCCEEDED(decoder->GetFrame(0,&frame))&&SUCCEEDED(frame->GetSize(&w,&h))&&w&&h&&w<=2048&&h<=2048&&
        SUCCEEDED(factory->CreateFormatConverter(&converter))&&
        SUCCEEDED(converter->Initialize(frame,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    if(ok){rgba.resize(size_t(w)*h*4);ok=SUCCEEDED(converter->CopyPixels(nullptr,w*4,UINT(rgba.size()),rgba.data()));}
    if(converter)converter->Release();if(frame)frame->Release();if(decoder)decoder->Release();if(factory)factory->Release();
    if(SUCCEEDED(com))CoUninitialize();
    width=w;height=h;return ok;
}
uint32_t SafeUpload(void* repo,const TextureDesc* desc){__try{return upload(repo,desc);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}}
void* AssetRepo() {
    auto* ctx=uiCtx?static_cast<uint8_t*>(uiCtx()):nullptr;
    auto* a=ctx?at<uint8_t*>(ctx,0x10):nullptr;auto* b=a?at<uint8_t*>(a,0x58):nullptr;
    return b?at<void*>(b,0xe98):nullptr;
}
// The UI image id of the mood's portrait this frame (0: none), and its width / height. Every
// portrait is asked for while one shows, so a change of mood finds the next one resident: each
// upload spends the loader's session-long picture budget, so none should be evicted and sent again.
uint32_t PortraitImage(Mood mood,float& aspect) {
    if(!upload||!drawSub||mood==Mood::none)return 0;
    std::lock_guard guard(portraitMutex);
    void* repo=AssetRepo();if(!repo)return 0;
    uint32_t ids[std::size(kPortraits)]{};
    for(size_t i=0;i<std::size(kPortraits);++i) {
        auto& p=portraits[i];if(p.rgba.empty())continue;
        TextureDesc desc{};desc.pixels=p.rgba.data();desc.byteSize=p.rgba.size();
        desc.keyLo=0x454d42484f535431ull;desc.keyHi=textureSalt;desc.keySub=i+1;
        desc.width=p.width;desc.height=p.height;desc.format=0x25;
        ids[i]=SafeUpload(repo,&desc);
    }
    size_t want=size_t(mood)-size_t(Mood::smile);
    if(!ids[want])want=0; // that expression is missing: the smile
    if(!ids[want])return 0;
    aspect=float(portraits[want].width)/float(portraits[want].height);
    return ids[want];
}
uint64_t White(){struct {uint32_t rgba;float brightness;} c{0xffffffffu,1};uint64_t packed;memcpy(&packed,&c,8);return packed;}
float* RectOf(Box& box){return static_cast<float*>(static_cast<void*>(static_cast<uint8_t*>(box.widget.handle())+0x114));}
// The wrapped message, printed one character at a time without moving the words.
void Body(const std::string& message,const std::vector<std::string>& lines,size_t revealed,void* assets,float x,float y,float w) {
    size_t offset=0,before=0,counted=0; // bytes; code points before offset; bytes counted
    for(size_t i=0;i<lines.size();++i){
        offset=message.find(lines[i],offset);if(offset==std::string::npos)break;
        before+=Codepoints(std::string_view(message).substr(counted,offset-counted));counted=offset;
        auto length=Codepoints(lines[i]);
        auto count=revealed>before?(std::min)(length,revealed-before):0;
        {Box row(x,y+float(i)*30,w,30);Line(lines[i],assets,0xffffffff,count);}
        offset+=lines[i].size();
    }
}
}
bool Banners(){return showBanners;}
void Banners(bool on){showBanners=on;}
bool Init(const GreeneyeHost* host,void** uiRoot) {
    if(host->modDir){
        auto ini=kiln_controls::saves+L"map-teleport.ini";
        showBanners=ReadShowBanners(ini.c_str());forced=ReadLanguage(ini.c_str());
    }
    root=uiRoot;bool ok=true;
    using emb_layout::E;
    ok&=E.notice;
    ok&=Bind(begin,E.uiBegin);ok&=Bind(end,E.uiEnd);ok&=Bind(size,E.uiSize);ok&=Bind(layer,E.uiLayer);ok&=Bind(endLayer,E.uiEndLayer);
    ok&=Bind(named,E.uiNamed);ok&=Bind(opaque,E.uiOpaque);ok&=Bind(label,E.uiLabel);ok&=Bind(endLabel,E.uiEndLabel);ok&=Bind(draw,E.image);
    // Optional: without them the prank's notices show without the host's portrait.
    bool pictures=E.portrait&&Bind(uiCtx,E.uiCtx)&&Bind(upload,E.upload)&&Bind(drawSub,E.drawSub);
    if(!pictures)upload=nullptr;
    if(pictures&&host->modDir)std::thread([dir=std::wstring(host->modDir)]{
        for(size_t i=0;i<std::size(kPortraits);++i) {
            Picture p;
            if(!LoadRgba((dir+L"\\"+kPortraits[i]).c_str(),p.width,p.height,p.rgba)){
                char line[160];sprintf_s(line,"Map Teleport: %ls missing or unreadable; the prank shows %s",kPortraits[i],i?"the host's smile instead":"no portrait");Log(line);continue;
            }
            // The game blends UI pictures as premultiplied alpha: colour left in transparent pixels would glow.
            for(size_t k=0;k+3<p.rgba.size();k+=4)for(size_t c=0;c<3;++c)p.rgba[k+c]=uint8_t((p.rgba[k+c]*p.rgba[k+3]+127)/255);
            std::lock_guard guard(portraitMutex);portraits[i]=std::move(p);
        }
    }).detach();
    // Optional: without it the notices stay in English (or the ini's language).
    if(!E.words||!Bind(loca,E.loca))
        Log("Map Teleport: game text lookup not found; notices use English or [Messages] Language");
    ready=ok;return ok;
}
text::Lang Language(){int f=forced.load();if(f<0)f=detected.load();return text::Lang(f>=0?f:0);}
void Show(std::string title,std::string message,uint64_t durationMs,bool typewriter,Mood mood){
    if(!showBanners)return;
    std::lock_guard guard(mutex);heading=std::move(title);body=std::move(message);hostMood=mood;
    started=GetTickCount64();until=started+(std::min)(durationMs,60000ULL);
    revealMs=typewriter?(std::min)(uint64_t(Codepoints(body))*16,durationMs/2):0;
}
void Clear(){std::lock_guard guard(mutex);until=0;heading.clear();body.clear();}
bool Visible(){std::lock_guard guard(mutex);return ready&&GetTickCount64()<until;}
void DrawRing(float x,float y,float progress) {
    if(!ready)return;
    if(root&&*root)DetectLanguage(at<void*>(*root,emb_layout::E.bundle));
    auto name=MakeText("embervaleTeleportCursor");alignas(16) uint8_t frame[0x400]{};
    // Order 0x19: over The Worst Map Mod's overlay (0x16, drawn after this, whose dungeon maps are
    // opaque and covered the ring) and its cards (0x18).
    layer(frame,&name,1,0x19,-1,0);
    Widget parent;named(parent.raw,&name);opaque(parent.raw);
    for(int i=0;i<96;++i) {
        float angle=float(i)*6.28318530718f/96-1.57079632679f;
        Box dot(x+24*std::cos(angle)-2,y+24*std::sin(angle)-2,4,4);
        Fill(dot,float(i)/96<progress?0xff40dfff:0xd0303030);
    }
    end(parent.raw);endLayer(frame);
}
void Draw() {
    if(!ready||!root||!*root)return;
    DetectLanguage(at<void*>(*root,emb_layout::E.bundle));
    if(!showBanners)return;
    std::string title,message;size_t revealed=0;Mood mood=Mood::none; // revealed: in code points
    {std::lock_guard guard(mutex);auto now=GetTickCount64();if(now>=until)return;title=heading;message=body;mood=hostMood;
        auto total=Codepoints(message);revealed=revealMs?(std::min)(total,size_t((now-started)*total/revealMs)):total;}
    auto assets=at<void*>(*root,emb_layout::E.bundle);if(!assets)return;
    auto name=MakeText("embervaleTeleportNotice");alignas(16) uint8_t frame[0x400]{};
    layer(frame,&name,1,0x16,-1,0);
    Widget parent;named(parent.raw,&name);opaque(parent.raw);
    auto rect=static_cast<float*>(static_cast<void*>(static_cast<uint8_t*>(parent.handle())+0x114));
    float aspect=0;uint32_t picture=PortraitImage(mood,aspect);
    float width=(std::min)(picture?1000.f:840.f,rect[2]-40.f),left=(rect[2]-width)*.5f;
    if(picture&&width>500&&rect[3]>500) {
        // A visual-novel dialogue box at the bottom: the host's bust sits in its left end and her
        // head rises above the box, the title and text to her right.
        constexpr float kPortraitHeight=300;
        const float portraitWidth=kPortraitHeight*aspect,textLeft=left+portraitWidth+28,textWidth=width-portraitWidth-52;
        auto lines=Wrap(message,(std::max)(size_t(10),size_t(textWidth/14.f)));
        const float boxHeight=(std::max)(170.f,90+float(lines.size())*30),bottom=rect[3]-140,top=bottom-boxHeight;
        {Box background(left,top,width,boxHeight);Fill(background,0xf0201711);}
        {Box accent(left,top,width,3);Fill(accent,0xff68cce8);}
        {Box face(left+10,bottom-kPortraitHeight,portraitWidth,kPortraitHeight);
            drawSub(face.widget.raw,RectOf(face),picture,Pack(0,0),Pack(1,1),White());}
        {Box row(textLeft,top+20,textWidth,36);Line(title,assets,0xff68cce8);}
        Body(message,lines,revealed,assets,textLeft,top+66,textWidth);
    } else if(width>200) {
        auto lines=Wrap(message,(std::max)(size_t(10),size_t((width-48.f)/14.f)));
        {Box background(left,90,width,90+float(lines.size())*30);Fill(background,0xf0201711);}
        {Box accent(left,90,width,3);Fill(accent,0xff68cce8);}
        {Box row(left+24,110,width-48,36);Line(title,assets,0xff68cce8);}
        // Wrap the complete message first, keeping the window and words in
        // place while the body prints one character at a time.
        Body(message,lines,revealed,assets,left+24,156,width-48);
    }
    end(parent.raw);endLayer(frame);
}
}
