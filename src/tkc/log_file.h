/**
 * File:   log_file.h
 * Author: AWTK Develop Team
 * Brief:  write log to file and record crash info
 *
 * Copyright (c) 2018 - 2026 Guangzhou ZHIYUAN Electronics Co.,Ltd.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * file LICENSE for more details.
 */

/**
 * History:
 * ================================================================
 * 2026-12-15 从 piGui 的 util.c 迁入：日志文件 + AWTK 日志钩子 + 崩溃现场（SEH/signal）。
 * ================================================================
 */

#ifndef TK_LOG_FILE_H
#define TK_LOG_FILE_H

#include "tkc/types_def.h"

BEGIN_C_DECLS

/**
 * @method log_file_open
 * 打开日志文件（优先 exe 同目录 <app>.log，其次 appdata/<app>/、temp/<app>/）。
 * 环境变量 <APP>_LOG 可指定路径，<APP>_NOLOG=1 不写文件。
 * @param {const char*} app_name 应用名（同时决定环境变量前缀和日志文件名）。
 * @param {const char*} version 版本号（写启动行）。
 * @param {const char*} argv0 启动参数 0（可为 NULL）。
 * @return {ret_t} 返回 RET_OK 表示成功，否则表示失败。
 */
ret_t log_file_open(const char* app_name, const char* version, const char* argv0);

/**
 * @method log_file_install
 * 把 AWTK 的日志钩到文件，并装崩溃处理器和终止信号处理器。
 */
void log_file_install(void);

/**
 * @method log_file_printf
 * 往日志文件（和 stdout）写一行带时间戳的文字。
 * @param {const char*} tag 级别标签（如 STEP / ERR）。
 * @param {const char*} fmt 格式串。
 * @return {void} 无。
 */
void log_file_printf(const char* tag, const char* fmt, ...);

/**
 * @method log_file_flush
 * 立即把日志刷到磁盘。
 */
void log_file_flush(void);

/**
 * @method log_file_path
 * 当前日志文件路径（没打开时返回提示串）。
 * @return {const char*} 日志路径。
 */
const char* log_file_path(void);

END_C_DECLS

#endif /*TK_LOG_FILE_H*/
