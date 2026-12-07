#pragma once
// Embervale Teleport's game layout: every game value it depends on, found in the running build by layout::Table
// (layout.h; tools/patchsim/DESIGN.md). The same Resolve runs in the game (client and dedicated server) and in the
// offline replay (tools/patchsim/replay). A value that is not found is missing, never a stale number: the features
// that need it switch off.
#include "layout.h"

namespace emb_layout {

struct Layout {
    // ---- travel (whoever hosts the world: the server, or the client hosting its own world) ----
    uint8_t *player, *apply, *next, *entity, *dirty, *ray, *receive, *chatAppend, *limits, *ground, *queueTeleport, *notify;
    uint8_t *playerFirst, *playerMore, *applyFirst, *applyMore; // the calls to next the hooks take over
    uint8_t *gate, *gateCall;                                    // optional: the game's travel restriction
    // ---- protection (fall damage, glider, gravity, motion, fall detection while travelling) ----
    uint8_t *fall, *glider, *gravity, *motion, *detection;
    uint8_t* protectionCalls[10]; // first / more call to next in each, in that order
    // ---- the client: map hold, UI commands, the game client ----
    uint8_t *map, *loop, *send, *image, *view, *play;
    void** root;                                 // G
    uint64_t appUi, uiGameClient;                // app -> UI; UI -> the game client
    uint64_t clientWorld, clientHandle, clientBounds, clientStore, uiClient;
    uint64_t mapState;                           // the map state's pending-hold field that the hold clears
    uint8_t cmdSendChat;                         // the game's chat UI command
    uint64_t chatAllowed;                        // game client: the server allows text chat (0: unknown)
    uint64_t graveList;                          // the UI client's grave list
    uint64_t bundle;                             // G -> keen::FbUiBundle
    // ---- notices ----
    uint8_t *uiBegin, *uiEnd, *uiSize, *uiLayer, *uiEndLayer, *uiNamed, *uiOpaque, *uiLabel, *uiEndLabel;
    uint8_t *uiCtx, *upload, *drawSub, *loca;
    uint64_t smallText, locaLegendary;
    // ---- features ----
    bool travel, protection, gate_, map_, remote, grave, notice, portrait, words;
};

extern Layout E;

void ResolveClient(layout::Table& t);
void ResolveServer(layout::Table& t);

} // namespace emb_layout
