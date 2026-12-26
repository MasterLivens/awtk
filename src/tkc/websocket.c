/**
 * \file websocket.c
 * \brief 跨平台 WebSocket（RFC6455）客户端实现（Win32/POSIX 原生 socket + Emscripten WebSocket）。
 */
#include "tkc/websocket.h"
#include "tkc/crypto.h"
#include "tkc/mem.h"
#include "tkc/mutex.h"
#include "tkc/time_now.h"
#include "tkc/utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TK_WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define TK_WS_MAX_FRAME (16u * 1024u * 1024u + 4096u)
#define TK_WS_MAX_HTTP_HDR 16384u

/* ==================== 跨平台纯 RFC6455 辅助 ==================== */

static char* tk_ws_strdup(const char* s) {
  size_t n;
  char* out;
  if (s == NULL) return NULL;
  n = strlen(s);
  out = (char*)TKMEM_ALLOC(n + 1u);
  if (out != NULL) memcpy(out, s, n + 1u);
  return out;
}

static char* tk_ws_base64_encode(const uint8_t* data, uint32_t len) {
  static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t need = (size_t)4u * (((size_t)len + 2u) / 3u) + 1u;
  char* out = (char*)TKMEM_ALLOC(need);
  uint32_t n = 0;
  size_t o = 0;
  if (out == NULL) return NULL;
  while (n < len) {
    uint32_t v = 0;
    int32_t bytes;
    for (bytes = 0; bytes < 3 && n < len; bytes++) {
      v = (v << 8) | (uint32_t)data[n++];
    }
    v <<= (3 - bytes) * 8;
    out[o++] = kB64[(v >> 18) & 0x3Fu];
    out[o++] = kB64[(v >> 12) & 0x3Fu];
    out[o++] = bytes >= 2 ? kB64[(v >> 6) & 0x3Fu] : '=';
    out[o++] = bytes >= 3 ? kB64[v & 0x3Fu] : '=';
  }
  out[o] = '\0';
  return out;
}

char* tk_websocket_accept_key(const char* client_key) {
  uint8_t digest[20];
  size_t klen, glen;
  char* concat;
  char* out;
  if (client_key == NULL || client_key[0] == '\0') return NULL;
  klen = strlen(client_key);
  glen = strlen(TK_WS_GUID);
  concat = (char*)TKMEM_ALLOC(klen + glen + 1u);
  if (concat == NULL) return NULL;
  memcpy(concat, client_key, klen);
  memcpy(concat + klen, TK_WS_GUID, glen + 1u);
  if (tk_crypto_sha1((const uint8_t*)concat, (uint32_t)(klen + glen), digest) != RET_OK) {
    TKMEM_FREE(concat);
    return NULL;
  }
  TKMEM_FREE(concat);
  out = tk_ws_base64_encode(digest, 20u);
  return out;
}

uint8_t* tk_websocket_encode_frame(uint8_t opcode, bool_t fin, const uint8_t* mask4,
                                   const uint8_t* payload, uint32_t payload_len,
                                   uint32_t* out_len) {
  uint32_t hdr_len;
  uint32_t total;
  uint8_t* out;
  uint32_t off;
  if (out_len != NULL) *out_len = 0;
  if (payload_len > TK_WS_MAX_FRAME) return NULL;
  if (payload_len < 126u)
    hdr_len = 2u;
  else if (payload_len < 65536u)
    hdr_len = 4u;
  else
    hdr_len = 10u;
  total = hdr_len + (mask4 != NULL ? 4u : 0u) + payload_len;
  out = (uint8_t*)TKMEM_ALLOC(total > 0 ? total : 1u);
  if (out == NULL) return NULL;
  out[0] = (uint8_t)((fin ? 0x80u : 0x00u) | (opcode & 0x0Fu));
  if (payload_len < 126u) {
    out[1] = (uint8_t)((mask4 != NULL ? 0x80u : 0x00u) | (uint8_t)payload_len);
    off = 2u;
  } else if (payload_len < 65536u) {
    out[1] = (uint8_t)((mask4 != NULL ? 0x80u : 0x00u) | 126u);
    out[2] = (uint8_t)((payload_len >> 8) & 0xFFu);
    out[3] = (uint8_t)(payload_len & 0xFFu);
    off = 4u;
  } else {
    uint64_t plen64 = (uint64_t)payload_len;
    int32_t i;
    out[1] = (uint8_t)((mask4 != NULL ? 0x80u : 0x00u) | 127u);
    for (i = 0; i < 8; i++) {
      out[2 + i] = (uint8_t)((plen64 >> (56 - 8 * i)) & 0xFFu);
    }
    off = 10u;
  }
  if (mask4 != NULL) {
    uint32_t i;
    memcpy(out + off, mask4, 4u);
    off += 4u;
    for (i = 0; i < payload_len; i++) {
      out[off + i] = (uint8_t)(payload[i] ^ mask4[i & 3u]);
    }
  } else if (payload_len > 0 && payload != NULL) {
    memcpy(out + off, payload, payload_len);
  }
  if (out_len != NULL) *out_len = total;
  return out;
}

