#include "netplay.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET tje_socket_t;
#define TJE_INVALID_SOCKET INVALID_SOCKET
#define tje_closesocket closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
typedef int tje_socket_t;
#define TJE_INVALID_SOCKET (-1)
#define tje_closesocket close
#endif

#define NET_MAGIC 0x544A454Eu /* "TJEN" */
#define NET_VERSION 2u
#define NET_BUF 1024u
#define NET_MASK (NET_BUF - 1u)
#define NET_INPUT_HISTORY 64u
#define NET_TIMEOUT_MS 8000u
#define PKT_INPUT_SIZE 152u
#define PKT_INPUT_PING_OFF 148u

enum {
    PKT_HELLO = 1,
    PKT_HELLO_ACK = 2,
    PKT_REJECT = 3,
    PKT_INPUT = 4,
    PKT_PONG = 5,
    PKT_BYE = 6
};

enum {
    NST_IDLE = 0,
    NST_WAIT_HOST = 1,
    NST_CONNECTING = 2,
    NST_CONNECTED = 3,
    NST_SESSION = 4,
    NST_CLOSED = 5
};

struct TjeNetplay {
    tje_socket_t sock;
    bool sock_open;
    int mode;
    int state;
    bool wsa_started;
    char sha1[41];
    uint32_t session_id;
    uint32_t rng_state;

    struct sockaddr_in peer;
    bool has_peer;
    char peer_ip[64];
    int peer_port;

    bool connected;
    bool lost;
    bool failed;
    bool desync;
    uint32_t desync_frame;
    char last_error[160];

    uint64_t last_hello_ms;
    uint64_t last_rx_ms;
    uint64_t last_send_ms;
    uint64_t open_ms;
    uint32_t tx_packets, rx_packets;

    double rtt_ms;
    bool ping_outstanding;
    uint32_t ping_time_ms;

    /* Session state: frame-indexed input history and rollback tracking. */
    uint32_t frame;
    uint32_t peer_frame;
    uint16_t local_in[NET_BUF];
    uint32_t local_tag[NET_BUF];
    uint16_t remote_in[NET_BUF];
    uint32_t remote_tag[NET_BUF];
    uint16_t remote_pred[NET_BUF];
    uint32_t remote_pred_tag[NET_BUF];
    bool pending_frame;
    uint32_t pending_frame_no;
    bool has_rollback;
    uint32_t rollback_frame;
    uint32_t rollback_count;
    uint32_t predicted_frames;
    int host_widescreen;
    int session_widescreen;
    int host_side_by_side;
    int session_side_by_side;
    int host_netplay_split;
    int session_netplay_split;
};

static uint64_t now_ms(void)
{
    return SDL_GetTicks();
}

static void put_u32(uint8_t *p, uint32_t v)
{
    v = htonl(v);
    memcpy(p, &v, 4);
}

static uint32_t get_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return ntohl(v);
}

static void put_u16(uint8_t *p, uint16_t v)
{
    v = htons(v);
    memcpy(p, &v, 2);
}

static uint16_t get_u16(const uint8_t *p)
{
    uint16_t v;
    memcpy(&v, p, 2);
    return ntohs(v);
}

static uint32_t rng_next(TjeNetplay *n)
{
    uint32_t x = n->rng_state;
    if (!x) x = (uint32_t)(now_ms() * 2654435761u) ^ 0xA5A5F00Du;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    n->rng_state = x;
    return x;
}

static void set_error(TjeNetplay *n, const char *msg)
{
    snprintf(n->last_error, sizeof(n->last_error), "%s", msg ? msg : "");
    n->failed = true;
}

