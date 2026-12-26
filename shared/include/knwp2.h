#ifndef KNWP2_H
#define KNWP2_H

/*
 * KNWP2: Neural/Adaptive + Structural + Table-Driven tANS Krunker Protocol Codec
 * Pure C11 public ABI (zero dynamic allocation on encode/decode hot paths).
 *
 * Wire-compatible with Rust crate `kr-ncomp-proto` (`KNWP2` v2).
 * Supports 5 holyWisp transport profiles:
 *   0. WebRTC DataChannel (ack-baseline delta + lightweight XOR FEC)
 *   1. WebTransport       (QUIC datagram kinematics + reliable stream meta/events)
 *   2. WebSockets         (framed continuous-context streaming tANS)
 *   3. Plain UDP          (0-RTT 4B header + loss-resilient ack-bitmap delta)
 *   4. Plain TCP          (zero-framing continuous streaming + multi-tick coalescing)
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KNWP2_ABI_VERSION     2u
#define KNWP2_MAX_PLAYERS     64u
#define KNWP2_UDP_RING_SIZE   32u
#define KNWP2_TANS_TABLE_LOG  10u
#define KNWP2_TANS_TABLE_SIZE (1u << KNWP2_TANS_TABLE_LOG) /* 1024 */
#define KNWP2_TANS_TABLE_MASK (KNWP2_TANS_TABLE_SIZE - 1u)
#define KNWP2_TANS_STEP       643u
#define KNWP2_TANS_CONTEXTS   8u

#define KNWP2_TWO_PI_ANG      628319
#define KNWP2_PI_ANG          314159

/* Error codes (0 == OK, negative == error). */
#define KNWP2_OK                   0
#define KNWP2_ERR_TRUNCATED       -1
#define KNWP2_ERR_TOO_MANY        -2
#define KNWP2_ERR_MISSING_KF      -3
#define KNWP2_ERR_CORRUPT         -4
#define KNWP2_ERR_NO_SPACE        -5
#define KNWP2_ERR_BAD_ARG         -6

/* SIMD capability bits returned by knwp2_simd_caps(). */
#define KNWP2_SIMD_NONE           0u
#define KNWP2_SIMD_AVX2           (1u << 0)
#define KNWP2_SIMD_BMI2           (1u << 1)
#define KNWP2_SIMD_NEON           (1u << 2)

/* Five holyWisp transport profiles. */
typedef enum knwp2_transport_profile {
    KNWP2_PROFILE_WEBRTC_DC    = 0,
    KNWP2_PROFILE_WEBTRANSPORT = 1,
    KNWP2_PROFILE_WEBSOCKET    = 2,
    KNWP2_PROFILE_PLAIN_UDP    = 3,
    KNWP2_PROFILE_PLAIN_TCP    = 4
} knwp2_transport_profile_t;

/* Exact fixed-point per-player S2C state. */
typedef struct knwp2_player_state {
    uint16_t sid;
    uint16_t weapon;
    int16_t  crouch_x1000;
    int16_t  streak;
    uint8_t  on_ground;
    uint8_t  team;
    uint8_t  class_index;
    uint8_t  _pad;
    int32_t  pos[3];
    int32_t  vel[3];
    int32_t  yaw;
    int32_t  pitch;
    int32_t  hp_x10;
    int32_t  score;
    int32_t  kills;
    int32_t  deaths;
    /* KrunkNative NetStatePacket V2 extension fields (carried in KNWP2_WIRE_FLAG_V2_EXT tail). */
    int16_t  step_val_x256;
    uint8_t  aim_x255;
    uint8_t  active;
    uint16_t ping_ms;
    uint8_t  grapple_active;
    uint8_t  _pad2;
    int32_t  grapple[3];
} knwp2_player_state_t;

/* Inline baseline for delta-encoded NetStatePacket V2 extension tail. */
typedef struct knwp2_v2_ext_slot {
    uint16_t sid;
    uint8_t  valid;
    uint8_t  aim_x255;
    uint8_t  active;
    uint8_t  grapple_active;
    int16_t  step_val_x256;
    uint16_t ping_ms;
    uint16_t _pad;
    int32_t  grapple[3];
} knwp2_v2_ext_slot_t;

/* Exact fixed-point S2C multi-player state snapshot (zero heap allocs). */
typedef struct knwp2_s2c_frame {
    uint32_t             tick;
    uint64_t             t_ms;
    uint16_t             self_sid;
    uint16_t             player_count;
    knwp2_player_state_t players[KNWP2_MAX_PLAYERS];
} knwp2_s2c_frame_t;

