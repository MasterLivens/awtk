/**
 * File:   platform.h
 * Author: AWTK Develop Team
 * Brief:  platform struct and utils functions.
 *
 * Copyright (c) 2018 - 2026 Guangzhou ZHIYUAN Electronics Co.,Ltd.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * License file for more details.
 *
 */

/**
 * History:
 * ================================================================
 * 2018-01-13 Li XianJing <xianjimli@hotmail.com> created
 *
 */

#ifndef TK_PLATFORM_H
#define TK_PLATFORM_H

#include "tkc/types_def.h"

BEGIN_C_DECLS

/**
 * @class platform_t
 * @annotation ["fake"]
 * 平台接口，包括：获取时间、休眠等函数。
 */

/**
 * @method get_time_ms64
 * 获取当前时间(毫秒)。
 *
 * @return {uint64_t} 成功返回当前时间。
 */
uint64_t get_time_ms64(void);

/**
 * @method get_time_us64
 * 获取当前时间(微秒)。
 *
 * @return {uint64_t} 成功返回当前时间。
 */
uint64_t get_time_us64(void);

/**
 * @method sleep_ms
 *
 * 睡眠指定时间。
 *
 * @param {uint32_t} ms 睡眠时间(毫秒)。
 *
 * @return {void} 无。
 */
void sleep_ms(uint32_t ms);

/**
 * @method sleep_us
 *
 * 睡眠指定时间。
 *
 * @param {uint32_t} us 睡眠时间(微秒)。
 *
 * @return {void} 无。
 */
#ifndef HAS_SLEEP_US64
void sleep_us(uint32_t us);
#else
void sleep_us(uint64_t us);
#endif /*HAS_SLEEP_US64*/

/**
 * @method platform_prepare
 *
 * 平台准备函数。
 *
 * @return {ret_t} 返回RET_OK表示成功，否则表示失败。
 */
ret_t platform_prepare(void);

/**
 * @method platform_get_env
 * 读取环境变量（UTF-8）。
 * @param {const char*} name 变量名。
 * @return {char*} 返回 TKMEM_ALLOC 的字符串（TKMEM_FREE 释放），不存在返回 NULL。
 */
char* platform_get_env(const char* name);

/**
 * @method platform_env_exist
 * 判断环境变量是否存在。
 * @param {const char*} name 变量名。
 * @return {bool_t} 存在返回 TRUE。
 */
bool_t platform_env_exist(const char* name);

/**
 * @method platform_env_get_bool
 * 读取布尔环境变量（1/true/on/yes 为真）。
 * @param {const char*} name 变量名。
 * @return {bool_t} 为真返回 TRUE。
 */
bool_t platform_env_get_bool(const char* name);

/**
 * @method platform_get_home_dir
 * 用户主目录（USERPROFILE/HOME）。
 * @return {char*} 返回 TKMEM_ALLOC 的字符串，调用方释放。
 */
char* platform_get_home_dir(void);

/**
 * @method platform_get_appdata_dir
 * 应用数据根目录（LOCALAPPDATA/XDG_DATA_HOME/HOME）。
 * @return {char*} 返回 TKMEM_ALLOC 的字符串，调用方释放。
 */
char* platform_get_appdata_dir(void);

/**
 * @method platform_get_temp_dir
 * 临时目录（TEMP/TMP/TMPDIR/bin）。
 * @return {char*} 返回 TKMEM_ALLOC 的字符串，调用方释放。
 */
char* platform_get_temp_dir(void);

/**
 * @method platform_find_in_path
 * 在 PATH / 常见安装目录中查找可执行程序（Windows 会按 PATHEXT 补全 .exe/.cmd/.bat，
 * 非 Windows 还会问一次登录 shell 的 which 并扫描 nvm/volta 等目录）。
 * @param {const char*} name 程序名或带路径的名字。
 * @return {char*} 返回 TKMEM_ALLOC 的完整路径，找不到返回 NULL。
 */
char* platform_find_in_path(const char* name);

/**
 * @method platform_pick_folder
 * 弹出系统“选择文件夹”对话框。
 * @param {const char*} init_dir 初始目录，可为 NULL。
 * @return {char*} 返回 TKMEM_ALLOC 的路径，取消/失败返回 NULL。
 */
char* platform_pick_folder(const char* init_dir);

/**
 * @method platform_pick_files
 * 弹出系统“选择文件”对话框（可多选）。
 * @param {const char*} init_dir 初始目录，可为 NULL。
 * @param {int32_t*} out_count 返回路径数量。
 * @return {char**} 返回 TKMEM 数组（每项 TKMEM 字符串，整体用 TKMEM_FREE 释放），失败返回 NULL。
 */
char** platform_pick_files(const char* init_dir, int32_t* out_count);

/**
 * @method platform_set_dpi_aware
 * 声明进程 DPI 感知（必须在创建窗口之前调）。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_set_dpi_aware(void);

/**
 * @method platform_hide_console
 * 隐藏本进程的控制台窗口（Windows）。
 */
void platform_hide_console(void);