static bool set_nonblocking(tje_socket_t s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

static void send_raw(TjeNetplay *n, const uint8_t *buf, size_t len)
{
    if (!n->sock_open || !n->has_peer)
        return;
    sendto(n->sock, (const char *)buf, (int)len, 0,
           (const struct sockaddr *)&n->peer, (socklen_t)sizeof(n->peer));
    n->tx_packets++;
}

static void send_header(TjeNetplay *n, uint8_t *buf, uint8_t type)
{
    put_u32(buf + 0, NET_MAGIC);
    buf[4] = NET_VERSION;
    buf[5] = type;
    buf[6] = 0;
    buf[7] = 0;
    put_u32(buf + 8, n->session_id);
}

static void send_hello(TjeNetplay *n)
{
    uint8_t pkt[64];
    memset(pkt, 0, sizeof(pkt));
    send_header(n, pkt, PKT_HELLO);
    memcpy(pkt + 12, n->sha1, 40);
    send_raw(n, pkt, 52);
}

static void send_hello_ack(TjeNetplay *n)
{
    uint8_t pkt[64];
    memset(pkt, 0, sizeof(pkt));
    send_header(n, pkt, PKT_HELLO_ACK);
    pkt[6] = (n->host_widescreen ? 1u : 0u) |
             (n->host_side_by_side ? 2u : 0u) |
             (n->host_netplay_split ? 4u : 0u);
    memcpy(pkt + 12, n->sha1, 40);
    send_raw(n, pkt, 52);
}

static void send_reject(TjeNetplay *n, uint32_t code)
{
    uint8_t pkt[20];
    memset(pkt, 0, sizeof(pkt));
    send_header(n, pkt, PKT_REJECT);
    put_u32(pkt + 12, code);
    send_raw(n, pkt, 16);
}

static void send_bye(TjeNetplay *n)
{
    uint8_t pkt[12];
    send_header(n, pkt, PKT_BYE);
    send_raw(n, pkt, 12);
}

static void send_pong(TjeNetplay *n, uint32_t ping_ms)
{
    uint8_t pkt[16];
    send_header(n, pkt, PKT_PONG);
    put_u32(pkt + 12, ping_ms);
    send_raw(n, pkt, 16);
}

static void send_input_bundle(TjeNetplay *n, bool force)
{
    uint64_t now = now_ms();
    if (!force && now - n->last_send_ms < 4)
        return;
    n->last_send_ms = now;
    uint32_t target = n->frame;
    uint32_t base = target >= (NET_INPUT_HISTORY - 1u)
                        ? target - (NET_INPUT_HISTORY - 1u) : 0u;
    uint32_t count = target - base + 1u;
    uint8_t pkt[PKT_INPUT_SIZE];
    memset(pkt, 0, sizeof(pkt));
    send_header(n, pkt, PKT_INPUT);
    put_u32(pkt + 12, base);
    pkt[16] = (uint8_t)count;
    for (uint32_t i = 0; i < count && i < NET_INPUT_HISTORY; ++i) {
        uint32_t f = base + i;
        uint32_t idx = f & NET_MASK;
        uint16_t v = 0;
        if (n->local_tag[idx] == f + 1u)
            v = n->local_in[idx];
        put_u16(pkt + 20 + i * 2u, v);
    }
    uint32_t now32 = (uint32_t)now;
    put_u32(pkt + PKT_INPUT_PING_OFF, now32);
    n->ping_outstanding = true;
    n->ping_time_ms = now32;
    send_raw(n, pkt, sizeof(pkt));
}

static void mark_rollback(TjeNetplay *n, uint32_t frame)
{
    if (!n->has_rollback || frame < n->rollback_frame)
        n->rollback_frame = frame;
    n->has_rollback = true;
}

static void handle_input_packet(TjeNetplay *n, const uint8_t *pkt, size_t len)
{
    if (len < PKT_INPUT_SIZE)
        return;
    uint32_t base = get_u32(pkt + 12);
    uint32_t count = pkt[16];
    if (count > NET_INPUT_HISTORY) count = NET_INPUT_HISTORY;
    if (n->state == NST_SESSION) {
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t f = base + i;
            if (f + 1u == 0)
                continue;
            if (f < n->frame && n->frame - f > NET_BUF)
                continue;
            if (f >= n->frame + NET_BUF)
                continue;
            uint32_t idx = f & NET_MASK;
            uint32_t tag = f + 1u;
            uint16_t v = get_u16(pkt + 20 + i * 2u);
            if (n->remote_tag[idx] != tag) {
                n->remote_tag[idx] = tag;
                n->remote_in[idx] = v;
                if (f < n->frame) {
                    /* A frame already ran using a prediction. If the real
                     * remote input differs, restore its pre-frame snapshot
                     * and replay from the earliest affected frame. */
                    if (n->remote_pred_tag[idx] == tag && n->remote_pred[idx] != v)
                        mark_rollback(n, f);
                }
            }
            if (f > n->peer_frame)
                n->peer_frame = f;
        }
    }
    /* Reply to the embedded ping timestamp. */
    uint32_t ping = get_u32(pkt + PKT_INPUT_PING_OFF);
    send_pong(n, ping);
}