/* Exact fixed-point C2S 60 Hz player input frame. */
typedef struct knwp2_c2s_frame {
    uint32_t input_seq;
    int32_t  client_dt_ms_x100;
    int8_t   move_dir;
    uint8_t  flags;
    uint16_t _pad;
    int32_t  yaw;
    int32_t  pitch;
} knwp2_c2s_frame_t;

/* Adaptive velocity + acceleration predictor parameters. */
typedef struct knwp2_pred_config {
    int64_t vel_div;              /* 0 disables vel->pos prediction */
    int32_t accel_q8;             /* Q8 damping for vel accel (0 = off) */
    int32_t ang_vel_q8;           /* Q8 damping for angular vel (0 = off) */
    int32_t gravity_vy_per_ms_q8; /* Q8 gravity prior when airborne (0 = off) */
    uint8_t use_accel_pos;
    uint8_t use_accel_vel;
    uint8_t use_ema_dt;           /* mean-reverting C2S dt predictor */
    uint8_t _pad;
} knwp2_pred_config_t;

/* Inline per-player causal history slot. */
typedef struct knwp2_player_slot {
    knwp2_player_state_t state;
    int32_t              prev_dv[3];
    int32_t              prev_dyaw;
    int32_t              prev_dpitch;
    uint8_t              active;
    uint8_t              _pad[3];
} knwp2_player_slot_t;

/* Inline S2C encoder/decoder state (zero malloc). */
typedef struct knwp2_s2c_state {
    uint8_t             initialized;
    uint8_t             _pad;
    uint16_t            last_self_sid;
    uint32_t            last_tick;
    uint64_t            last_t_ms;
    int32_t             last_dt_ms;
    uint32_t            last_count;
    uint16_t            last_sids[KNWP2_MAX_PLAYERS];
    knwp2_player_slot_t slots[KNWP2_MAX_PLAYERS];
    /* Inline scratch arrays for zero-alloc encode/decode. */
    uint16_t            masks[KNWP2_MAX_PLAYERS];
    uint8_t             meta_masks[KNWP2_MAX_PLAYERS];
    uint8_t             is_new[KNWP2_MAX_PLAYERS];
    uint8_t             prev_slot[KNWP2_MAX_PLAYERS];
    int32_t             res_px[KNWP2_MAX_PLAYERS];
    int32_t             res_py[KNWP2_MAX_PLAYERS];
    int32_t             res_pz[KNWP2_MAX_PLAYERS];
    int32_t             res_vx[KNWP2_MAX_PLAYERS];
    int32_t             res_vy[KNWP2_MAX_PLAYERS];
    int32_t             res_vz[KNWP2_MAX_PLAYERS];
    int32_t             res_yaw[KNWP2_MAX_PLAYERS];
    int32_t             res_pitch[KNWP2_MAX_PLAYERS];
    knwp2_player_slot_t next_slots[KNWP2_MAX_PLAYERS];
    knwp2_v2_ext_slot_t v2_ext[KNWP2_MAX_PLAYERS];
    uint8_t             v2_ext_valid;
    uint8_t             _pad_ext[3];
} knwp2_s2c_state_t;

/* Inline C2S encoder/decoder state (zero malloc). */
typedef struct knwp2_c2s_state {
    uint8_t  initialized;
    int8_t   last_move_dir;
    uint8_t  last_flags;
    uint8_t  _pad;
    uint32_t last_seq;
    int32_t  last_dt_x100;
    int32_t  ema_dt_x100;
    int32_t  last_yaw;
    int32_t  last_pitch;
    int32_t  prev_dyaw;
    int32_t  prev_dpitch;
    int32_t  prev_ddt;
} knwp2_c2s_state_t;

/* L1-resident tANS decode table entry (4 bytes x 1024 = 4 KB per context). */
typedef struct knwp2_tans_dec_entry {
    uint16_t next_state_base;
    uint8_t  sym;
    uint8_t  nb_bits;
} knwp2_tans_dec_entry_t;

/* Precomputed tANS encode descriptor. */
typedef struct knwp2_tans_enc_sym {
    uint16_t state_offset;
    uint16_t freq;
    uint16_t min_state_plus;
    uint8_t  max_bits_out;
    uint8_t  _pad;
} knwp2_tans_enc_sym_t;

/* Single 10-bit tANS table (encode + decode). */
typedef struct knwp2_tans_table {
    uint16_t               freqs[256];
    knwp2_tans_enc_sym_t   enc_syms[256];
    uint16_t               state_table[KNWP2_TANS_TABLE_SIZE];
    knwp2_tans_dec_entry_t dec_table[KNWP2_TANS_TABLE_SIZE];
} knwp2_tans_table_t;

