#pragma once
#include "countdown.h"
#include <charconv>
#include <cstdint>
#include <string_view>
namespace teleport {
// Chat entry type that carries the protocol lines. The game uses 0-4 (0 = player chat, 1-3 = pings
// and notices, 4 = system text); every server relays other values unchanged and the chat window
// does not draw them, so players and servers without the mod never see these lines.
inline constexpr uint8_t kChatType=255;
// Sent once by a remote client after joining; a modded host answers with kHelloReply.
// kHello2 is sent beside it: only hosts that take pin targets (/mt2) answer it, with kHelloReply2.
// Older hosts relay it as hidden chat and never answer, so the client keeps sending /mt1 to them.
inline constexpr std::string_view kHello="/mth1",kHelloReply="/mts1 0 hello";
inline constexpr std::string_view kHello2="/mth2",kHelloReply2="/mts1 0 hello2";
// kHello3 likewise: hosts that take dungeon level targets (/mt3) answer it with kHelloReply3.
inline constexpr std::string_view kHello3="/mth3",kHelloReply3="/mts1 0 hello3";
// kHello4 likewise: hosts that take /mt4 (a level target beside a teleport pad) answer it with kHelloReply4.
inline constexpr std::string_view kHello4="/mth4",kHelloReply4="/mts1 0 hello4";
// kHello5 likewise: hosts that take /mt5 (a level target close beside a chest) answer it with kHelloReply5.
inline constexpr std::string_view kHello5="/mth5",kHelloReply5="/mts1 0 hello5";
// /mt1 nonce x z: land on the top surface at x, z.
// /mt2 nonce x y z: a map pin's position; land on the floor nearest under y (travel PinFloor).
// /mt3 nonce x low high z: a dungeon map's level; land on a floor between low and high (64 m at most).
// /mt4 nonce x low high z: as /mt3, landing beside the spot (a teleport pad), at least 3 m from it.
// /mt5 nonce x low high z: as /mt4, close beside the spot (a chest), about 2 m from it.
// position.y is 0 for /mt1, /mt3 and /mt4 and above 0 for /mt2; level is set for /mt3 and /mt4 only.
struct Request { uint64_t nonce{}; Destination position{}; Level level{}; };
inline bool ParseRequest(std::string_view text, Request& out) {
    bool pin=text.starts_with("/mt2 "),close=text.starts_with("/mt5 "),beside=close||text.starts_with("/mt4 "),band=beside||text.starts_with("/mt3 ");
    if ((!pin&&!band&&!text.starts_with("/mt1 ")) || text.size()>140) return false;
    text.remove_prefix(5);
    auto number=[&](auto& value, bool last) {
        auto end=text.data()+text.size();
        auto r=std::from_chars(text.data(),end,value);
        if(r.ec!=std::errc{}) return false;
        if(last) return r.ptr==end;
        if(r.ptr==end || *r.ptr!=' ') return false;
        text.remove_prefix(size_t(r.ptr-text.data())+1); return true;
    };
    Request p;
    if(!number(p.nonce,false)||!number(p.position.x,false)) return false;
    if(pin&&!number(p.position.y,false)) return false;
    if(band&&(!number(p.level.low,false)||!number(p.level.high,false))) return false;
    if(!number(p.position.z,true)) return false;
    constexpr int64_t bound=100000LL*4294967296LL;
    if(!p.nonce || p.position.x<0 || p.position.z<0 || p.position.x>bound || p.position.z>bound) return false;
    if(pin&&(p.position.y<=0||p.position.y>bound)) return false;
    if(band&&(p.level.low<=0||p.level.high<=p.level.low||p.level.high>bound||p.level.high-p.level.low>64LL*4294967296LL)) return false;
    p.level.beside=beside;p.level.close=close;
    out=p;return true;
}
}
