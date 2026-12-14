#pragma once
// Delta-compressed C->S input batch (NET_PACKET_INPUT_DELTA = 38, patch 8+).
// Replaces 24-byte NetInputPacket arrays when frame seqs are consecutive and move_dir fits in
// int8_t. Uses exact float bit-copies for changed delta/x_dir/y_dir so client prediction and
// server simulation match bit-for-bit with zero reconciliation drift.
//
// Wire layout:
//   [uint8_t count (1..NET_INPUT_BATCH_MAX)]
//   [int32_t first_seq]
//   for each frame i in 0..count-1 (seq = first_seq + i):
//     [uint8_t mask]
//     optional fields in bit order (0..7)
//
// Initial baseline before frame 0: delta=0, x_dir=0, y_dir=0, move_dir=-1, flags=0, slowdown=0.
// swap and scroll are stateless per frame (omitted when 0).
#include <shared.h>
#include <stddef.h>
#include <stdint.h>

#define NET_PACKET_INPUT_DELTA 38

#define NET_ID_DELTA_DIFF (1u << 0) // float delta (4 B), omitted if bit-identical to previous frame
#define NET_ID_X_DIR      (1u << 1) // float x_dir (4 B), omitted if bit-identical to previous frame
#define NET_ID_Y_DIR      (1u << 2) // float y_dir (4 B), omitted if bit-identical to previous frame
#define NET_ID_MOVE       (1u << 3) // int8_t move_dir (1 B, -1 or 0..7), omitted if unchanged
#define NET_ID_FLAGS      (1u << 4) // uint8_t flags (1 B), omitted if unchanged
#define NET_ID_SWAP       (1u << 5) // uint8_t swap (1 B), omitted if 0
#define NET_ID_SLOWDOWN   (1u << 6) // uint8_t slowdown (1 B), omitted if unchanged
#define NET_ID_SCROLL     (1u << 7) // int8_t scroll (1 B), omitted if 0

#define NET_INPUT_DELTA_HEADER_SIZE 5  // uint8_t count + int32_t first_seq
#define NET_INPUT_DELTA_FRAME_MAX   18 // mask(1) + delta(4) + x_dir(4) + y_dir(4) + move(1) + flags(1) + swap(1) + slowdown(1) + scroll(1)

// Encodes `count` consecutive NetInputPackets into `out` (capacity `cap`).
// Returns encoded byte length, or 0 if frames cannot be encoded (empty, > NET_INPUT_BATCH_MAX,
// non-consecutive seq, move_dir out of int8_t range, or buffer too small).
size_t net_input_delta_encode(uint8_t *out, size_t cap, const NetInputPacket *frames, size_t count);

// Decodes a NET_PACKET_INPUT_DELTA payload into `batch`. Returns 1 on success, 0 if malformed.
int net_input_delta_decode(NetInputBatchPacket *batch, const uint8_t *in, size_t len);