/**
 * @method platform_get_window_dpi
 * 当前窗口所在显示器的 DPI（缺省 96）。
 * @return {float_t} 返回 DPI。
 */
float_t platform_get_window_dpi(void);

/**
 * @method platform_get_window_dpi_scale
 * 当前窗口所在显示器的缩放比例（DPI / 96）。
 * @return {float_t} 返回缩放比例。
 */
float_t platform_get_window_dpi_scale(void);

/**
 * @method platform_get_dpi_scale
 * 布局用的缩放比例（= 屏幕 DPI / 96，最小 1.0）。
 * @return {float_t} 返回缩放比例。
 */
float_t platform_get_dpi_scale(void);

/**
 * @method platform_get_text_scale
 * 系统“文本大小”倍数（辅助功能里的文字放大，缺省 1.0）。
 * @return {float_t} 返回倍数。
 */
float_t platform_get_text_scale(void);

/**
 * @method platform_get_gl_info
 * 探测本机 OpenGL 信息（不依赖 SDL/AWTK，可在 tk_init 之前调用）。
 * @param {int32_t*} major 返回主版本，可为 NULL。
 * @param {int32_t*} minor 返回次版本，可为 NULL。
 * @param {char*} renderer 返回渲染器描述，可为 NULL。
 * @param {int32_t} cap renderer 缓冲区大小。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_get_gl_info(int32_t* major, int32_t* minor, char* renderer, int32_t cap);

/**
 * @method platform_get_module_file
 * 已加载模块（dll/so/dylib）的文件路径。
 * @param {const char*} name 模块名（如 awtk.dll / libawtk.so）。
 * @param {char*} out 返回路径。
 * @param {int32_t} cap out 缓冲区大小。
 * @return {bool_t} 找到返回 TRUE。
 */
bool_t platform_get_module_file(const char* name, char* out, int32_t cap);

/**
 * @method platform_message_box
 * 弹系统消息框（非 Windows 输出到 stderr）。
 * @param {const char*} title 标题。
 * @param {const char*} text 正文。
 */
void platform_message_box(const char* title, const char* text);

/**
 * @method platform_open_url
 * 用系统默认浏览器打开 http/https 网址。
 * @param {const char*} url 网址。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_open_url(const char* url);

/**
 * @method platform_maximize_window
 * 把本进程的主窗口最大化。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_maximize_window(void);

/**
 * @method platform_is_terminated
 * 进程是否收到过终止信号（SIGTERM/SIGINT）。
 * @return {bool_t} 收到过返回 TRUE。
 */
bool_t platform_is_terminated(void);

/**
 * @method platform_install_term_handler
 * 安装终止信号处理器（只记标志，由主循环决定何时退出）。
 */
void platform_install_term_handler(void);

/**
 * @method platform_get_utf8_argv
 * 取 UTF-8 的命令行参数（Windows 需要从 UTF-16 命令行重新转换）。
 * @param {int*} argc 返回参数个数。
 * @param {char**} argv 原始 argv。
 * @return {char**} 返回 UTF-8 argv（非 Windows 直接返回 argv）。
 */
char** platform_get_utf8_argv(int* argc, char** argv);

/**
 * @method platform_get_system_info
 * 系统信息摘要（版本/CPU 等，写启动日志用）。
 * @return {char*} 返回 TKMEM_ALLOC 的字符串，调用方释放。
 */
char* platform_get_system_info(void);

/**
 * @method platform_get_epoch_ms
 * 当前墙钟时间（自 1970-01-01 的毫秒）。
 * @return {uint64_t} 返回毫秒时间戳。
 */
uint64_t platform_get_epoch_ms(void);

/**
 * @method platform_get_time_parts
 * 把 Unix 秒时间拆成年月日时分秒。
 * @param {int64_t} epoch_sec Unix 秒时间。
 * @param {bool_t} local 非零取本地时间，零取 UTC。
 * @param {int32_t*} year 年（可 NULL）。
 * @param {int32_t*} month 月 1-12（可 NULL）。
 * @param {int32_t*} day 日（可 NULL）。
 * @param {int32_t*} hour 时（可 NULL）。
 * @param {int32_t*} minute 分（可 NULL）。
 * @param {int32_t*} second 秒（可 NULL）。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_get_time_parts(int64_t epoch_sec, bool_t local, int32_t* year, int32_t* month,
                               int32_t* day, int32_t* hour, int32_t* minute, int32_t* second);

/**
 * @method platform_get_lib_file_name
 * 平台动态库文件名：platform_get_lib_file_name("awtk") -> awtk.dll / libawtk.so / libawtk.dylib。
 * @param {const char*} base 库名（不带前缀/后缀）。
 * @return {char*} 返回文件名（调用者 TKMEM_FREE）。
 */
char* platform_get_lib_file_name(const char* base);

/**
 * @method platform_create_child_env
 * 复制当前环境变量，去掉 PI_* 变量；path_prefix 非空时加到 PATH 前面。
 * @param {const char*} path_prefix 加到 PATH 前面的目录（可为 NULL）。
 * @return {char**} 返回 NULL 结尾的 "K=V" 数组（platform_free_env 释放）。
 */
