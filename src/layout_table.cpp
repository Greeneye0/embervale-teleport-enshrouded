// Embervale Teleport's game layout (see layout_table.h). No game state is touched here: only the exe's code and data
// are read, so this file also builds into the offline replay (tools/patchsim/replay).
#include "layout_table.h"
#include "direct_signatures.h"
#include "native_signatures.h"
#include "physics_signatures.h"
#include <cstdio>

namespace emb_layout {

Layout E{};

namespace {

// ---- travel ----
constexpr char kReceive[] = "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 D8 F6 FF FF 48 81 EC 28 0A 00 00 4C 8B E9";
constexpr char kReceiveOld[] = "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 98 F9 FF FF 48 81 EC 68 07 00 00 4C 8B F9";
constexpr char kChatAppend[] = "40 55 56 41 54 41 55 41 57 48 83 EC 30 49 8B 41 08 33 ED";
constexpr char kLimits[] = "48 8B C4 48 89 58 18 48 89 68 20 57 48 81 EC A0 00 00 00 48 8D 99 B0 00 00 00 C6 40 E8 00 48 C7 43 08 00 00 00 00 48 "
                           "8B FA 0F 10 4A 08 48 8B CB C7 40 EC 00 00 00 00 0F 10 42 20 F2 0F 10 52 18";
constexpr char kGround[] = "4C 8B DC 49 89 5B 10 49 89 7B 20 41 56 48 81 EC B0 00 00 00 45 0F 29 43 C8 48 8B D9 49 8B 08 33 C0 F3 44 0F 10 05 ?? ?? "
                           "?? ?? 4D 8B F0 41 0F 29 73 E8 48 8B FA 41 0F 29 7B D8 66 41 89 43 19";
constexpr char kGate[] = "C6 01 00 49 0F BA E0 0E 72 ?? 32 C0 84 D2 74 ?? 80 FA 01 74 ?? C6 01 01 B0 01 49 0F BA E0 2C";

// ---- the client ----
constexpr char kMapTail[] = "48 8D AC 24 ?? F8 FF FF 48 81 EC ?? ?? 00 00 48 8B 05 ?? ?? ?? ?? 4C 8B ?? 4C 8B ?? 08 33 C9";
constexpr char kLoopBody[] = "48 81 EC ?? ?? 00 00 48 8D 81 ?? ?? 03 00 48 8B F9 48 8B C8";
constexpr char kSend[] = "4C 8B DC 55 56 57 49 8D AB ?? ?? FF FF 48 81 EC ?? ?? 00 00 0F B6 02 48 8B F2 FF";
constexpr char kImage[] = "4D 8B 09 45 8B 00 E9 ?? ?? ?? ?? CC";
constexpr char kView[] = "48 8B C4 48 89 58 20 55 56 57 41 56 41 57 48 8D 68 98 48 81 EC 40 01 00 00";
constexpr char kPlay[] = "4C 8B DC 55 49 8D AB E8 FD FF FF 48 81 EC 10 03 00 00";
// app -> UI (+0x358e0 since 12-01, 0x352a0 before) and UI -> the game client (+0x1b8), in one small function
constexpr char kAppUi[] = "48 83 EC 28 48 8B 81 ?? ?? ?? ?? 4C 8B C2 4C 8B C9 48 85 C0 74 ?? 80 78 20 00 74 ?? 4C 8B 90 ?? ?? ?? ?? 4D 85 D2";
constexpr char kAppUi2[] = "8B B7 ?? ?? ?? ?? 48 8B D8 48 89 45 67";
// the game client's fields (tools/patchcheck/dispsig.py, unique and right in the 11-04, 12-01 and 12-03 builds)
constexpr char kWorld1[] = "8B 8F ?? ?? ?? ?? 33 DB 0F 10 72 04";
constexpr char kWorld2[] = "83 B9 ?? ?? ?? ?? 00 8B FA 48 8B D9";
constexpr char kHandle1[] = "39 BF ?? ?? ?? ?? 75 ?? 4C 39 7C 24 58";
constexpr char kHandle2[] = "8D 9E ?? ?? ?? ?? E9 ?? ?? ?? ?? FF C9";
constexpr char kBounds1[] = "8B 8B ?? ?? ?? ?? 48 8D 57 44 E8 ?? ?? ?? ??";
constexpr char kBounds2[] = "8B 8F ?? ?? ?? ?? 33 ED 48 85 C9 74 ?? E8 ?? ?? ?? ?? 84 C0";
constexpr char kGrave1[] = "8B 80 ?? ?? ?? ?? 48 05 94 00 00 00";
constexpr char kGrave2[] = "8B B7 ?? ?? ?? ?? 4D 03 F5 49 39 5E 40";
constexpr char kMapState1[] = "8B 8F ?? ?? ?? ?? 66 C7 45 C0 01 00";
constexpr char kMapState2[] = "8B B2 ?? ?? ?? ?? 88 8D ?? ?? ?? ??";
// the game's own chat push: "mov byte [rsi], id" (0x74 up to 11-04, 0x78 since 12-01)
constexpr char kChatPush[] = "C6 06 ?? 8D 87 ?? ?? ?? ?? 89 45 40 48 8B 55 10 48 FF C2 48 89 54 24 50";
constexpr char kChatAllowed[] = "80 BF ?? ?? ?? ?? 00 75 ?? 80 7A 01 04";
constexpr char kStoreSite[] = "48 8B 97 ?? ?? ?? ?? 89 4C 24 20 48 8D 8D ?? ?? ?? ?? E8 ?? ?? ?? ??";
// the tile code's "mov rcx, [rax+0xc8]" (G -> bundle), as Continue reads it
constexpr char kTile[] = "F3 0F 10 0D ?? ?? ?? ?? 41 B0 01 48 8B 88 C8 00 00 00 0F 10 81 ?? ?? ?? ?? 48 8D 4C 24 ?? 0F 29 44 24 ?? E8";
constexpr char kFocus[] = "48 C7 85 ?? ?? ?? ?? 02 00 00 00 48 8B 88 C8 00 00 00 48 8D 87 ?? ?? ?? ?? 0F 10 81 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? "
                          "48 89 85 ?? ?? ?? ?? 44 89 BD ?? ?? ?? ?? 0F 11 85 ?? ?? ?? ?? E8 ?? ?? ?? ??";

// ---- notices ----
constexpr char kBegin[] = "40 53 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 8B D9 45 33 C0";
constexpr char kEnd[] = "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 60 80 79 20 00";
constexpr char kSize[] = "48 89 54 24 08 0F 57 C0 F3 0F 10 54 24 08";
constexpr char kLayer[] = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 50 48 8B 05 ?? ?? ?? ?? 45 8B D9 44 8B 8C 24 80 00 00 00 41 0F B6 D8";
constexpr char kEndLayer[] = "40 53 48 83 EC 20 48 89 74 24 38 48 8B D9 48 8B 35 ?? ?? ?? ?? 48 89 7C 24 40 48 8B 79 10 48 8B 09 E8";
constexpr char kNamed[] = "48 89 5C 24 08 57 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 8B F9 48 8B DA 45 33 C0 48 8B 52 10 48 8B 48 18 48 89 0F 48 C7 47";
constexpr char kOpaque[] = "40 53 48 83 EC 20 F3 0F 10 0D ?? ?? ?? ?? 48 8B D9 48 8B 49 08 0F 28 C1 0F 14 C1 66 48 0F 7E C2 E8";
constexpr char kLabel[] = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 50 48 8B DA 41 0F B6 F9";
constexpr char kEndLabel[] = "40 55 56 57 48 8D 6C 24 B9 48 81 EC F0 00 00 00 0F 29 BC 24 B0 00 00 00";
constexpr char kUiCtx[] = "48 8B 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC 4C 8B 41 28";
constexpr char kUpload[] = "40 53 56 57 41 56 41 57 48 81 EC F0 00 00 00 48 83 7A 18 00 48 8B F2 48 8B F9";
constexpr char kDrawSub[] = "48 83 EC 48 48 8B 41 08 48 8B 48 50 48 8B 49 18 48 85 C9 74 36 83 79 08 04";
constexpr char kLoca[] = "48 89 5C 24 10 48 89 74 24 18 55 57 41 55 41 56 41 57 48 8D AC 24 F0 F8 FF FF";

// The two calls to next in fn (the iteration's first and its loop's next): exactly two, or the hook sites are missing.
void TwoCalls(layout::Table& t, const char* name, const char* features, uint8_t* fn, uint8_t* next, uint8_t*& first, uint8_t*& more)
{
    uint8_t* calls[2]{};
    const int n = t.CallsIn(fn, next, calls, 2);
    const auto& s = t.Src();
    first = n == 2 ? calls[0] : nullptr;
    more = n == 2 ? calls[1] : nullptr;
    char why[64];
    snprintf(why, sizeof(why), "%d calls to the component iterator, not 2", n);
    t.Derived(name, features, n == 2 ? int64_t(first - s.base) : -1, fn && next ? why : "function not found");
}

// What travel and protection need, on the client and the server alike.
void ResolveShared(layout::Table& t)
{
    t.Declare("travel", "teleport (the world's host side)");
    t.Declare("protection", "fall and glider protection while travelling");
    t.Declare("gate", "map teleport past the game's travel restrictions");
    const auto& s = t.Src();
    using namespace teleport::native;

    E.player = t.Function("fn.PlayerSystem", "travel,gate", playerPattern);
    E.apply = t.Function("fn.ApplySystem", "travel", applyPattern);
    E.next = t.Function("fn.ComponentNext", "travel,protection", nextPattern);
    E.entity = t.Function("fn.EntityOf", "travel,protection", entityPattern);
    E.dirty = t.Function("fn.MarkDirty", "travel,protection", dirtyPattern);
    E.ray = t.Function("fn.TerrainRay", "travel", rayPattern);
    E.receive = t.FunctionAny("fn.Receive", "travel", {kReceive, kReceiveOld}); // (the second: an older build's frame)
    E.chatAppend = t.Function("fn.ChatAppend", "travel", kChatAppend);
    E.limits = t.Function("fn.SetBounds", "travel", kLimits);
    E.ground = t.Function("fn.GroundQuery", "travel", kGround);
    E.queueTeleport = t.Function("fn.QueueTeleport", "travel", queueTeleportPattern);
    E.notify = t.Function("fn.NotifyTeleport", "travel", notifyTeleportPattern);
    TwoCalls(t, "hook.player", "travel", E.player, E.next, E.playerFirst, E.playerMore);
    TwoCalls(t, "hook.apply", "travel", E.apply, E.next, E.applyFirst, E.applyMore);
    // optional: the travel gate, called once by the player system
    E.gate = t.Function("fn.TravelGate", "gate", kGate);
    {
        uint8_t* calls[2]{};
        const int n = t.CallsIn(E.player, E.gate, calls, 2);
        E.gateCall = n == 1 ? calls[0] : nullptr;
        t.Derived("hook.gate", "gate", E.gateCall ? int64_t(E.gateCall - s.base) : -1, "the player system does not call the gate once");
    }
    t.Fixed("ecs.context", "travel,protection", 0x30,
            "system context -> world: +0x30 storage, +0xa1 authority (0 = host), +0xbb realm; not in the game's types");
    t.Fixed("travel.descriptors", "travel", 0x80,
            "player system descriptors: +0x10 apply, +0x80 input, +0xe8 command, +0xf8 world, +0x100 teleport wrapper, +0x2f8 control");
    t.Fixed("travel.input", "travel", 0x174, "input +0x174 target, +0x178 flag, +0x17c action count; control +0x54 consumed; command +8 hash");
    t.Fixed("travel.component", "travel", 0x38, "teleport component +0x38 relative, +0x48 done, +0x49 flag; queued command 0xbc bytes (+0xc, +0x4c, +0x6c)");
    t.Fixed("travel.terrain", "travel", 0x478, "storage +0x478 terrain; terrain +0x1bf8 realms, +0x1c00 count; realm stride 0x3870 (terrain.h)");
    t.Fixed("travel.sessions", "travel", 0x1e0, "session player slots at +0x1e0, 0x148 each (+0x18 id, +0x48 account)");

    E.fall = t.Function("fn.FallDamage", "protection", fall_damagePattern);
    E.glider = t.Function("fn.Glider", "protection", gliderPattern);
    E.gravity = t.Function("fn.Gravity", "protection", gravityPattern);
    E.motion = t.Function("fn.PlayerMotion", "protection", player_motionPattern);
    E.detection = t.Function("fn.FallDetection", "protection", fall_detectionPattern);
    TwoCalls(t, "hook.fall", "protection", E.fall, E.next, E.protectionCalls[0], E.protectionCalls[1]);
    TwoCalls(t, "hook.glider", "protection", E.glider, E.next, E.protectionCalls[2], E.protectionCalls[3]);
    TwoCalls(t, "hook.gravity", "protection", E.gravity, E.next, E.protectionCalls[4], E.protectionCalls[5]);
    TwoCalls(t, "hook.motion", "protection", E.motion, E.next, E.protectionCalls[6], E.protectionCalls[7]);
    TwoCalls(t, "hook.detection", "protection", E.detection, E.next, E.protectionCalls[8], E.protectionCalls[9]);
    t.Fixed("protection.descriptors", "protection", 0x50,
            "system descriptors: damage +0x50, glider +0x38, gravity +0x30, motion +0x18/+0x28, detection +0x28, +0x158; movement +0x59, "
            "glider flags +0x34 bit 0x40");
}

void Finish(layout::Table& t)
{
    E.travel = t.On("travel");
    E.protection = t.On("protection");
    t.Requires("gate", "travel");
    E.gate_ = t.On("gate");
}

} // namespace

void ResolveServer(layout::Table& t)
{
    ResolveShared(t);
    Finish(t);
}

void ResolveClient(layout::Table& t)
{
    ResolveShared(t);
    t.Declare("map", "hold on the world map to teleport");
    t.Declare("remote", "teleport on someone else's world (asks the host)");
    t.Declare("grave", "hold on your grave");
    t.Declare("notice", "the teleport notices");
    t.Declare("portrait", "the host's portrait in the notices");
    t.Declare("words", "the notices in the game's language");
    const auto& s = t.Src();

    // ---- the map hold and the UI command loop ----
    E.map = t.Function("fn.MapInput", "map", kMapTail, -16);
    E.root = reinterpret_cast<void**>(t.Global("ui.root", "map,notice", kMapTail, 0x12));
    {
        uint8_t* body = t.Function("fn.UiCommandLoop.body", "map", kLoopBody);
        E.loop = body ? t.FunctionOf(body) : nullptr;
        t.Derived("fn.UiCommandLoop", "map", E.loop ? int64_t(E.loop - s.base) : -1, "the loop's body has no function entry");
    }
    E.send = t.Function("fn.UiDispatch", "map,remote", kSend);
    E.image = t.Function("fn.DrawImage", "map,notice", kImage);
    E.view = t.Function("fn.MapView", "map", kView);
    E.play = t.Function("fn.PlayFrame", "notice", kPlay);
    E.appUi = t.Code("app.ui", "map,remote,grave", kAppUi, 7, kAppUi2, 2, 0x10000, 0x100000);
    E.uiGameClient = t.Code1("ui.gameClient", "map,remote,grave", kAppUi, 0x1f, 4, 0x10, 0x1000);
    E.clientWorld = t.Code("client.world", "map,remote", kWorld1, 2, kWorld2, 2, 0x10000, 0x1000000);
    E.clientHandle = t.Code("client.playerHandle", "map,remote", kHandle1, 2, kHandle2, 2, 0x10000, 0x1000000);
    E.clientBounds = t.Code("client.bounds", "map", kBounds1, 2, kBounds2, 2, 0x10000, 0x1000000);
    E.mapState = t.Code("map.pendingHold", "map", kMapState1, 2, kMapState2, 2, 0x1000, 0x100000);
    t.Fixed("map.view", "map", 0x1c8, "map view +0x10 zoom, +0x30/+0x34 centre, +0x38/+0x3c size, +0x188.. +0x1d4 origin; map state +0x8 view, "
                                     "+0x20/+0x28 hovered pins, +0x38 none, +0xf8 hold; not in the game's types");
    E.clientStore = t.Code1("client.store", "travel", kStoreSite, 3, 4, 1, 0xffff);

    // ---- asking the host: hidden chat lines ----
    E.cmdSendChat = uint8_t(t.Imm("uicmd.sendChat", "remote", kChatPush, 2, 1, 1, 0xff));
    t.Fixed("uicmd.openPlay", "map", 0x01, "UI command 1 (below the 2026-12-01 renumbering, which began at 0x12)");
    E.chatAllowed = t.Code1("chat.allowed", "remote", kChatAllowed, 2, 4, 1, 0x800000);
    t.Fixed("chat.command.textLength", "remote", 0x402, "the chat command's u16 length; the text command's layout (Continue pins it by the password case)");

    // ---- your grave ----
    E.uiClient = t.Fixed("client.uiClient", "grave", 0x1f0, "game client + 0x1f0 = the UI client; no code site found yet");
    E.graveList = t.Code("ui.graveList", "grave", kGrave1, 2, kGrave2, 2, 0x10000, 0x1000000);
    t.Fixed("grave.slot", "grave", 0xa0, "grave slots 0xa0 bytes, position at +0x10");

    // ---- notices ----
    E.bundle = t.Code("g.uiAssets", "notice,words", kTile, 14, kFocus, 14, 0x10, 0x1000);
    E.uiBegin = t.Function("fn.UiBegin", "notice", kBegin);
    E.uiEnd = t.Function("fn.UiEnd", "notice", kEnd);
    E.uiSize = t.Function("fn.UiSetSize", "notice", kSize);
    E.uiLayer = t.Function("fn.UiBeginLayer", "notice", kLayer);
    E.uiEndLayer = t.Function("fn.UiEndLayer", "notice", kEndLayer);
    E.uiNamed = t.Function("fn.UiNamed", "notice", kNamed);
    E.uiOpaque = t.Function("fn.UiOpaque", "notice", kOpaque);
    E.uiLabel = t.Function("fn.BeginLabel", "notice", kLabel);
    E.uiEndLabel = t.Function("fn.EndLabel", "notice", kEndLabel);
    const char* B = "keen::FbUiBundle";
    E.smallText = t.FieldIn("assets.smallTextStyle", "notice", B, "keen::FbUiCharacterStyles", "defaultStyle");
    t.Fixed("ui.widget", "notice", 0x114, "widget +0x70 position, +0x114 rect; label +0x3d, +0xa0 visible count, +0xb0 colour, +0xb4 alpha");
    E.uiCtx = t.Function("fn.UiContext", "portrait", kUiCtx);
    E.upload = t.Function("fn.UploadTexture", "portrait", kUpload);
    E.drawSub = t.Function("fn.DrawSubImage", "portrait", kDrawSub);
    t.Fixed("ui.assetRepo", "portrait", 0xe98, "UI context +0x10 -> +0x58 -> +0xe98 the asset repository; texture descriptor 0x40 bytes");
    E.loca = t.Function("fn.LocaText", "words", kLoca);
    E.locaLegendary = t.FieldIn("loca.legendary", "words", B, "keen::FbUiLocaRpgTerms", "rarityLegendary");

    Finish(t);
    t.Requires("map", "travel");
    E.map_ = t.On("map");
    t.Requires("remote", "map");
    E.remote = t.On("remote");
    t.Requires("grave", "map");
    E.grave = t.On("grave");
    E.notice = t.On("notice");
    t.Requires("portrait", "notice");
    E.portrait = t.On("portrait");
    t.Requires("words", "notice");
    E.words = t.On("words");
}

} // namespace emb_layout
