// Which knet channel each game packet rides (shared/include/knet.h).
#include <knet.h>
#include <knwp2.h>
#include <net_input_delta.h>
#include <shared.h>

int net_packet_channel(const uint8_t type) {
    switch (type) {
        case NET_PACKET_STATE:       // the per-tick player sync: a newer snapshot replaces a lost one
        case NET_PACKET_STATE_DELTA:
            return KNET_SEND_UNRELIABLE;
        case NET_PACKET_INPUT:       // inputs: the server dedupes by seq (player_accept_input),
        case NET_PACKET_INPUT_BATCH: // so the redundant repeats cost nothing
        case NET_PACKET_INPUT_DELTA:
        case NET_PACKET_PING:        // a lost probe or pong would cost a whole ping interval
        case NET_PACKET_PONG:
            return KNET_SEND_REDUNDANT;
        default:                     // spawns, kills, chat, recon, map stream, join ...
            return KNET_SEND_RELIABLE;
    }
}

int net_packet_channel_for(const uint8_t type, const uint8_t *payload, const uint16_t length) {
    if (type == KNWP2_NET_PACKET_TYPE && knwp2_wire_is_magic(payload, length)) {
        const uint8_t kind = knwp2_wire_sniff_kind(payload, length, NULL);
        if (kind == KNWP2_WIRE_CAP || kind == KNWP2_WIRE_CAP_ACK) {
            return KNET_SEND_RELIABLE;
        }
        return KNET_SEND_UNRELIABLE;
    }
    return net_packet_channel(type);
}