/* 4-byte compact Plain-UDP header. */
typedef struct knwp2_udp_hdr4 {
    uint8_t tag;
    uint8_t seq;
    uint8_t ack_seq;
    uint8_t ack_bitmap;
} knwp2_udp_hdr4_t;

/* Inline ring-buffer endpoint for Plain UDP / WebRTC DataChannel. */
typedef struct knwp2_udp_endpoint {
    uint32_t          ring_seq[KNWP2_UDP_RING_SIZE];
    uint8_t           ring_valid[KNWP2_UDP_RING_SIZE];
    knwp2_s2c_frame_t ring_frames[KNWP2_UDP_RING_SIZE];
    uint32_t          last_acked_seq;
    uint8_t           has_acked;
    uint8_t           _pad[3];
    knwp2_s2c_state_t scratch;
} knwp2_udp_endpoint_t;

/* Inline XOR FEC accumulator (max 2048 B packet size, zero malloc). */
#define KNWP2_FEC_MAX_PKT 2048u
typedef struct knwp2_fec_group {
    uint8_t  parity[KNWP2_FEC_MAX_PKT];
    size_t   max_len;
    size_t   len_parity;
    uint32_t count;
} knwp2_fec_group_t;

/* ---- Core API ---- */
uint32_t knwp2_abi_version(void);
uint32_t knwp2_simd_caps(void);

void knwp2_default_config(knwp2_pred_config_t *cfg);
void knwp2_s2c_reset(knwp2_s2c_state_t *st);
void knwp2_c2s_reset(knwp2_c2s_state_t *st);

/* Fast zero-alloc S2C encode/decode (returns bytes written/consumed or < 0 error). */
int knwp2_encode_s2c_fast(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
);

int knwp2_decode_s2c_fast(
    knwp2_s2c_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_s2c_frame_t *out_frame
);

/* Fast zero-alloc C2S encode/decode (returns bytes written/consumed or < 0 error). */
int knwp2_encode_c2s_fast(
    knwp2_c2s_state_t *st,
    const knwp2_c2s_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
);

int knwp2_decode_c2s_fast(
    knwp2_c2s_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_c2s_frame_t *out_frame
);

/* WebTransport dual-channel split (sets *is_reliable = 1 for stream, 0 for datagram). */
int knwp2_encode_webtransport(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap,
    int *is_reliable
);

/* Plain UDP / WebRTC DataChannel ring-buffered ack-delta endpoint. */
void knwp2_udp_reset(knwp2_udp_endpoint_t *ep);
void knwp2_udp_mark_acked(knwp2_udp_endpoint_t *ep, uint32_t seq);

int knwp2_udp_encode(
    knwp2_udp_endpoint_t *ep,
    uint32_t seq,
    uint8_t ack_seq,
    uint8_t ack_bitmap,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    uint8_t *out,
    size_t out_cap
);

int knwp2_udp_decode(
    knwp2_udp_endpoint_t *ep,
    const uint8_t *pkt,
    size_t pkt_len,
    const knwp2_pred_config_t *cfg,
    knwp2_udp_hdr4_t *out_hdr,
    knwp2_s2c_frame_t *out_frame,
    int *out_applied
);

/* AVX2-accelerated XOR FEC parity helpers. */
void knwp2_fec_reset(knwp2_fec_group_t *fg);
int  knwp2_fec_feed(knwp2_fec_group_t *fg, const uint8_t *pkt, size_t len);
int  knwp2_fec_recover(
    const knwp2_fec_group_t *fg,
    const uint8_t *const *received_pkts,
    const size_t *received_lens,
    size_t received_count,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
);

/* L1-resident table-driven 4-way interleaved tANS (FSE). */
int knwp2_tans_build(knwp2_tans_table_t *tbl, const uint16_t freqs[256]);
void knwp2_tans_uniform_freqs(uint16_t freqs[256]);

int knwp2_tans_encode4(
    const knwp2_tans_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    uint8_t *rev_scratch,
    size_t rev_cap
);

int knwp2_tans_decode4(
    const knwp2_tans_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    size_t out_len,
    uint8_t *out,
    size_t out_cap
);

/* Wave 2: Context-switched 2-table 4-way interleaved tANS (prev<=thresh vs prev>thresh). */
int knwp2_tans_encode2_4(
    const knwp2_tans_table_t *tbl_lo,
    const knwp2_tans_table_t *tbl_hi,
    uint8_t split_thresh,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    uint8_t *rev_scratch,
    size_t rev_cap
);