static void handle_packet(TjeNetplay *n, const uint8_t *pkt, size_t len,
                          const struct sockaddr_in *from)
{
    if (len < 12)
        return;
    if (get_u32(pkt) != NET_MAGIC || pkt[4] != NET_VERSION)
        return;
    uint8_t type = pkt[5];
    uint64_t now = now_ms();

    switch (type) {
    case PKT_HELLO:
        if (len < 52)
            return;
        if (memcmp(pkt + 12, n->sha1, 40) != 0) {
            if (n->mode == TJE_NET_HOST) {
                struct sockaddr_in saved = n->peer;
                bool had = n->has_peer;
                n->peer = *from;
                n->has_peer = true;
                send_reject(n, 1);
                n->peer = saved;
                n->has_peer = had;
            }
            return;
        }
        if (n->mode == TJE_NET_HOST && (n->state == NST_WAIT_HOST || n->state == NST_CONNECTED || n->state == NST_SESSION)) {
            n->peer = *from;
            n->has_peer = true;
            char ipbuf[64];
            if (inet_ntop(AF_INET, &from->sin_addr, ipbuf, sizeof(ipbuf))) {
                snprintf(n->peer_ip, sizeof(n->peer_ip), "%s", ipbuf);
                n->peer_port = ntohs(from->sin_port);
            }
            if (n->session_id == 0)
                n->session_id = rng_next(n) | 1u;
            n->last_rx_ms = now;
            send_hello_ack(n);
            if (n->state == NST_WAIT_HOST) {
                n->state = NST_CONNECTED;
                n->connected = true;
            }
        }
        break;
    case PKT_HELLO_ACK:
        if (len < 52 || n->mode != TJE_NET_JOIN || n->state != NST_CONNECTING)
            break;
        if (memcmp(pkt + 12, n->sha1, 40) != 0) {
            set_error(n, "ROM revision mismatch with host");
            break;
        }
        n->peer = *from;
        n->has_peer = true;
        n->session_widescreen = (pkt[6] & 1u) ? 1 : 0;
        n->session_side_by_side = (pkt[6] & 2u) ? 1 : 0;
        n->session_netplay_split = (pkt[6] & 4u) ? 1 : 0;
        {
            char ipbuf[64];
            if (inet_ntop(AF_INET, &from->sin_addr, ipbuf, sizeof(ipbuf)))
                snprintf(n->peer_ip, sizeof(n->peer_ip), "%s", ipbuf);
            n->peer_port = ntohs(from->sin_port);
        }
        n->session_id = get_u32(pkt + 8);
        n->last_rx_ms = now;
        n->state = NST_CONNECTED;
        n->connected = true;
        break;
    case PKT_REJECT:
        if (n->mode == TJE_NET_JOIN && n->state == NST_CONNECTING) {
            uint32_t code = len >= 16 ? get_u32(pkt + 12) : 0;
            set_error(n, code == 1 ? "Host rejected ROM revision" : "Host rejected connection");
        }
        break;
    case PKT_INPUT:
        if (n->state == NST_CONNECTED || n->state == NST_SESSION) {
            if (get_u32(pkt + 8) == n->session_id) {
                n->last_rx_ms = now;
                if (n->state == NST_SESSION)
                    handle_input_packet(n, pkt, len);
            }
        }
        break;
    case PKT_PONG:
        if (len >= 16 && (n->state == NST_SESSION || n->state == NST_CONNECTED)) {
            n->last_rx_ms = now;
            uint32_t ping = get_u32(pkt + 12);
            uint32_t rtt = (uint32_t)now - ping;
            if (rtt < 5000) {
                n->rtt_ms = n->rtt_ms * 0.75 + (double)rtt * 0.25;
            }
            n->ping_outstanding = false;
        }
        break;
    case PKT_BYE:
        if (n->state == NST_SESSION || n->state == NST_CONNECTED) {
            n->lost = true;
            n->last_error[0] = 0;
            snprintf(n->last_error, sizeof(n->last_error), "Peer disconnected");
        }
        break;
    default:
        break;
    }
}

TjeNetplay *tje_net_create(void)
{
    TjeNetplay *n = (TjeNetplay *)calloc(1, sizeof(TjeNetplay));
    if (!n)
        return NULL;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0)
        n->wsa_started = true;
#endif
    n->sock = TJE_INVALID_SOCKET;
    n->state = NST_IDLE;
    n->rtt_ms = 0.0;
    n->rng_state = (uint32_t)(now_ms() ^ 0x9E3779B9u);
    return n;
}