int32_t tk_websocket_decode_frame(const uint8_t* buf, uint32_t len, uint8_t* out_opcode,
                                  bool_t* out_fin, bool_t* out_masked, uint8_t** out_payload,
                                  uint32_t* out_payload_len, uint32_t* out_consumed) {
  uint8_t b0, b1, opcode, len7;
  bool_t fin, masked;
  uint32_t off = 2u;
  uint64_t plen = 0;
  uint32_t need;
  uint8_t* payload = NULL;
  if (out_payload != NULL) *out_payload = NULL;
  if (out_payload_len != NULL) *out_payload_len = 0;
  if (out_consumed != NULL) *out_consumed = 0;
  if (buf == NULL || len < 2u) return 0;

  b0 = buf[0];
  b1 = buf[1];
  if ((b0 & 0x70u) != 0u) return -1;
  fin = (b0 & 0x80u) != 0u ? TRUE : FALSE;
  opcode = (uint8_t)(b0 & 0x0Fu);
  masked = (b1 & 0x80u) != 0u ? TRUE : FALSE;
  len7 = (uint8_t)(b1 & 0x7Fu);

  if (len7 < 126u) {
    plen = len7;
  } else if (len7 == 126u) {
    if (len < 4u) return 0;
    plen = ((uint64_t)buf[2] << 8) | (uint64_t)buf[3];
    off = 4u;
  } else {
    int32_t i;
    if (len < 10u) return 0;
    if ((buf[2] & 0x80u) != 0u) return -1;
    plen = 0;
    for (i = 0; i < 8; i++) plen = (plen << 8) | (uint64_t)buf[2 + i];
    off = 10u;
  }

  if (plen > (uint64_t)TK_WS_MAX_FRAME) return -1;
  if (opcode >= 0x8u && (!fin || plen > 125u)) return -1;

  need = off + (masked ? 4u : 0u) + (uint32_t)plen;
  if (len < need) return 0;

  if (out_payload != NULL) {
    payload = (uint8_t*)TKMEM_ALLOC(plen > 0 ? (uint32_t)plen : 1u);
    if (payload == NULL) return -1;
    if (masked) {
      const uint8_t* mask = buf + off;
      const uint8_t* src = buf + off + 4u;
      uint32_t i;
      for (i = 0; i < (uint32_t)plen; i++) payload[i] = (uint8_t)(src[i] ^ mask[i & 3u]);
    } else if (plen > 0) {
      memcpy(payload, buf + off, (size_t)plen);
    }
    *out_payload = payload;
  }
  if (out_opcode != NULL) *out_opcode = opcode;
  if (out_fin != NULL) *out_fin = fin;
  if (out_masked != NULL) *out_masked = masked;
  if (out_payload_len != NULL) *out_payload_len = (uint32_t)plen;
  if (out_consumed != NULL) *out_consumed = need;
  return 1;
}

/* ==================== Emscripten (Browser WASM) 实现 ==================== */
#ifdef __EMSCRIPTEN__

#include <emscripten/websocket.h>

struct _tk_websocket_t {
  EMSCRIPTEN_WEBSOCKET_T handle;
  tk_ws_callbacks_t cbs;
  bool_t open;
  bool_t closed;
};

ret_t tk_websocket_global_init(void) {
  return RET_OK;
}

ret_t tk_websocket_global_deinit(void) {
  return RET_OK;
}

static EM_BOOL em_ws_on_open(int event_type, const EmscriptenWebSocketOpenEvent* e, void* user_data) {
  tk_websocket_t* ws = (tk_websocket_t*)user_data;
  (void)event_type;
  (void)e;
  if (ws == NULL || ws->closed) return EM_TRUE;
  ws->open = TRUE;
  if (ws->cbs.on_open != NULL) ws->cbs.on_open(ws->cbs.ctx, ws);
  return EM_TRUE;
}

static EM_BOOL em_ws_on_message(int event_type, const EmscriptenWebSocketMessageEvent* e,
                                void* user_data) {
  tk_websocket_t* ws = (tk_websocket_t*)user_data;
  uint8_t opcode;
  uint32_t len;
  (void)event_type;
  if (ws == NULL || ws->closed || e == NULL) return EM_TRUE;
  opcode = e->isText ? (uint8_t)TK_WS_OP_TEXT : (uint8_t)TK_WS_OP_BINARY;
  len = (uint32_t)e->numBytes;
  /* Emscripten 对文本消息 numBytes 包含尾 '\0'，剥掉它以对齐 RFC6455 payload */
  if (e->isText && len > 0 && e->data[len - 1] == 0) len--;
  if (ws->cbs.on_message != NULL) ws->cbs.on_message(ws->cbs.ctx, ws, opcode, e->data, len);
  return EM_TRUE;
}

static EM_BOOL em_ws_on_error(int event_type, const EmscriptenWebSocketErrorEvent* e,
                              void* user_data) {
  tk_websocket_t* ws = (tk_websocket_t*)user_data;
  (void)event_type;
  (void)e;
  if (ws == NULL || ws->closed) return EM_TRUE;
  if (ws->cbs.on_error != NULL) ws->cbs.on_error(ws->cbs.ctx, ws, "WebSocket error");
  return EM_TRUE;
}

static EM_BOOL em_ws_on_close(int event_type, const EmscriptenWebSocketCloseEvent* e,
                              void* user_data) {
  tk_websocket_t* ws = (tk_websocket_t*)user_data;
  (void)event_type;
  if (ws == NULL || ws->closed) return EM_TRUE;
  ws->open = FALSE;
  ws->closed = TRUE;
  if (ws->cbs.on_close != NULL) {
    ws->cbs.on_close(ws->cbs.ctx, ws, e != NULL ? (int32_t)e->code : 1006,
                     e != NULL ? e->reason : "");
  }
  return EM_TRUE;
}

