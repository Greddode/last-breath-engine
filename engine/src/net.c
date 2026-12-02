#include "engine/net.h"
#include "engine/log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  typedef int    sock_len_t;
  #define SOCK_BAD      INVALID_SOCKET
  #define sock_close(s) closesocket(s)
  static bool would_block(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
  static bool in_progress(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
  static void set_nonblocking(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
  #include <errno.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <signal.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <sys/types.h>
  #include <unistd.h>
  typedef int       sock_t;
  typedef socklen_t sock_len_t;
  #define SOCK_BAD      (-1)
  #define sock_close(s) close(s)
  static bool would_block(void) { return errno == EWOULDBLOCK || errno == EAGAIN; }
  static bool in_progress(void) { return errno == EINPROGRESS; }
  static void set_nonblocking(sock_t s) {
      int f = fcntl(s, F_GETFL, 0);
      fcntl(s, F_SETFL, f | O_NONBLOCK);
  }
#endif

#define NET_RXBUF            4096
#define NET_TXBUF            65536
#define NET_CONNECT_TIMEOUT  4      // seconds

typedef struct {
    sock_t  sock;
    bool    used, dead;
    int     rx_len, tx_len;
    uint8_t rx[NET_RXBUF];
    uint8_t tx[NET_TXBUF];
} Peer;

struct NetNode {
    bool   is_host;
    sock_t listener;
    Peer   peers[NET_MAX_PEERS];
};

static bool net_init(void) {
#ifdef _WIN32
    static bool done = false;
    if (!done) {
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d) != 0) { Log_Error("WSAStartup failed"); return false; }
        done = true;
    }
#else
    signal(SIGPIPE, SIG_IGN);   // a closed peer must not kill the game
#endif
    return true;
}

static void set_nodelay(sock_t s) {
    int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof on);
}

static void attach(Peer *p, sock_t s) {
    p->sock = s;
    p->used = true;
    p->dead = false;
    p->rx_len = 0;
    p->tx_len = 0;
    set_nonblocking(s);
    set_nodelay(s);
}

NetNode *Net_StartHost(uint16_t port) {
    if (!net_init()) return NULL;

    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == SOCK_BAD) { Log_Error("socket() failed"); return NULL; }
#ifndef _WIN32
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family      = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port        = htons(port);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, NET_MAX_PEERS) != 0) {
        Log_Error("Could not listen on port %u (already in use?)", (unsigned)port);
        sock_close(s);
        return NULL;
    }
    set_nonblocking(s);

    NetNode *n = calloc(1, sizeof(NetNode));
    if (!n) { sock_close(s); return NULL; }
    n->is_host  = true;
    n->listener = s;
    Log_Info("Hosting on TCP port %u", (unsigned)port);
    return n;
}

NetNode *Net_StartClient(const char *host, uint16_t port) {
    if (!net_init()) return NULL;

    char portstr[16];
    snprintf(portstr, sizeof portstr, "%u", (unsigned)port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0 || !res) {
        Log_Error("Could not resolve '%s'", host);
        return NULL;
    }

    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == SOCK_BAD) { freeaddrinfo(res); Log_Error("socket() failed"); return NULL; }
    set_nonblocking(s);

    bool ok = true;
    if (connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        if (!in_progress()) {
            ok = false;
        } else {
            fd_set wf, ef;
            FD_ZERO(&wf); FD_ZERO(&ef);
            FD_SET(s, &wf); FD_SET(s, &ef);
            struct timeval tv = { NET_CONNECT_TIMEOUT, 0 };
            if (select((int)s + 1, NULL, &wf, &ef, &tv) <= 0) {
                ok = false;                       // timed out
            } else {
                int err = 0;
                sock_len_t l = sizeof err;
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &l);
                if (err != 0) ok = false;         // refused or unreachable
            }
        }
    }
    freeaddrinfo(res);
    if (!ok) {
        Log_Error("Could not connect to %s:%u", host, (unsigned)port);
        sock_close(s);
        return NULL;
    }

    NetNode *n = calloc(1, sizeof(NetNode));
    if (!n) { sock_close(s); return NULL; }
    n->is_host  = false;
    n->listener = SOCK_BAD;
    attach(&n->peers[0], s);
    Log_Info("Connected to %s:%u", host, (unsigned)port);
    return n;
}

void Net_Stop(NetNode *n) {
    if (!n) return;
    for (int i = 0; i < NET_MAX_PEERS; i++)
        if (n->peers[i].used) sock_close(n->peers[i].sock);
    if (n->listener != SOCK_BAD) sock_close(n->listener);
    free(n);
}