void tje_net_destroy(TjeNetplay *n)
{
    if (!n)
        return;
    tje_net_close(n);
#ifdef _WIN32
    if (n->wsa_started)
        WSACleanup();
#endif
    free(n);
}

bool tje_net_open(TjeNetplay *n, int mode, const char *ip, int port,
                  const char *sha1_hex, int host_widescreen,
                  int host_side_by_side, int host_netplay_split,
                  char *err, size_t errlen)
{
    if (!n)
        return false;
    tje_net_close(n);
    memset(n->peer_ip, 0, sizeof(n->peer_ip));
    n->peer_port = 0;
    n->has_peer = false;
    n->connected = false;
    n->lost = false;
    n->failed = false;
    n->desync = false;
    n->desync_frame = 0;
    n->last_error[0] = 0;
    n->frame = n->peer_frame = 0;
    n->rtt_ms = 0;
    n->ping_outstanding = false;
    n->pending_frame = false;
    n->pending_frame_no = 0;
    n->has_rollback = false;
    n->rollback_frame = 0;
    n->rollback_count = 0;
    n->predicted_frames = 0;
    n->tx_packets = n->rx_packets = 0;
    memset(n->local_tag, 0, sizeof(n->local_tag));
    memset(n->remote_tag, 0, sizeof(n->remote_tag));
    memset(n->remote_pred_tag, 0, sizeof(n->remote_pred_tag));
    memset(n->local_in, 0, sizeof(n->local_in));
    memset(n->remote_in, 0, sizeof(n->remote_in));
    memset(n->remote_pred, 0, sizeof(n->remote_pred));
    snprintf(n->sha1, sizeof(n->sha1), "%s", sha1_hex ? sha1_hex : "");
    n->mode = mode;
    n->host_widescreen = host_widescreen ? 1 : 0;
    n->session_widescreen = (mode == TJE_NET_HOST) ? n->host_widescreen : -1;
    n->host_side_by_side = host_side_by_side ? 1 : 0;
    n->session_side_by_side = (mode == TJE_NET_HOST) ? n->host_side_by_side : -1;
    n->host_netplay_split = host_netplay_split ? 1 : 0;
    n->session_netplay_split = (mode == TJE_NET_HOST) ? n->host_netplay_split : -1;
    n->session_id = 0;
    n->open_ms = now_ms();
    n->last_hello_ms = 0;
    n->last_rx_ms = n->open_ms;
    n->last_send_ms = 0;

    if (mode == TJE_NET_OFFLINE) {
        n->state = NST_IDLE;
        return true;
    }
    if (port <= 0 || port > 65535) {
        if (err && errlen) snprintf(err, errlen, "Invalid network port");
        return false;
    }
    n->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (n->sock == TJE_INVALID_SOCKET) {
        if (err && errlen) snprintf(err, errlen, "Could not create UDP socket");
        return false;
    }
    n->sock_open = true;
    if (!set_nonblocking(n->sock)) {
        if (err && errlen) snprintf(err, errlen, "Could not set socket non-blocking");
        tje_net_close(n);
        return false;
    }
    if (mode == TJE_NET_HOST) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons((uint16_t)port);
        if (bind(n->sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            if (err && errlen) snprintf(err, errlen, "Could not bind UDP port %d (is it already in use?)", port);
            tje_net_close(n);
            return false;
        }
        n->state = NST_WAIT_HOST;
        n->peer_port = port;
        snprintf(n->peer_ip, sizeof(n->peer_ip), "0.0.0.0");
        return true;
    }
    if (mode == TJE_NET_JOIN) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        if (!ip || !*ip || inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
            if (err && errlen) snprintf(err, errlen, "Invalid host IP address");
            tje_net_close(n);
            return false;
        }
        n->peer = addr;
        n->has_peer = true;
        snprintf(n->peer_ip, sizeof(n->peer_ip), "%s", ip);
        n->peer_port = port;
        n->state = NST_CONNECTING;
        return true;
    }
    tje_net_close(n);
    return false;
}

void tje_net_close(TjeNetplay *n)
{
    if (!n)
        return;
    if (n->sock_open && n->has_peer && (n->state == NST_CONNECTED || n->state == NST_SESSION))
        send_bye(n);
    if (n->sock_open) {
        tje_closesocket(n->sock);
        n->sock = TJE_INVALID_SOCKET;
        n->sock_open = false;
    }
    if (n->state != NST_IDLE)
        n->state = NST_CLOSED;
    n->connected = false;
}

