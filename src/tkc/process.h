/**
 * File:   process.h
 * Author: AWTK Develop Team
 * Brief:  child process with pipes (platform implementation)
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
 * 2026-12-15 从 piGui 的 pi.c 迁入：子进程启动/管道读写/存活/终止。
 * ================================================================
 */

#ifndef TK_PROCESS_H
#define TK_PROCESS_H

#include "tkc/types_def.h"
#include "tkc/str.h"

BEGIN_C_DECLS

struct _tk_process_t;
typedef struct _tk_process_t tk_process_t;

/**
 * @method tk_process_create
 * 创建子进程对象（还没启动）。
 * @return {tk_process_t*} 返回子进程对象。
 */
tk_process_t* tk_process_create(void);

/**
 * @method tk_process_start
 * 启动子进程。
 * @param {tk_process_t*} process 子进程对象。
 * @param {const char*} cwd 子进程工作目录（可为 NULL）。
 * @param {char* const*} argv NULL 结尾的参数数组（argv[0] 为可执行文件）。
 * @param {char* const*} env NULL 结尾的 "K=V" 环境变量表；NULL 表示继承父进程环境。
 * @param {const char*} stderr_log 子进程 stderr 输出到的文件（为 NULL 则丢弃）。
 * @param {char**} err_msg 失败时返回错误描述（调用方 TKMEM_FREE），可为 NULL。
 * @return {ret_t} 返回 RET_OK 表示成功，否则表示失败。
 */
ret_t tk_process_start(tk_process_t* process, const char* cwd, char* const* argv,
                       char* const* env, const char* stderr_log, char** err_msg);

/**
 * @method tk_process_start_shell
 * 通过系统 shell 启动命令（Windows: cmd.exe /s /c；POSIX: /bin/sh -c）。
 * stdout 走管道，stderr 进 stderr_log（或丢弃）；需要合并时在 cmdline 里写 2>&1。
 * @param {tk_process_t*} process 进程对象。
 * @param {const char*} cwd 工作目录（可为 NULL）。
 * @param {const char*} cmdline 命令（整条 shell 命令行）。
 * @param {char* const*} env 环境（可为 NULL）。
 * @param {const char*} stderr_log stderr 日志文件（可为 NULL）。
 * @param {char**} err_msg 返回错误原因（可为 NULL；调用者 TKMEM_FREE）。
 * @return {ret_t} 成功返回 RET_OK。
 */
ret_t tk_process_start_shell(tk_process_t* process, const char* cwd, const char* cmdline,
                             char* const* env, const char* stderr_log, char** err_msg);

/**
 * @method tk_process_read
 * 读子进程 stdout（阻塞）。>0 为读到的字节数，0 为 EOF，<0 为错误。
 * @param {tk_process_t*} process 子进程对象。
 * @param {void*} buf 缓冲区。
 * @param {int32_t} size 最大字节数。
 * @return {int32_t} 返回读到的字节数。
 */
int32_t tk_process_read(tk_process_t* process, void* buf, int32_t size);

/**
 * @method tk_process_write
 * 写子进程 stdin（全部写完才返回 TRUE）。
 * @param {tk_process_t*} process 子进程对象。
 * @param {const void*} buf 缓冲区。
 * @param {int32_t} size 字节数。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t tk_process_write(tk_process_t* process, const void* buf, int32_t size);

/**
 * @method tk_process_close_stdin
 * 关闭子进程 stdin（告诉子进程输入结束）。
 * @param {tk_process_t*} process 子进程对象。
 */
void tk_process_close_stdin(tk_process_t* process);

/**
 * @method tk_process_is_alive
 * 子进程是否还在运行（非阻塞）。
 * @param {tk_process_t*} process 子进程对象。
 * @return {bool_t} 还在运行返回 TRUE。
 */
bool_t tk_process_is_alive(tk_process_t* process);

/**
 * @method tk_process_get_exit_code
 * 取子进程退出码（已退出才有意义）。
 * @param {tk_process_t*} process 子进程对象。
 * @param {int32_t*} exit_code 返回退出码。
 * @return {bool_t} 已退出返回 TRUE。
 */
bool_t tk_process_get_exit_code(tk_process_t* process, int32_t* exit_code);

/**
 * @method tk_process_wait_exit
 * 等待子进程退出（最多 timeout_ms 毫秒）。
 * @param {tk_process_t*} process 子进程对象。
 * @param {int32_t} timeout_ms 超时毫秒。
 * @return {bool_t} 在超时内退出返回 TRUE。
 */
bool_t tk_process_wait_exit(tk_process_t* process, int32_t timeout_ms);

/**
 * @method tk_process_terminate
 * 结束子进程及其进程树。
 * @param {tk_process_t*} process 子进程对象。
 */
void tk_process_terminate(tk_process_t* process);

/**
 * @method tk_process_destroy
 * 销毁子进程对象（会关闭管道，回收进程）。
 * @param {tk_process_t*} process 子进程对象。
 */
void tk_process_destroy(tk_process_t* process);

/**
 * @method tk_process_detach
 * 让子进程脱离父进程继续运行，只释放父进程这边的句柄/管道（不结束子进程）。
 * Windows 会先解除 Job 的 KILL_ON_JOB_CLOSE，避免父进程退出时把子进程一起带走。
 * @param {tk_process_t*} process 子进程对象。
 */
void tk_process_detach(tk_process_t* process);

/**
 * @method tk_process_run
 * 运行一个子进程并等待结束（可选写入 stdin、收集 stdout）。
 * @param {const char*} cwd 工作目录（可为 NULL）。
 * @param {char* const*} argv 参数数组（argv[0] 为可执行文件）。
 * @param {const void*} input 写给 stdin 的数据（可为 NULL）。
 * @param {uint32_t} in_size input 字节数。
 * @param {str_t*} output 收集 stdout（可为 NULL）。
 * @param {int32_t} timeout_ms 超时毫秒（<0 表示一直等）。
 * @param {int32_t*} exit_code 返回退出码（可为 NULL）。
 * @return {ret_t} 成功启动并结束返回 RET_OK，启动失败返回 RET_FAIL。
 */
ret_t tk_process_run(const char* cwd, char* const* argv, const void* input, uint32_t in_size,
                     str_t* output, int32_t timeout_ms, int32_t* exit_code);

END_C_DECLS

#endif /*TK_PROCESS_H*/