bool Net_IsHost(const NetNode *n) { return n && n->is_host; }

bool Net_PeerConnected(const NetNode *n, int peer) {
    return n && peer >= 0 && peer < NET_MAX_PEERS && n->peers[peer].used && !n->peers[peer].dead;
}

void Net_Kick(NetNode *n, int peer) {
    if (Net_PeerConnected(n, peer)) n->peers[peer].dead = true;
}

int Net_Backlog(const NetNode *n, int peer) {
    return Net_PeerConnected(n, peer) ? n->peers[peer].tx_len : 0;
}

bool Net_Send(NetNode *n, int peer, const void *data, int len) {
    if (!Net_PeerConnected(n, peer) || len <= 0 || len > NET_MAX_MSG) return false;
    Peer *p = &n->peers[peer];
    if (p->tx_len + 2 + len > NET_TXBUF) {
        Log_Error("Peer %d is too slow; dropping it", peer);
        p->dead = true;
        return false;
    }
    p->tx[p->tx_len++] = (uint8_t)(len & 0xFF);
    p->tx[p->tx_len++] = (uint8_t)(len >> 8);
    memcpy(p->tx + p->tx_len, data, (size_t)len);
    p->tx_len += len;
    return true;
}

void Net_Broadcast(NetNode *n, const void *data, int len, int except_peer) {
    for (int i = 0; i < NET_MAX_PEERS; i++)
        if (i != except_peer) Net_Send(n, i, data, len);
}

static void read_peer(Peer *p, int id, const NetCallbacks *cb) {
    for (;;) {
        int room = NET_RXBUF - p->rx_len;
        if (room <= 0) { p->dead = true; return; }
        int got = (int)recv(p->sock, (char *)p->rx + p->rx_len, room, 0);
        if (got == 0) { p->dead = true; return; }                       // closed
        if (got < 0)  { if (!would_block()) p->dead = true; return; }   // nothing more
        p->rx_len += got;

        while (p->rx_len >= 2) {
            int len = p->rx[0] | (p->rx[1] << 8);
            if (len == 0 || len > NET_MAX_MSG) { p->dead = true; return; }   // garbage
            if (p->rx_len < 2 + len) break;                                  // incomplete
            if (cb && cb->on_message) cb->on_message(id, p->rx + 2, len, cb->user);
            int used = 2 + len;
            memmove(p->rx, p->rx + used, (size_t)(p->rx_len - used));
            p->rx_len -= used;
        }
    }
}

static void flush_peer(Peer *p) {
    while (p->tx_len > 0) {
        int sent = (int)send(p->sock, (const char *)p->tx, p->tx_len, 0);
        if (sent > 0) {
            memmove(p->tx, p->tx + sent, (size_t)(p->tx_len - sent));
            p->tx_len -= sent;
        } else if (sent < 0 && would_block()) {
            break;
        } else {
            p->dead = true;
            break;
        }
    }
}

void Net_Poll(NetNode *n, const NetCallbacks *cb) {
    if (!n) return;

    // 1. Accept new connections (host)
    if (n->listener != SOCK_BAD) {
        for (;;) {
            sock_t s = accept(n->listener, NULL, NULL);
            if (s == SOCK_BAD) break;
            int slot = -1;
            for (int i = 0; i < NET_MAX_PEERS; i++)
                if (!n->peers[i].used) { slot = i; break; }
            if (slot < 0) { Log_Error("Server full; refusing a connection"); sock_close(s); continue; }
            attach(&n->peers[slot], s);
            if (cb && cb->on_connect) cb->on_connect(slot, cb->user);
        }
    }

    // 2. Read, then write
    for (int i = 0; i < NET_MAX_PEERS; i++)
        if (n->peers[i].used && !n->peers[i].dead) read_peer(&n->peers[i], i, cb);
    for (int i = 0; i < NET_MAX_PEERS; i++)
        if (n->peers[i].used && !n->peers[i].dead) flush_peer(&n->peers[i]);

    // 3. Remove dead peers
    for (int i = 0; i < NET_MAX_PEERS; i++) {
        Peer *p = &n->peers[i];
        if (p->used && p->dead) {
            if (p->tx_len > 0) flush_peer(p);    // best effort: e.g. a "you were refused" message
            sock_close(p->sock);
            p->used = false;
            p->dead = false;
            if (cb && cb->on_disconnect) cb->on_disconnect(i, cb->user);
        }
    }
}