void tje_net_poll(TjeNetplay *n)
{
    if (!n || !n->sock_open)
        return;
    uint64_t now = now_ms();
    if (n->state == NST_CONNECTING && now - n->last_hello_ms >= 250) {
        n->last_hello_ms = now;
        send_hello(n);
    }

    for (int i = 0; i < 64; ++i) {
        uint8_t buf[512];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int got = (int)recvfrom(n->sock, (char *)buf, sizeof(buf), 0,
                                (struct sockaddr *)&from, &fromlen);
        if (got <= 0)
            break;
        n->rx_packets++;
        n->last_rx_ms = now;
        handle_packet(n, buf, (size_t)got, &from);
    }

    if (n->state == NST_SESSION && !n->lost) {
        uint64_t tnow = now_ms();
        if (tnow > n->last_rx_ms && tnow - n->last_rx_ms > NET_TIMEOUT_MS) {
            n->lost = true;
            snprintf(n->last_error, sizeof(n->last_error), "Connection timed out");
        }
    } else if (n->state == NST_CONNECTING && now - n->open_ms > 15000 && !n->failed) {
        set_error(n, "Connection timed out (no response from host)");
        n->state = NST_CLOSED;
    }
}

bool tje_net_is_connected(const TjeNetplay *n)
{
    return n && n->connected && !n->lost && !n->failed &&
           (n->state == NST_CONNECTED || n->state == NST_SESSION);
}

bool tje_net_is_waiting(const TjeNetplay *n)
{
    return n && (n->state == NST_WAIT_HOST || n->state == NST_CONNECTING);
}

int tje_net_mode(const TjeNetplay *n) { return n ? n->mode : TJE_NET_OFFLINE; }
bool tje_net_connection_lost(const TjeNetplay *n) { return n && (n->lost || n->failed); }
void tje_net_abort(TjeNetplay *n, const char *msg) { if (n) set_error(n, msg ? msg : "Netplay error"); }
bool tje_net_desynced(const TjeNetplay *n, uint32_t *detected_frame)
{
    if (detected_frame) *detected_frame = n ? n->desync_frame : 0;
    return n && n->desync;
}
uint32_t tje_net_rollback_count(const TjeNetplay *n)
{
    return n ? n->rollback_count : 0;
}

uint32_t tje_net_predicted_frames(const TjeNetplay *n)
{
    return n ? n->predicted_frames : 0;
}
int tje_net_session_widescreen(const TjeNetplay *n)
{
    return n ? n->session_widescreen : -1;
}
int tje_net_session_side_by_side(const TjeNetplay *n)
{
    return n ? n->session_side_by_side : -1;
}
int tje_net_session_netplay_split(const TjeNetplay *n)
{
    return n ? n->session_netplay_split : -1;
}
double tje_net_rtt_ms(const TjeNetplay *n) { return n ? n->rtt_ms : 0.0; }
uint32_t tje_net_local_frame(const TjeNetplay *n) { return n ? n->frame : 0; }
uint32_t tje_net_peer_frame(const TjeNetplay *n) { return n ? n->peer_frame : 0; }

void tje_net_status(const TjeNetplay *n, char *out, size_t outlen)
{
    if (!out || !outlen)
        return;
    out[0] = 0;
    if (!n) {
        snprintf(out, outlen, "Offline");
        return;
    }
    if (n->failed && n->last_error[0]) {
        snprintf(out, outlen, "%s", n->last_error);
        return;
    }
    switch (n->state) {
    case NST_IDLE:
        snprintf(out, outlen, "Offline");
        break;
    case NST_WAIT_HOST:
        snprintf(out, outlen, "Hosting - waiting for Player 2 on UDP port %d%s",
                 n->peer_port, n->lost ? " (lost)" : "");
        break;
    case NST_CONNECTING:
        snprintf(out, outlen, "Joining %s:%d ...", n->peer_ip, n->peer_port);
        break;
    case NST_CONNECTED:
        snprintf(out, outlen, "Connected to %s:%d - starting session", n->peer_ip, n->peer_port);
        break;
    case NST_SESSION:
        if (n->lost)
            snprintf(out, outlen, "Connection lost: %s", n->last_error[0] ? n->last_error : "peer disconnected");
        else
            snprintf(out, outlen, "NETPLAY %s - %s:%d - frame %u - RTT %.0f ms",
                     n->mode == TJE_NET_HOST ? "HOST" : "JOIN",
                     n->peer_ip, n->peer_port, n->frame, n->rtt_ms);
        break;
    default:
        if (n->last_error[0])
            snprintf(out, outlen, "%s", n->last_error);
        else
            snprintf(out, outlen, "Disconnected");
        break;
    }
}