int knwp2_tans_decode2_4(
    const knwp2_tans_table_t *tbl_lo,
    const knwp2_tans_table_t *tbl_hi,
    uint8_t split_thresh,
    const uint8_t *in,
    size_t in_len,
    size_t out_len,
    uint8_t *out,
    size_t out_cap
);

/* Wave 2: Adaptive FEC controller (0%->OFF, 0.5-3.5%->K=8, >=3.5%->K=4). */
typedef struct knwp2_adaptive_fec {
    uint32_t loss_ema_q16;
    uint32_t current_k;
} knwp2_adaptive_fec_t;

void     knwp2_afec_reset(knwp2_adaptive_fec_t *af);
void     knwp2_afec_observe(knwp2_adaptive_fec_t *af, int lost);
uint32_t knwp2_afec_k(const knwp2_adaptive_fec_t *af);

/* Wave 2: Pluggable callback streaming wrapper for holyWisp (zero malloc). */
typedef int (*knwp2_send_fn)(void *io_ctx, const uint8_t *data, size_t len, int is_reliable);
typedef int (*knwp2_recv_fn)(void *io_ctx, uint8_t *buf, size_t cap, int *out_is_reliable);

#define KNWP2_STREAM_COALESCE_CAP 4096u
#define KNWP2_STREAM_TX_BUF_CAP   4096u

typedef struct knwp2_stream {
    knwp2_transport_profile_t profile;
    knwp2_pred_config_t       cfg;
    knwp2_send_fn             send_cb;
    knwp2_recv_fn             recv_cb;
    void                     *io_ctx;
    knwp2_s2c_state_t         s2c_enc;
    knwp2_s2c_state_t         s2c_dec;
    knwp2_c2s_state_t         c2s_enc;
    knwp2_c2s_state_t         c2s_dec;
    knwp2_udp_endpoint_t      udp_tx;
    knwp2_udp_endpoint_t      udp_rx;
    knwp2_fec_group_t         fec_tx;
    knwp2_adaptive_fec_t      afec;
    uint32_t                  tx_seq;
    uint8_t                   rx_ack_seq;
    uint8_t                   rx_ack_bitmap;
    uint8_t                   has_rx;
    uint8_t                   _pad;
    uint8_t                   tx_buf[KNWP2_STREAM_TX_BUF_CAP];
    uint8_t                   coalesce_buf[KNWP2_STREAM_COALESCE_CAP];
    size_t                    coalesce_len;
    uint32_t                  coalesce_count;
} knwp2_stream_t;

int knwp2_stream_init(
    knwp2_stream_t *s,
    knwp2_transport_profile_t profile,
    const knwp2_pred_config_t *cfg,
    knwp2_send_fn send_cb,
    knwp2_recv_fn recv_cb,
    void *io_ctx
);
void knwp2_stream_reset(knwp2_stream_t *s);
void knwp2_stream_on_ack(knwp2_stream_t *s, uint32_t seq, int lost);
int  knwp2_stream_send_s2c(knwp2_stream_t *s, const knwp2_s2c_frame_t *frame, int force_kf);
int  knwp2_stream_recv_s2c(knwp2_stream_t *s, knwp2_s2c_frame_t *out_frame, int *out_applied);
int  knwp2_stream_send_c2s(knwp2_stream_t *s, const knwp2_c2s_frame_t *frame, int force_kf);
int  knwp2_stream_recv_c2s(knwp2_stream_t *s, knwp2_c2s_frame_t *out_frame);
int  knwp2_stream_flush(knwp2_stream_t *s);

/* ---- Negotiated KNWP2 wire framing (magic 0x4B, 0x32 = "K2") ----
 * Backward-compatible with legacy MsgPack and KrunkNative binary streams:
 * 0x4B is a MsgPack positive fixint (75) and an unused KrunkNative NetPacket
 * type byte, so peers without KNWP2 never receive framed packets and inbound
 * frames without the [0x4B, 0x32] prefix pass straight to legacy decoders.
 */
#define KNWP2_WIRE_MAGIC0     0x4Bu /* 'K' */
#define KNWP2_WIRE_MAGIC1     0x32u /* '2' */
#define KNWP2_NET_PACKET_TYPE 0x4Bu /* 75: unused in shared.h NetPacketType */
#define KNWP2_WIRE_HDR_SIZE   3u    /* [magic0, magic1, kind | flags] */
#define KNWP2_WIRE_CAP_SIZE   6u    /* [magic0, magic1, CAP|CAP_ACK, ver, profile, cap_bits] */