tk_websocket_t* tk_websocket_connect(const char* url, int32_t connect_timeout_ms,
                                     int32_t handshake_timeout_ms, char** err_msg) {
  (void)url;
  (void)connect_timeout_ms;
  (void)handshake_timeout_ms;
  if (err_msg != NULL) *err_msg = tk_ws_strdup("WASM 环境不支持阻塞 WebSocket，请使用异步接口");
  return NULL;
}

tk_websocket_t* tk_websocket_connect_async(const char* url, const tk_ws_callbacks_t* cbs,
                                           char** err_msg) {
  EmscriptenWebSocketCreateAttributes attr;
  tk_websocket_t* ws;
  if (err_msg != NULL) *err_msg = NULL;
  if (url == NULL || url[0] == '\0') {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket URL 为空");
    return NULL;
  }
  if (!emscripten_websocket_is_supported()) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("当前浏览器不支持 WebSocket");
    return NULL;
  }
  ws = TKMEM_ZALLOC(tk_websocket_t);
  if (ws == NULL) return NULL;
  if (cbs != NULL) ws->cbs = *cbs;
  emscripten_websocket_init_create_attributes(&attr);
  attr.url = url;
  attr.protocols = NULL;
  attr.createOnMainThread = EM_TRUE;
  ws->handle = emscripten_websocket_new(&attr);
  if (ws->handle <= 0) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("创建浏览器 WebSocket 失败");
    TKMEM_FREE(ws);
    return NULL;
  }
  emscripten_websocket_set_onopen_callback(ws->handle, ws, em_ws_on_open);
  emscripten_websocket_set_onmessage_callback(ws->handle, ws, em_ws_on_message);
  emscripten_websocket_set_onerror_callback(ws->handle, ws, em_ws_on_error);
  emscripten_websocket_set_onclose_callback(ws->handle, ws, em_ws_on_close);
  return ws;
}

ret_t tk_websocket_poll(tk_websocket_t* ws, int32_t timeout_ms) {
  (void)ws;
  (void)timeout_ms;
  return RET_OK;
}

ret_t tk_websocket_send_text(tk_websocket_t* ws, const char* text, uint32_t len) {
  char* copy;
  EMSCRIPTEN_RESULT r;
  if (ws == NULL || text == NULL || !ws->open || ws->closed) return RET_BAD_PARAMS;
  copy = (char*)TKMEM_ALLOC((size_t)len + 1u);
  if (copy == NULL) return RET_OOM;
  memcpy(copy, text, len);
  copy[len] = '\0';
  r = emscripten_websocket_send_utf8_text(ws->handle, copy);
  TKMEM_FREE(copy);
  return r == EMSCRIPTEN_RESULT_SUCCESS ? RET_OK : RET_FAIL;
}

ret_t tk_websocket_send_binary(tk_websocket_t* ws, const uint8_t* data, uint32_t len) {
  EMSCRIPTEN_RESULT r;
  if (ws == NULL || !ws->open || ws->closed) return RET_BAD_PARAMS;
  r = emscripten_websocket_send_binary(ws->handle, (void*)data, len);
  return r == EMSCRIPTEN_RESULT_SUCCESS ? RET_OK : RET_FAIL;
}

ret_t tk_websocket_recv(tk_websocket_t* ws, int32_t timeout_ms, uint8_t* out_opcode,
                        uint8_t** out_data, uint32_t* out_len, char** err_msg) {
  (void)ws;
  (void)timeout_ms;
  (void)out_opcode;
  (void)out_data;
  (void)out_len;
  if (err_msg != NULL) *err_msg = tk_ws_strdup("WASM 端请使用异步回调接收消息");
  return RET_NOT_IMPL;
}

bool_t tk_websocket_is_open(const tk_websocket_t* ws) {
  return (ws != NULL && ws->open && !ws->closed) ? TRUE : FALSE;
}

bool_t tk_websocket_is_closed(const tk_websocket_t* ws) {
  return (ws == NULL || ws->closed) ? TRUE : FALSE;
}

ret_t tk_websocket_shutdown(tk_websocket_t* ws) {
  if (ws == NULL || ws->closed) return RET_OK;
  ws->open = FALSE;
  ws->closed = TRUE;
  if (ws->handle > 0) emscripten_websocket_close(ws->handle, 1000, "closed");
  return RET_OK;
}

ret_t tk_websocket_close(tk_websocket_t* ws) {
  if (ws == NULL) return RET_OK;
  ws->open = FALSE;
  ws->closed = TRUE;
  if (ws->handle > 0) {
    emscripten_websocket_set_onopen_callback(ws->handle, NULL, NULL);
    emscripten_websocket_set_onmessage_callback(ws->handle, NULL, NULL);
    emscripten_websocket_set_onerror_callback(ws->handle, NULL, NULL);
    emscripten_websocket_set_onclose_callback(ws->handle, NULL, NULL);
    emscripten_websocket_close(ws->handle, 1000, "closed");
    emscripten_websocket_delete(ws->handle);
    ws->handle = 0;
  }
  TKMEM_FREE(ws);
  return RET_OK;
}

