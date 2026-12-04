#include "protocol.h"

#include <stdlib.h>

const char *msg_type_name(int type) {
  switch (type) {
    case MSG_HELLO: return "HELLO";
    case MSG_HELLO_OK: return "HELLO_OK";
    case MSG_HELLO_FAIL: return "HELLO_FAIL";
    case MSG_HEARTBEAT: return "HEARTBEAT";
    case MSG_DIAG_REQUEST: return "DIAG_REQUEST";
    case MSG_DIAG_RESPONSE: return "DIAG_RESPONSE";
    case MSG_REMOTE_REQUEST: return "REMOTE_REQUEST";
    case MSG_REMOTE_ACCEPT: return "REMOTE_ACCEPT";
    case MSG_REMOTE_REFUSE: return "REMOTE_REFUSE";
    case MSG_REMOTE_END: return "REMOTE_END";
    case MSG_CONTROL_CHANGED: return "CONTROL_CHANGED";
    case MSG_FRAME: return "FRAME";
    case MSG_FRAME_ACK: return "FRAME_ACK";
    case MSG_INPUT: return "INPUT";
    case MSG_BYE: return "BYE";
    default: return "?";
  }
}

int msg_type_valid(int type) { return msg_type_name(type)[0] != '?'; }

void proto_pack_header(uint8_t out[PROTO_HDR_SIZE], uint8_t type, uint32_t len) {
  out[0] = PROTO_VERSION;
  out[1] = type;
  out[2] = 0;
  out[3] = 0;
  out[4] = (uint8_t)(len >> 24);
  out[5] = (uint8_t)(len >> 16);
  out[6] = (uint8_t)(len >> 8);
  out[7] = (uint8_t)(len);
}

int proto_parse_header(const uint8_t in[PROTO_HDR_SIZE], uint8_t *type, uint32_t *len) {
  uint32_t l = ((uint32_t)in[4] << 24) | ((uint32_t)in[5] << 16) |
               ((uint32_t)in[6] << 8) | (uint32_t)in[7];
  if (in[0] != PROTO_VERSION) return -1;
  if (!msg_type_valid(in[1])) return -1;
  if (l > PROTO_MAX_PAYLOAD) return -1;
  *type = in[1];
  *len = l;
  return 0;
}

void msg_free(msg_t *m) {
  if (m == NULL) return;
  free(m->data);
  m->data = NULL;
  m->len = 0;
}