char** platform_create_child_env(const char* path_prefix);

/**
 * @method platform_free_env
 * 释放 platform_create_child_env 返回的环境数组。
 * @param {char**} env 环境数组。
 */
void platform_free_env(char** env);

/**
 * @method platform_get_program_files_dir
 * 系统程序安装目录（Windows 的 Program Files；其它平台返回 NULL）。
 * @return {char*} 返回路径（调用者 TKMEM_FREE）。
 */
char* platform_get_program_files_dir(void);

/**
 * @method platform_get_fixed_drives
 * 系统固定本地磁盘盘符列表（Windows 的 C/D/...；其它平台返回 0）。
 * @param {char*} letters 输出盘符（如 'C'）。
 * @param {int32_t} cap 缓冲区大小。
 * @return {int32_t} 返回盘符数量。
 */
int32_t platform_get_fixed_drives(char* letters, int32_t cap);

/**
 * @method platform_get_free_space
 * 指定路径所在磁盘的剩余空间（字节）。
 * @param {const char*} path 路径。
 * @return {uint64_t} 返回剩余字节数，失败返回 0。
 */
uint64_t platform_get_free_space(const char* path);

/**
 * @method platform_open_terminal
 * 打开一个终端窗口运行指定命令（用于 pi 的交互式配置）。
 * @param {const char*} cwd 工作目录（可为 NULL）。
 * @param {char* const*} argv 要运行的命令参数数组。
 * @param {char* const*} env 子进程环境（可为 NULL）。
 * @return {bool_t} 成功返回 TRUE。
 */
bool_t platform_open_terminal(const char* cwd, char* const* argv, char* const* env);

/**
 * @enum platform_install_result_t
 * @annotation ["enum"]
 * 自动安装结果。
 */
typedef enum _platform_install_result_t {
  PLATFORM_INSTALL_OK = 0,
  PLATFORM_INSTALL_NO_WINGET,
  PLATFORM_INSTALL_NO_BREW,
  PLATFORM_INSTALL_UNSUPPORTED
} platform_install_result_t;

/**
 * @method platform_nodejs_install_plan
 * 生成安装 Node.js LTS 的安装计划（Windows 用 winget，macOS 用 Homebrew）。
 * 找不到包管理器时会打开 https://nodejs.org/ 并返回相应的错误码。
 * @param {char*} out_dir 目标目录缓冲区（可为 NULL）。
 * @param {int32_t} cap out_dir 缓冲区大小。
 * @param {bool_t*} out_drive_low 系统盘空间不足、自动换盘时返回 TRUE（可为 NULL）。
 * @param {double*} out_free_gb 系统盘剩余空间 GB（可为 NULL）。
 * @param {char**} out_tool 包管理器名称（如 winget/brew），调用方 TKMEM_FREE（可为 NULL 指针）。
 * @param {char**} out_meta 命令参数摘要（供界面显示），调用方 TKMEM_FREE（可为 NULL 指针）。
 * @param {char**} out_command 返回 shell 命令（调用方 TKMEM_FREE）；不可用时返回 NULL。
 * @return {platform_install_result_t} 返回安装计划查询结果。
 */
platform_install_result_t platform_nodejs_install_plan(char* out_dir, int32_t cap,
                                                       bool_t* out_drive_low, double* out_free_gb,
                                                       char** out_tool, char** out_meta,
                                                       char** out_command);

/**
 * @method platform_build_pi_install_command
 * 生成 pi 官方安装脚本的命令（Windows 用 PowerShell，其它平台用 curl）。
 * @return {char*} 返回 shell 命令（调用方 TKMEM_FREE）。
 */
char* platform_build_pi_install_command(void);

/**
 * @method platform_get_font_dirs
 * 系统字体目录列表（调用者负责释放每个字符串和数组，用 TKMEM_FREE）。
 * @param {int32_t*} count 返回目录数量。
 * @return {char**} 返回 UTF-8 目录路径数组。
 */
char** platform_get_font_dirs(int32_t* count);

/**
 * @method platform_wchar_next_cp
 * 从平台原生 wchar_t 字符串中解出一个码点（Windows 为 UTF-16，其余为 UTF-32）。
 * @param {const wchar_t*} str 字符串。
 * @param {uint32_t} len 字符数。
 * @param {uint32_t} i 当前位置。
 * @param {uint32_t*} used 返回消耗的 wchar_t 个数。
 * @return {uint32_t} 返回码点。
 */
uint32_t platform_wchar_next_cp(const wchar_t* str, uint32_t len, uint32_t i, uint32_t* used);

/**
 * @method platform_get_system_lang
 * 系统界面语言的主语言码（zh/ja/ko/de/fr/es/ru/vi/en）。
 * @return {const char*} 返回静态字符串，不要释放。
 */
const char* platform_get_system_lang(void);

/**
 * @method platform_mem_probe
 * 内存快照日志（环境变量 PIGUI_MEM=1 时才输出）。
 * @param {const char*} tag 标签。
 */
void platform_mem_probe(const char* tag);

END_C_DECLS

#endif /*TK_PLATFORM_H*/