/* ==================== Win32 / POSIX 原生实现 ==================== */
#else

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET tk_ws_sock_t;
#define TK_WS_SOCK_INVALID INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int tk_ws_sock_t;
#define TK_WS_SOCK_INVALID (-1)
#endif

struct _tk_websocket_t {
  tk_ws_sock_t fd;
  tk_mutex_t* send_lock;
  uint8_t* rx_buf;
  uint32_t rx_len;
  uint32_t rx_cap;
  uint8_t frag_opcode;
  uint8_t* frag_buf;
  uint32_t frag_len;
  uint32_t frag_cap;
  bool_t open;
  bool_t closed;
  bool_t shutdown_called;
  tk_ws_callbacks_t cbs;
};

#ifdef _WIN32
static int32_t s_wsa_ref = 0;
#endif

ret_t tk_websocket_global_init(void) {
#ifdef _WIN32
  if (s_wsa_ref == 0) {
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return RET_FAIL;
  }
  s_wsa_ref++;
#endif
  return RET_OK;
}

ret_t tk_websocket_global_deinit(void) {
#ifdef _WIN32
  if (s_wsa_ref > 0) {
    s_wsa_ref--;
    if (s_wsa_ref == 0) WSACleanup();
  }
#endif
  return RET_OK;
}

static void ws_sock_close(tk_ws_sock_t fd) {
  if (fd == TK_WS_SOCK_INVALID) return;
#ifdef _WIN32
  closesocket(fd);
#else
  close(fd);
#endif
}

static bool_t ws_sock_set_nonblock(tk_ws_sock_t fd, bool_t on) {
#ifdef _WIN32
  u_long v = on ? 1 : 0;
  return ioctlsocket(fd, FIONBIO, &v) == 0 ? TRUE : FALSE;
#else
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) return FALSE;
  if (on)
    flags |= O_NONBLOCK;
  else
    flags &= ~O_NONBLOCK;
  return fcntl(fd, F_SETFL, flags) == 0 ? TRUE : FALSE;
#endif
}

static bool_t ws_sock_wait(tk_ws_sock_t fd, bool_t for_write, int32_t timeout_ms) {
  fd_set fds;
  struct timeval tv;
  int r;
  FD_ZERO(&fds);
  FD_SET(fd, &fds);
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  r = select((int)fd + 1, for_write ? NULL : &fds, for_write ? &fds : NULL, NULL, &tv);
  return r > 0 ? TRUE : FALSE;
}

static bool_t ws_sock_wait_connect(tk_ws_sock_t fd, int32_t timeout_ms) {
  fd_set wfds;
  fd_set efds;
  struct timeval tv;
  int r;
  FD_ZERO(&wfds);
  FD_ZERO(&efds);
  FD_SET(fd, &wfds);
  FD_SET(fd, &efds);
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  r = select((int)fd + 1, NULL, &wfds, &efds, &tv);
  return r > 0 ? TRUE : FALSE;
}

static bool_t ws_buf_append(uint8_t** buf, uint32_t* len, uint32_t* cap, const uint8_t* data,
                            uint32_t n) {
  if (n == 0) return TRUE;
  if (*len + n > *cap) {
    uint32_t ncap = (*cap == 0) ? 4096u : *cap;
    uint8_t* nb;
    while (ncap < *len + n) ncap *= 2u;
    nb = (uint8_t*)TKMEM_REALLOC(*buf, ncap);
    if (nb == NULL) return FALSE;
    *buf = nb;
    *cap = ncap;
  }
  memcpy(*buf + *len, data, n);
  *len += n;
  return TRUE;
}

static bool_t ws_send_raw_unlocked(tk_websocket_t* ws, const void* data, uint32_t len) {
  const char* p = (const char*)data;
  uint32_t off = 0;
  if (ws == NULL || ws->fd == TK_WS_SOCK_INVALID || ws->closed || ws->shutdown_called) return FALSE;
  while (off < len) {
    int n = (int)send(ws->fd, p + off, (int)(len - off), 0);
    if (n <= 0) {
#ifdef _WIN32
      int e = WSAGetLastError();
      if (e == WSAEWOULDBLOCK) {
        if (!ws_sock_wait(ws->fd, TRUE, 2000)) return FALSE;
        continue;
      }
      if (e == WSAEINTR) continue;
#else
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        if (!ws_sock_wait(ws->fd, TRUE, 2000)) return FALSE;
        continue;
      }
#endif
      return FALSE;
    }
    off += (uint32_t)n;
  }
  return TRUE;
}

static ret_t ws_send_frame_unlocked(tk_websocket_t* ws, uint8_t opcode, const uint8_t* payload,
                                    uint32_t len) {
  uint8_t mask[4];
  uint8_t* frame;
  uint32_t flen = 0;
  bool_t ok;
  if (tk_crypto_random(mask, sizeof(mask)) != RET_OK) return RET_FAIL;
  frame = tk_websocket_encode_frame(opcode, TRUE, mask, payload, len, &flen);
  if (frame == NULL) return RET_OOM;
  ok = ws_send_raw_unlocked(ws, frame, flen);
  TKMEM_FREE(frame);
  return ok ? RET_OK : RET_FAIL;
}

static ret_t ws_send_frame(tk_websocket_t* ws, uint8_t opcode, const uint8_t* payload,
                           uint32_t len) {
  ret_t r;
  if (ws == NULL || ws->send_lock == NULL) return RET_BAD_PARAMS;
  tk_mutex_lock(ws->send_lock);
  r = ws_send_frame_unlocked(ws, opcode, payload, len);
  tk_mutex_unlock(ws->send_lock);
  return r;
}

