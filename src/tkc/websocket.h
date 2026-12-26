/**
 * \file websocket.h
 * \brief 跨平台 WebSocket（RFC6455）客户端抽象：
 *   - 桌面/原生端基于系统 socket 实现最小 RFC6455 客户端；
 *   - Web/WASM 端（__EMSCRIPTEN__）封装浏览器原生 emscripten_websocket_* API（单线程异步事件驱动）。
 */
#ifndef TK_WEBSOCKET_H
#define TK_WEBSOCKET_H

#include "tkc/types_def.h"

BEGIN_C_DECLS

typedef struct _tk_websocket_t tk_websocket_t;

typedef enum _tk_ws_opcode_t {
  TK_WS_OP_CONT = 0x0,
  TK_WS_OP_TEXT = 0x1,
  TK_WS_OP_BINARY = 0x2,
  TK_WS_OP_CLOSE = 0x8,
  TK_WS_OP_PING = 0x9,
  TK_WS_OP_PONG = 0xA,
} tk_ws_opcode_t;

typedef void (*tk_ws_on_open_t)(void* ctx, tk_websocket_t* ws);
typedef void (*tk_ws_on_message_t)(void* ctx, tk_websocket_t* ws, uint8_t opcode,
                                   const uint8_t* data, uint32_t len);
typedef void (*tk_ws_on_close_t)(void* ctx, tk_websocket_t* ws, int32_t code, const char* reason);
typedef void (*tk_ws_on_error_t)(void* ctx, tk_websocket_t* ws, const char* err);

typedef struct _tk_ws_callbacks_t {
  tk_ws_on_open_t on_open;
  tk_ws_on_message_t on_message;
  tk_ws_on_close_t on_close;
  tk_ws_on_error_t on_error;
  void* ctx;
} tk_ws_callbacks_t;

/** 全局初始化/反初始化（Windows 上引用计数管理 WSAStartup/WSACleanup）。 */
ret_t tk_websocket_global_init(void);
ret_t tk_websocket_global_deinit(void);

/** 同步建立 WebSocket 连接（ws://host:port/path；原生端使用，WASM 端请用 connect_async）。 */
tk_websocket_t* tk_websocket_connect(const char* url, int32_t connect_timeout_ms,
                                     int32_t handshake_timeout_ms, char** err_msg);

/** 异步建立 WebSocket 连接（WASM 端基于浏览器事件循环单线程运行，原生端也可配合 poll 使用）。 */
tk_websocket_t* tk_websocket_connect_async(const char* url, const tk_ws_callbacks_t* cbs,
                                           char** err_msg);

/** 驱动非阻塞/异步连接（WASM 下为空操作，由浏览器事件循环自动触发回调）。 */
ret_t tk_websocket_poll(tk_websocket_t* ws, int32_t timeout_ms);

/** 发送 text 或 binary 消息（原生端自动加 4 字节掩码，线程安全）。 */
ret_t tk_websocket_send_text(tk_websocket_t* ws, const char* text, uint32_t len);
ret_t tk_websocket_send_binary(tk_websocket_t* ws, const uint8_t* data, uint32_t len);

/** 阻塞接收一条完整消息（自动处理 ping/pong、close、分片重组；out_data 由 TKMEM 分配）。
 * timeout_ms < 0 表示一直阻塞；返回 RET_OK / RET_EOS / RET_TIMEOUT / RET_FAIL。 */
ret_t tk_websocket_recv(tk_websocket_t* ws, int32_t timeout_ms, uint8_t* out_opcode,
                        uint8_t** out_data, uint32_t* out_len, char** err_msg);

bool_t tk_websocket_is_open(const tk_websocket_t* ws);
bool_t tk_websocket_is_closed(const tk_websocket_t* ws);

/** 中断阻塞中的 recv（尽力发送 WS Close 帧并 shutdown 底层 socket，不释放对象）。 */
ret_t tk_websocket_shutdown(tk_websocket_t* ws);
/** 关闭并释放对象。 */
ret_t tk_websocket_close(tk_websocket_t* ws);

/* ==================== 纯 RFC6455 协议辅助（跨平台可单测） ==================== */

/** 计算 RFC6455 Sec-WebSocket-Accept（返回 TKMEM 字符串，调用者释放）。 */
char* tk_websocket_accept_key(const char* client_key);
/** 编码单帧 RFC6455 数据；mask4 非 NULL 时设置 MASK 位并做 XOR。返回 TKMEM 缓冲。 */
uint8_t* tk_websocket_encode_frame(uint8_t opcode, bool_t fin, const uint8_t* mask4,
                                   const uint8_t* payload, uint32_t payload_len,
                                   uint32_t* out_len);
/** 解码单帧 RFC6455 数据：1=成功解出 1 帧，0=字节不足，-1=协议非法。 */
int32_t tk_websocket_decode_frame(const uint8_t* buf, uint32_t len, uint8_t* out_opcode,
                                  bool_t* out_fin, bool_t* out_masked, uint8_t** out_payload,
                                  uint32_t* out_payload_len, uint32_t* out_consumed);

END_C_DECLS

#endif /*TK_WEBSOCKET_H*/
