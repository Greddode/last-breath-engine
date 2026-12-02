#ifndef ENGINE_NET_H
#define ENGINE_NET_H
#include <stdint.h>
#include <stdbool.h>

#define NET_MAX_PEERS 8
#define NET_MAX_MSG   512

typedef struct NetNode NetNode;

typedef struct {
    void (*on_connect)(int peer, void *user);      // host only
    void (*on_disconnect)(int peer, void *user);
    void (*on_message)(int peer, const uint8_t *data, int len, void *user);
    void *user;
} NetCallbacks;

NetNode *Net_StartHost(uint16_t port);
NetNode *Net_StartClient(const char *host, uint16_t port);   // NULL if it fails
void     Net_Stop(NetNode *n);
void     Net_Poll(NetNode *n, const NetCallbacks *cb);       // call once per frame
bool     Net_Send(NetNode *n, int peer, const void *data, int len);
void     Net_Broadcast(NetNode *n, const void *data, int len, int except_peer);
bool     Net_IsHost(const NetNode *n);
bool     Net_PeerConnected(const NetNode *n, int peer);
void     Net_Kick(NetNode *n, int peer);                     // closed on the next Net_Poll
int      Net_Backlog(const NetNode *n, int peer);            // bytes queued, not yet sent

// A client's only peer (the host) is peer 0.
#endif