static int32_t ws_recv_more(tk_websocket_t* ws, int32_t timeout_ms, uint64_t deadline,
                            char** err_msg, bool_t* out_timeout) {
  uint8_t chunk[16384];
  if (out_timeout != NULL) *out_timeout = FALSE;
  for (;;) {
    int n;
    if (timeout_ms >= 0) {
      uint64_t now = time_now_ms();
      int32_t left = now >= deadline ? 0 : (int32_t)(deadline - now);
      if (!ws_sock_wait(ws->fd, FALSE, left)) {
        if (out_timeout != NULL) *out_timeout = TRUE;
        if (err_msg != NULL) *err_msg = tk_ws_strdup("等待 WebSocket 响应超时");
        return -1;
      }
    }
    n = (int)recv(ws->fd, (char*)chunk, (int)sizeof(chunk), 0);
    if (n > 0) {
      if (!ws_buf_append(&(ws->rx_buf), &(ws->rx_len), &(ws->rx_cap), chunk, (uint32_t)n)) {
        if (err_msg != NULL) *err_msg = tk_ws_strdup("内存不足");
        ws->closed = TRUE;
        return -1;
      }
      return (int32_t)n;
    }
    if (n == 0) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 连接已断开");
      ws->closed = TRUE;
      ws->open = FALSE;
      return 0;
    }
#ifdef _WIN32
    {
      int e = WSAGetLastError();
      if (e == WSAEINTR || e == WSAEWOULDBLOCK) continue;
    }
#else
    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
#endif
    if (err_msg != NULL) *err_msg = tk_ws_strdup("读取 WebSocket 响应失败");
    ws->closed = TRUE;
    ws->open = FALSE;
    return -1;
  }
}

static bool_t ws_find_header_value(const char* hdrs, uint32_t hdr_len, const char* name, char* out,
                                   uint32_t out_cap) {
  uint32_t nlen = (uint32_t)strlen(name);
  uint32_t pos = 0;
  if (hdrs == NULL || out == NULL || out_cap == 0) return FALSE;
  out[0] = '\0';
  while (pos < hdr_len) {
    uint32_t line_end = pos;
    while (line_end < hdr_len && hdrs[line_end] != '\n') line_end++;
    {
      uint32_t llen = line_end - pos;
      if (llen > 0 && hdrs[pos + llen - 1] == '\r') llen--;
      if (llen > nlen + 1u && hdrs[pos + nlen] == ':') {
        uint32_t i;
        bool_t match = TRUE;
        for (i = 0; i < nlen; i++) {
          char a = hdrs[pos + i];
          char b = name[i];
          if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
          if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
          if (a != b) {
            match = FALSE;
            break;
          }
        }
        if (match) {
          uint32_t vstart = pos + nlen + 1u;
          uint32_t vend = pos + llen;
          uint32_t vlen;
          while (vstart < vend && (hdrs[vstart] == ' ' || hdrs[vstart] == '\t')) vstart++;
          while (vend > vstart && (hdrs[vend - 1] == ' ' || hdrs[vend - 1] == '\t')) vend--;
          vlen = vend - vstart;
          if (vlen >= out_cap) vlen = out_cap - 1u;
          memcpy(out, hdrs + vstart, vlen);
          out[vlen] = '\0';
          return TRUE;
        }
      }
    }
    pos = line_end + 1u;
  }
  return FALSE;
}

static bool_t ws_parse_url(const char* url, char* host, uint32_t host_cap, int32_t* out_port,
                           char* path, uint32_t path_cap, char** err_msg) {
  const char* p = url;
  const char* slash;
  const char* end;
  int32_t port = 80;
  if (url == NULL || host == NULL || out_port == NULL || path == NULL) return FALSE;
  if (strncmp(p, "ws://", 5) == 0) {
    p += 5;
    port = 80;
  } else if (strncmp(p, "wss://", 6) == 0) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("原生 WebSocket 暂未启用 wss:// TLS");
    return FALSE;
  } else {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket URL 必须以 ws:// 开头");
    return FALSE;
  }
  slash = strchr(p, '/');
  end = slash != NULL ? slash : p + strlen(p);
  if (slash != NULL) {
    tk_strncpy(path, slash, path_cap - 1u);
    path[path_cap - 1u] = '\0';
  } else {
    tk_strncpy(path, "/", path_cap - 1u);
  }
  if (*p == '[') {
    const char* rb = strchr(p + 1, ']');
    uint32_t hlen;
    if (rb == NULL || rb >= end) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("IPv6 WebSocket URL 格式错误");
      return FALSE;
    }
    hlen = (uint32_t)(rb - (p + 1));
    if (hlen >= host_cap) hlen = host_cap - 1u;
    memcpy(host, p + 1, hlen);
    host[hlen] = '\0';
    if (rb + 1 < end && rb[1] == ':') port = atoi(rb + 2);
  } else {
    const char* colon = NULL;
    const char* q;
    uint32_t hlen;
    for (q = p; q < end; q++) {
      if (*q == ':') colon = q;
    }
    if (colon != NULL) {
      hlen = (uint32_t)(colon - p);
      port = atoi(colon + 1);
    } else {
      hlen = (uint32_t)(end - p);
    }
    if (hlen == 0 || hlen >= host_cap) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 主机地址非法");
      return FALSE;
    }
    memcpy(host, p, hlen);
    host[hlen] = '\0';
  }
  if (port <= 0 || port > 65535) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 端口非法");
    return FALSE;
  }
  *out_port = port;
  return TRUE;
}