#define KNWP2_WIRE_KIND_MASK  0x0Fu
#define KNWP2_WIRE_FLAG_KF          0x10u /* forced keyframe */
#define KNWP2_WIRE_FLAG_REL         0x20u /* reliable stream (WebTransport/TCP) */
#define KNWP2_WIRE_FLAG_CAP         0x40u /* capability negotiation frame (on CAP/CAP_ACK) */
#define KNWP2_WIRE_FLAG_FRAME_START 0x40u /* first packet of sync tick (on S2C: runs client_players_hide_all) */
#define KNWP2_WIRE_FLAG_V2_EXT      0x80u /* delta-encoded NetStatePacket V2 extension tail (on S2C) */

#define KNWP2_WIRE_S2C        0x01u /* S2C fast frame */
#define KNWP2_WIRE_C2S        0x02u /* C2S fast frame */
#define KNWP2_WIRE_CAP        0x03u /* capability announcement */
#define KNWP2_WIRE_UDP_S2C    0x04u /* Plain-UDP / WebRTC ack-delta S2C frame */
#define KNWP2_WIRE_CAP_ACK    0x05u /* capability acknowledgement */

#define KNWP2_CAP_S2C         (1u << 0)
#define KNWP2_CAP_C2S         (1u << 1)
#define KNWP2_CAP_UDP_ACK     (1u << 2)
#define KNWP2_CAP_WT_SPLIT    (1u << 3)
#define KNWP2_CAP_TANS        (1u << 4)
#define KNWP2_CAP_ALL         (KNWP2_CAP_S2C | KNWP2_CAP_C2S | KNWP2_CAP_UDP_ACK | KNWP2_CAP_WT_SPLIT | KNWP2_CAP_TANS)

/* Returns 1 if [data, data+len) begins with the KNWP2 magic prefix [0x4B, 0x32]. */
int knwp2_wire_is_magic(const uint8_t *data, size_t len);

/* Payload-aware knet channel selector: KNWP2 CAP/CAP_ACK stay reliable, S2C/C2S use unreliable. */
int net_packet_channel_for(uint8_t type, const uint8_t *payload, uint16_t length);

/* Returns the wire kind (KNWP2_WIRE_*) or 0 if not a valid KNWP2 wire frame. */
uint8_t knwp2_wire_sniff_kind(const uint8_t *in, size_t in_len, uint8_t *out_flags);

/* Encodes/decodes capability negotiation frames (6 bytes). */
int knwp2_wire_cap_encode(uint8_t profile, uint8_t cap_bits, uint8_t *out, size_t out_cap);
int knwp2_wire_cap_ack_encode(uint8_t profile, uint8_t cap_bits, uint8_t *out, size_t out_cap);
int knwp2_wire_cap_decode(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out_kind,
    uint8_t *out_ver,
    uint8_t *out_profile,
    uint8_t *out_cap_bits
);

/* Zero-alloc framed S2C encode/decode with [0x4B, 0x32, kind|flags] prefix. */
int knwp2_wire_encode_s2c(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t extra_flags,
    uint8_t *out,
    size_t out_cap
);
int knwp2_wire_decode_s2c(
    knwp2_s2c_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_s2c_frame_t *out_frame,
    uint8_t *out_flags
);

/* Zero-alloc framed C2S encode/decode with [0x4B, 0x32, kind|flags] prefix. */
int knwp2_wire_encode_c2s(
    knwp2_c2s_state_t *st,
    const knwp2_c2s_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
);
int knwp2_wire_decode_c2s(
    knwp2_c2s_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_c2s_frame_t *out_frame,
    uint8_t *out_flags
);

/* Zero-alloc framed UDP ack-delta S2C encode/decode with [0x4B, 0x32, kind|flags] prefix. */
int knwp2_wire_encode_udp_s2c(
    knwp2_udp_endpoint_t *ep,
    uint32_t seq,
    uint8_t ack_seq,
    uint8_t ack_bitmap,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    uint8_t *out,
    size_t out_cap
);
int knwp2_wire_decode_udp_s2c(
    knwp2_udp_endpoint_t *ep,
    const uint8_t *pkt,
    size_t pkt_len,
    const knwp2_pred_config_t *cfg,
    knwp2_udp_hdr4_t *out_hdr,
    knwp2_s2c_frame_t *out_frame,
    int *out_applied
);

#ifdef __cplusplus
}
#endif

#endif /* KNWP2_H */
