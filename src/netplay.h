#ifndef TJE_NETPLAY_H
#define TJE_NETPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct TjeNetplay TjeNetplay;

enum {
    TJE_NET_OFFLINE = 0,
    TJE_NET_HOST = 1,
    TJE_NET_JOIN = 2
};

TjeNetplay *tje_net_create(void);
void tje_net_destroy(TjeNetplay *n);

/* Open a lobby socket. host: binds port and waits; join: sends HELLO to ip:port. */
bool tje_net_open(TjeNetplay *n, int mode, const char *ip, int port,
                  const char *sha1_hex, int host_widescreen,
                  int host_side_by_side, int host_netplay_split,
                  char *err, size_t errlen);
void tje_net_close(TjeNetplay *n);
void tje_net_poll(TjeNetplay *n);

bool tje_net_is_connected(const TjeNetplay *n);
bool tje_net_is_waiting(const TjeNetplay *n);
int tje_net_mode(const TjeNetplay *n);
bool tje_net_connection_lost(const TjeNetplay *n);
void tje_net_abort(TjeNetplay *n, const char *msg);
bool tje_net_desynced(const TjeNetplay *n, uint32_t *detected_frame);
uint32_t tje_net_rollback_count(const TjeNetplay *n);
/* Host's negotiated screen ratio: 1 = 424px widescreen, 0 = 320px 4:3,
 * -1 while a joiner has not received the host handshake yet. */
int tje_net_session_widescreen(const TjeNetplay *n);
/* Host's negotiated split-screen layout: 1 = side-by-side, 0 = top/bottom,
 * -1 while a joiner has not received the host handshake yet. */
int tje_net_session_side_by_side(const TjeNetplay *n);
/* Host's negotiated netplay split-screen toggle: 1 = normal two-player
 * shared/split screen, 0 = per-player single view (default), -1 until handshake. */
int tje_net_session_netplay_split(const TjeNetplay *n);
uint32_t tje_net_predicted_frames(const TjeNetplay *n);
double tje_net_rtt_ms(const TjeNetplay *n);
uint32_t tje_net_local_frame(const TjeNetplay *n);
uint32_t tje_net_peer_frame(const TjeNetplay *n);

/* Format a short status line for the UI. */
void tje_net_status(const TjeNetplay *n, char *out, size_t outlen);

/* Session (deterministic rollback netcode: input-only UDP, predicted remote
 * inputs, redundant input bundles, snapshot ring in the game core). */
void tje_net_start_session(TjeNetplay *n);
bool tje_net_session_active(const TjeNetplay *n);

/* Begin a new simulation frame: poll incoming packets, record our local input
 * for the current frame and send the redundant input bundle. Returns false if
 * the session ended/failed. */
bool tje_net_begin_frame(TjeNetplay *n, uint16_t local_pad);

/* Current frame index (number of new frames executed in this session). */
uint32_t tje_net_current_frame(const TjeNetplay *n);

/* If newly received remote input invalidated a prediction for an already
 * executed frame, return true and the earliest frame that must be restored
 * from its snapshot and replayed before executing the new current frame. */
bool tje_net_take_rollback(TjeNetplay *n, uint32_t *frame);

/* Resolve the host/join pad masks for frame (new or replay). Uses the stored
 * local input and confirmed remote input, or predicts from the latest
 * confirmed remote input and records the prediction for mismatch detection. */
void tje_net_frame_inputs(TjeNetplay *n, uint32_t frame,
                          uint16_t *host_pad, uint16_t *join_pad);

/* Advance the session frame counter after the new current frame was run. */
void tje_net_end_frame(TjeNetplay *n);

/* True when actual peer inputs for the last count frames ending at last are
 * all known (used to settle the deterministic test-mode final frame). */
bool tje_net_recent_confirmed(const TjeNetplay *n, uint32_t last, uint32_t count);

#endif