static tk_ws_sock_t ws_tcp_connect(const char* host, int32_t port, int32_t timeout_ms,
                                   char** err_msg) {
  struct addrinfo hints;
  struct addrinfo* res = NULL;
  char portstr[16];
  tk_ws_sock_t out = TK_WS_SOCK_INVALID;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  tk_snprintf(portstr, sizeof(portstr), "%d", (int)port);
  if (getaddrinfo(host, portstr, &hints, &res) != 0 || res == NULL) {
    if (err_msg != NULL) {
      char buf[256];
      tk_snprintf(buf, sizeof(buf), "无法解析远程主机 %s", host);
      *err_msg = tk_ws_strdup(buf);
    }
    return TK_WS_SOCK_INVALID;
  }
  {
    struct addrinfo* ai = res;
    for (; ai != NULL; ai = ai->ai_next) {
      tk_ws_sock_t fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
      int soerr = 0;
      if (fd == TK_WS_SOCK_INVALID) continue;
#ifdef _WIN32
      int slen = (int)sizeof(soerr);
#else
      socklen_t slen = sizeof(soerr);
#endif
      ws_sock_set_nonblock(fd, TRUE);
      if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) == 0) {
        ws_sock_set_nonblock(fd, FALSE);
        out = fd;
        break;
      }
      if (ws_sock_wait_connect(fd, timeout_ms)) {
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char*)&soerr, &slen) == 0 && soerr == 0) {
          ws_sock_set_nonblock(fd, FALSE);
          out = fd;
          break;
        }
      }
      ws_sock_close(fd);
    }
  }
  freeaddrinfo(res);
  if (out == TK_WS_SOCK_INVALID && err_msg != NULL) {
    char buf[256];
    tk_snprintf(buf, sizeof(buf), "连不上远程 agent %s:%d", host, (int)port);
    *err_msg = tk_ws_strdup(buf);
  }
  return out;
}

static bool_t ws_http_upgrade(tk_websocket_t* ws, const char* host, int32_t port, const char* path,
                              int32_t timeout_ms, char** err_msg) {
  uint8_t key_raw[16];
  char* ws_key = NULL;
  char* expected_accept = NULL;
  char req[1024];
  uint64_t deadline = time_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 8000);
  uint32_t hdr_end = 0;
  bool_t found_end = FALSE;
  char got_accept[128];

  if (tk_crypto_random(key_raw, sizeof(key_raw)) != RET_OK) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("无法生成 WebSocket 随机数");
    return FALSE;
  }
  ws_key = tk_ws_base64_encode(key_raw, sizeof(key_raw));
  if (ws_key == NULL) return FALSE;
  expected_accept = tk_websocket_accept_key(ws_key);
  if (expected_accept == NULL) {
    TKMEM_FREE(ws_key);
    return FALSE;
  }
  if (strchr(host, ':') != NULL) {
    tk_snprintf(req, sizeof(req),
                "GET %s HTTP/1.1\r\n"
                "Host: [%s]:%d\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: %s\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n",
                path, host, (int)port, ws_key);
  } else {
    tk_snprintf(req, sizeof(req),
                "GET %s HTTP/1.1\r\n"
                "Host: %s:%d\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: %s\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n",
                path, host, (int)port, ws_key);
  }
  TKMEM_FREE(ws_key);
  tk_mutex_lock(ws->send_lock);
  {
    bool_t sent = ws_send_raw_unlocked(ws, req, (uint32_t)strlen(req));
    tk_mutex_unlock(ws->send_lock);
    if (!sent) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("发送 WebSocket 升级请求失败");
      TKMEM_FREE(expected_accept);
      return FALSE;
    }
  }

  while (!found_end) {
    uint32_t i;
    if (ws->rx_len >= 4u) {
      for (i = 0; i + 3u < ws->rx_len; i++) {
        if (ws->rx_buf[i] == '\r' && ws->rx_buf[i + 1] == '\n' && ws->rx_buf[i + 2] == '\r' &&
            ws->rx_buf[i + 3] == '\n') {
          hdr_end = i + 4u;
          found_end = TRUE;
          break;
        }
      }
    }
    if (found_end) break;
    if (ws->rx_len > TK_WS_MAX_HTTP_HDR) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 升级响应头过长");
      TKMEM_FREE(expected_accept);
      return FALSE;
    }
    if (ws_recv_more(ws, timeout_ms, deadline, err_msg, NULL) <= 0) {
      TKMEM_FREE(expected_accept);
      return FALSE;
    }
  }

  if (hdr_end < 12u || strncmp((const char*)ws->rx_buf, "HTTP/1.1 101", 12) != 0) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("远程 agent 拒绝 WebSocket 升级（版本过旧？）");
    TKMEM_FREE(expected_accept);
    return FALSE;
  }
  if (!ws_find_header_value((const char*)ws->rx_buf, hdr_end, "Sec-WebSocket-Accept", got_accept,
                            sizeof(got_accept)) ||
      strcmp(got_accept, expected_accept) != 0) {
    if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket Sec-WebSocket-Accept 校验失败");
    TKMEM_FREE(expected_accept);
    return FALSE;
  }
  TKMEM_FREE(expected_accept);

  {
    uint32_t rest = ws->rx_len - hdr_end;
    if (rest > 0) memmove(ws->rx_buf, ws->rx_buf + hdr_end, rest);
    ws->rx_len = rest;
  }
  ws->open = TRUE;
  return TRUE;
}