void tje_net_start_session(TjeNetplay *n)
{
    if (!n || !n->connected)
        return;
    n->state = NST_SESSION;
    n->frame = 0;
    n->peer_frame = 0;
    n->lost = false;
    n->desync = false;
    n->desync_frame = 0;
    n->pending_frame = false;
    n->pending_frame_no = 0;
    n->has_rollback = false;
    n->rollback_frame = 0;
    n->rollback_count = 0;
    n->predicted_frames = 0;
    n->last_rx_ms = now_ms();
    n->last_send_ms = 0;
    n->rtt_ms = 0;
    memset(n->local_tag, 0, sizeof(n->local_tag));
    memset(n->remote_tag, 0, sizeof(n->remote_tag));
    memset(n->remote_pred_tag, 0, sizeof(n->remote_pred_tag));
    memset(n->local_in, 0, sizeof(n->local_in));
    memset(n->remote_in, 0, sizeof(n->remote_in));
    memset(n->remote_pred, 0, sizeof(n->remote_pred));
}

bool tje_net_session_active(const TjeNetplay *n)
{
    return n && n->state == NST_SESSION;
}

bool tje_net_begin_frame(TjeNetplay *n, uint16_t local_pad)
{
    if (!n || n->state != NST_SESSION || n->lost || n->failed)
        return false;
    tje_net_poll(n);
    if (n->state != NST_SESSION || n->lost || n->failed)
        return false;
    uint32_t f = n->frame;
    uint32_t idx = f & NET_MASK;
    n->local_in[idx] = local_pad;
    n->local_tag[idx] = f + 1u;
    n->pending_frame = true;
    n->pending_frame_no = f;
    send_input_bundle(n, true);
    return true;
}

uint32_t tje_net_current_frame(const TjeNetplay *n)
{
    return n ? n->frame : 0;
}

bool tje_net_take_rollback(TjeNetplay *n, uint32_t *frame)
{
    if (!n || !n->has_rollback)
        return false;
    if (frame)
        *frame = n->rollback_frame;
    n->has_rollback = false;
    n->rollback_frame = 0;
    n->rollback_count++;
    return true;
}

static uint16_t remote_input_for_frame(TjeNetplay *n, uint32_t frame)
{
    uint32_t idx = frame & NET_MASK;
    uint32_t tag = frame + 1u;
    uint16_t val = 0;
    if (n->remote_tag[idx] == tag) {
        val = n->remote_in[idx];
    } else {
        uint32_t limit = frame > NET_BUF ? NET_BUF : frame;
        for (uint32_t d = 1; d <= limit; ++d) {
            uint32_t g = frame - d;
            uint32_t gi = g & NET_MASK;
            if (n->remote_tag[gi] == g + 1u) {
                val = n->remote_in[gi];
                break;
            }
        }
        n->predicted_frames++;
    }
    n->remote_pred[idx] = val;
    n->remote_pred_tag[idx] = tag;
    return val;
}

void tje_net_frame_inputs(TjeNetplay *n, uint32_t frame,
                          uint16_t *host_pad, uint16_t *join_pad)
{
    if (!n)
        return;
    uint32_t idx = frame & NET_MASK;
    uint16_t local = (n->local_tag[idx] == frame + 1u) ? n->local_in[idx] : 0;
    uint16_t remote = remote_input_for_frame(n, frame);
    if (n->mode == TJE_NET_HOST) {
        if (host_pad) *host_pad = local;
        if (join_pad) *join_pad = remote;
    } else {
        if (host_pad) *host_pad = remote;
        if (join_pad) *join_pad = local;
    }
}

void tje_net_end_frame(TjeNetplay *n)
{
    if (!n || n->state != NST_SESSION || !n->pending_frame)
        return;
    uint32_t f = n->pending_frame_no;
    n->frame = f + 1u;
    n->pending_frame = false;
}

bool tje_net_recent_confirmed(const TjeNetplay *n, uint32_t last, uint32_t count)
{
    if (!n || count == 0 || count > NET_BUF || last + 1u < count)
        return false;
    uint32_t first = last + 1u - count;
    for (uint32_t f = first; f <= last; ++f) {
        uint32_t idx = f & NET_MASK;
        if (n->remote_tag[idx] != f + 1u)
            return false;
        if (f == last)
            break;
    }
    return true;
}
