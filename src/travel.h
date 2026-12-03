#pragma once
#include "countdown.h"
#include "status.h"
#include "greeneye.h"
namespace teleport::travel {
enum class Outcome { none, pending, arrived, failed, cancelled };
struct Result {uint32_t entity{};uint64_t nonce{};Destination destination{};Outcome outcome{};uint64_t account{};};
bool Init(const GreeneyeHost* host);
Result Latest(uint32_t entity);
void TrackRemote(uint64_t nonce,uint64_t account);
Status RemoteStatus();
Status LocalStatus(uint32_t entity);
unsigned ClientProtectionAck();
// position.y above 0 is a map pin's height: the host lands on the floor under it when it finds one.
// True means the request was queued on this process's authoritative world.
bool Local(uint32_t entity, Destination position);
enum class Submission { remote, queued, rejected };
// level set: a dungeon map's level; the host lands on a floor inside it.
Submission SubmitLocal(uint32_t entity,Destination position,Level level={});
void SetClient(void* client);
// True while this process runs the world the local player is in (offline or hosting).
bool HostsWorld();
// True once the remote host answered kHello on the current client.
bool HostAnswered();
// True once the remote host answered kHello2: it takes /mt2 pin targets.
bool HostTakesPins();
// True once the remote host answered kHello3: it takes /mt3 dungeon level targets.
bool HostTakesLevels();
// True once the remote host answered kHello4: it takes /mt4 teleport pad targets (land beside the pad).
bool HostTakesBeside();
// True once the remote host answered kHello5: it takes /mt5 chest targets (land about 2 m from the chest).
bool HostTakesClose();
bool Prepare();
void Resume();
}