tk_websocket_t* tk_websocket_connect(const char* url, int32_t connect_timeout_ms,
                                     int32_t handshake_timeout_ms, char** err_msg) {
  char host[256];
  char path[256];
  int32_t port = 0;
  tk_ws_sock_t fd;
  tk_websocket_t* ws;
  if (err_msg != NULL) *err_msg = NULL;
  if (!ws_parse_url(url, host, sizeof(host), &port, path, sizeof(path), err_msg)) return NULL;
  fd = ws_tcp_connect(host, port, connect_timeout_ms > 0 ? connect_timeout_ms : 3000, err_msg);
  if (fd == TK_WS_SOCK_INVALID) return NULL;
  ws = TKMEM_ZALLOC(tk_websocket_t);
  if (ws == NULL) {
    ws_sock_close(fd);
    return NULL;
  }
  ws->fd = fd;
  ws->send_lock = tk_mutex_create();
  if (ws->send_lock == NULL) {
    ws_sock_close(fd);
    TKMEM_FREE(ws);
    return NULL;
  }
  if (!ws_http_upgrade(ws, host, port, path,
                       handshake_timeout_ms > 0 ? handshake_timeout_ms : 8000, err_msg)) {
    tk_websocket_close(ws);
    return NULL;
  }
  return ws;
}

tk_websocket_t* tk_websocket_connect_async(const char* url, const tk_ws_callbacks_t* cbs,
                                           char** err_msg) {
  tk_websocket_t* ws = tk_websocket_connect(url, 3000, 8000, err_msg);
  if (ws == NULL) return NULL;
  if (cbs != NULL) ws->cbs = *cbs;
  if (ws->cbs.on_open != NULL) ws->cbs.on_open(ws->cbs.ctx, ws);
  return ws;
}

ret_t tk_websocket_poll(tk_websocket_t* ws, int32_t timeout_ms) {
  uint8_t op = 0;
  uint8_t* data = NULL;
  uint32_t len = 0;
  ret_t r;
  if (ws == NULL || ws->closed) return RET_EOS;
  r = tk_websocket_recv(ws, timeout_ms >= 0 ? timeout_ms : 0, &op, &data, &len, NULL);
  if (r == RET_OK) {
    if (ws->cbs.on_message != NULL) ws->cbs.on_message(ws->cbs.ctx, ws, op, data, len);
    TKMEM_FREE(data);
    return RET_OK;
  }
  if (r == RET_EOS) {
    if (ws->cbs.on_close != NULL) ws->cbs.on_close(ws->cbs.ctx, ws, 1000, "");
  }
  return r;
}

ret_t tk_websocket_send_text(tk_websocket_t* ws, const char* text, uint32_t len) {
  if (ws == NULL || text == NULL || !ws->open || ws->closed) return RET_BAD_PARAMS;
  return ws_send_frame(ws, TK_WS_OP_TEXT, (const uint8_t*)text, len);
}

ret_t tk_websocket_send_binary(tk_websocket_t* ws, const uint8_t* data, uint32_t len) {
  if (ws == NULL || !ws->open || ws->closed) return RET_BAD_PARAMS;
  return ws_send_frame(ws, TK_WS_OP_BINARY, data, len);
}

ret_t tk_websocket_recv(tk_websocket_t* ws, int32_t timeout_ms, uint8_t* out_opcode,
                        uint8_t** out_data, uint32_t* out_len, char** err_msg) {
  uint64_t deadline = timeout_ms >= 0 ? time_now_ms() + (uint64_t)timeout_ms : 0;
  if (out_opcode != NULL) *out_opcode = 0;
  if (out_data != NULL) *out_data = NULL;
  if (out_len != NULL) *out_len = 0;
  if (ws == NULL) return RET_BAD_PARAMS;

  while (!ws->closed) {
    uint8_t opcode = 0;
    bool_t fin = FALSE;
    bool_t masked = FALSE;
    uint8_t* payload = NULL;
    uint32_t plen = 0;
    uint32_t consumed = 0;
    int32_t dec = tk_websocket_decode_frame(ws->rx_buf, ws->rx_len, &opcode, &fin, &masked,
                                            &payload, &plen, &consumed);
    if (dec == 0) {
      bool_t timed_out = FALSE;
      int32_t got = ws_recv_more(ws, timeout_ms, deadline, err_msg, &timed_out);
      if (got == 0) return RET_EOS;
      if (got < 0) return timed_out ? RET_TIMEOUT : RET_FAIL;
      continue;
    }
    if (dec < 0) {
      if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 帧格式非法");
      ws->closed = TRUE;
      ws->open = FALSE;
      return RET_FAIL;
    }
    {
      uint32_t rest = ws->rx_len - consumed;
      if (rest > 0) memmove(ws->rx_buf, ws->rx_buf + consumed, rest);
      ws->rx_len = rest;
    }
    if (masked) {
      TKMEM_FREE(payload);
      if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 服务端帧不应带掩码");
      ws->closed = TRUE;
      ws->open = FALSE;
      return RET_FAIL;
    }
    if (opcode == TK_WS_OP_PING) {
      ws_send_frame(ws, TK_WS_OP_PONG, payload, plen);
      TKMEM_FREE(payload);
      continue;
    }
    if (opcode == TK_WS_OP_PONG) {
      TKMEM_FREE(payload);
      continue;
    }
    if (opcode == TK_WS_OP_CLOSE) {
      TKMEM_FREE(payload);
      if (!ws->closed && !ws->shutdown_called) ws_send_frame(ws, TK_WS_OP_CLOSE, NULL, 0);
      ws->closed = TRUE;
      ws->open = FALSE;
      return RET_EOS;
    }
    if (opcode == TK_WS_OP_TEXT || opcode == TK_WS_OP_BINARY) {
      if (ws->frag_opcode != 0) {
        TKMEM_FREE(payload);
        if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 分片状态非法");
        ws->closed = TRUE;
        ws->open = FALSE;
        return RET_FAIL;
      }
      if (fin) {
        if (out_opcode != NULL) *out_opcode = opcode;
        if (out_data != NULL)
          *out_data = payload;
        else
          TKMEM_FREE(payload);
        if (out_len != NULL) *out_len = plen;
        return RET_OK;
      }
      ws->frag_opcode = opcode;
      ws->frag_len = 0;
      if (!ws_buf_append(&(ws->frag_buf), &(ws->frag_len), &(ws->frag_cap), payload, plen)) {
        TKMEM_FREE(payload);
        if (err_msg != NULL) *err_msg = tk_ws_strdup("内存不足");
        ws->closed = TRUE;
        return RET_OOM;
      }
      TKMEM_FREE(payload);
      continue;
    }
    if (opcode == TK_WS_OP_CONT) {
      if (ws->frag_opcode == 0) {
        TKMEM_FREE(payload);
        if (err_msg != NULL) *err_msg = tk_ws_strdup("意外的 WebSocket 续帧");
        ws->closed = TRUE;
        return RET_FAIL;
      }
      if (ws->frag_len + plen > TK_WS_MAX_FRAME) {
        TKMEM_FREE(payload);
        if (err_msg != NULL) *err_msg = tk_ws_strdup("WebSocket 分片消息超限");
        ws->closed = TRUE;
        return RET_FAIL;
      }
      if (!ws_buf_append(&(ws->frag_buf), &(ws->frag_len), &(ws->frag_cap), payload, plen)) {
        TKMEM_FREE(payload);
        if (err_msg != NULL) *err_msg = tk_ws_strdup("内存不足");
        ws->closed = TRUE;
        return RET_OOM;
      }
      TKMEM_FREE(payload);
      if (fin) {
        uint8_t fop = ws->frag_opcode;
        uint32_t flen = ws->frag_len;
        uint8_t* fcopy = (uint8_t*)TKMEM_ALLOC(flen > 0 ? flen : 1u);
        ws->frag_opcode = 0;
        ws->frag_len = 0;
        if (fcopy == NULL) {
          if (err_msg != NULL) *err_msg = tk_ws_strdup("内存不足");
          ws->closed = TRUE;
          return RET_OOM;
        }
        if (flen > 0) memcpy(fcopy, ws->frag_buf, flen);
        if (out_opcode != NULL) *out_opcode = fop;
        if (out_data != NULL)
          *out_data = fcopy;
        else
          TKMEM_FREE(fcopy);
        if (out_len != NULL) *out_len = flen;
        return RET_OK;
      }
      continue;
    }
    TKMEM_FREE(payload);
    if (err_msg != NULL) *err_msg = tk_ws_strdup("不支持的 WebSocket opcode");
    ws->closed = TRUE;
    return RET_FAIL;
  }
  return RET_EOS;
}

bool_t tk_websocket_is_open(const tk_websocket_t* ws) {
  return (ws != NULL && ws->open && !ws->closed) ? TRUE : FALSE;
}

bool_t tk_websocket_is_closed(const tk_websocket_t* ws) {
  return (ws == NULL || ws->closed) ? TRUE : FALSE;
}

ret_t tk_websocket_shutdown(tk_websocket_t* ws) {
  if (ws == NULL || ws->fd == TK_WS_SOCK_INVALID) return RET_OK;
  if (ws->open && !ws->closed && !ws->shutdown_called) {
    ws_send_frame(ws, TK_WS_OP_CLOSE, NULL, 0);
  }
  ws->shutdown_called = TRUE;
#ifdef _WIN32
  shutdown(ws->fd, SD_BOTH);
#else
  shutdown(ws->fd, SHUT_RDWR);
#endif
  return RET_OK;
}

ret_t tk_websocket_close(tk_websocket_t* ws) {
  if (ws == NULL) return RET_OK;
  if (ws->fd != TK_WS_SOCK_INVALID) {
    tk_websocket_shutdown(ws);
    ws_sock_close(ws->fd);
    ws->fd = TK_WS_SOCK_INVALID;
  }
  if (ws->send_lock != NULL) {
    tk_mutex_destroy(ws->send_lock);
    ws->send_lock = NULL;
  }
  TKMEM_FREE(ws->rx_buf);
  TKMEM_FREE(ws->frag_buf);
  ws->rx_buf = NULL;
  ws->frag_buf = NULL;
  TKMEM_FREE(ws);
  return RET_OK;
}

#endif /*__EMSCRIPTEN__*/
