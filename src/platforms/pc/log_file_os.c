/**
 * File:   log_file_os.c
 * Author: AWTK Develop Team
 * Brief:  write log to file and record crash info (platform implementation)
 */

#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "tkc/log_file.h"
#include "tkc/platform.h"
#include "tkc/mutex.h"
#include "tkc/mem.h"
#include "tkc/fs.h"
#include "tkc/path.h"
#include "tkc/utf8.h"
#include "tkc/utils.h"
#include "tkc/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <signal.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#define LOGF_INVALID INVALID_HANDLE_VALUE
static wchar_t* log_u8_to_w(const char* s) { return s == NULL ? NULL : tk_wstr_dup_utf8(s); }
static char* log_w_to_u8(const wchar_t* w) {
  size_t n;
  char* out;
  if (w == NULL) return NULL;
  n = wcslen(w) * 4 + 4;
  out = (char*)TKMEM_ALLOC(n);
  if (out == NULL) return NULL;
  tk_utf8_from_utf16(w, out, (uint32_t)n);
  return out;
}
#else
#include <errno.h>
#include <unistd.h>
#include <dlfcn.h>
#define LOGF_INVALID NULL
#if defined(LINUX) || defined(__linux__)
#include <link.h>
#include <ucontext.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(__GLIBC__)
#include <execinfo.h>
#define AWTK_LOG_FILE_HAVE_BACKTRACE 1
#endif
#endif

static char* log_strdup_printf(const char* fmt, ...) {
  va_list ap, ap2;
  int n;
  char* out;
  va_start(ap, fmt);
  va_copy(ap2, ap);
  n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (n < 0) {
    va_end(ap2);
    return NULL;
  }
  out = (char*)TKMEM_ALLOC((size_t)n + 1);
  if (out != NULL) vsnprintf(out, (size_t)n + 1, fmt, ap2);
  va_end(ap2);
  return out;
}

static char* log_path_join(const char* a, const char* b) {
  size_t n;
  if (a == NULL) return tk_strdup(b);
  if (b == NULL) return tk_strdup(a);
  n = strlen(a);
  if (n > 0 && (a[n - 1] == '/' || a[n - 1] == '\\')) return log_strdup_printf("%s%s", a, b);
  return log_strdup_printf("%s/%s", a, b);
}

static void log_file_eprintf(const char* fmt, ...) {
  char msg[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  log_file_printf("STEP", "%s", msg);
}

static const char* s_log_app_name = "awtk";
static char s_log_lower_name[64] = "awtk";

#define LOG_PATH_MAX (MAX_PATH * 3)
#define LOG_LINE_MAX 4096

static char s_log_path[LOG_PATH_MAX];
#ifdef _WIN32
static HANDLE s_logf = INVALID_HANDLE_VALUE;
#else /*_WIN32*/
static FILE* s_logf = NULL;
#endif /*_WIN32*/
static bool_t s_log_started = FALSE;
static tk_mutex_t* s_log_mutex = NULL;

static bool_t log_lock(void) {
  if (s_log_mutex == NULL) return FALSE;
  return tk_mutex_try_lock(s_log_mutex) == RET_OK ? TRUE : FALSE;
}

static void log_unlock(bool_t locked) {
  if (locked && s_log_mutex != NULL) tk_mutex_unlock(s_log_mutex);
}

static void log_write_raw(const char* s, int32_t n) {
#ifdef _WIN32
  DWORD wr = 0;
  if (s_logf == LOGF_INVALID || s == NULL || n <= 0) return;
  /* 同步句柄不能传 NULL 的 lpNumberOfBytesWritten（Win32 约定） */
  WriteFile(s_logf, s, (DWORD)n, &wr, NULL);
  FlushFileBuffers(s_logf);
#else
  if (s_logf == LOGF_INVALID || s == NULL || n <= 0) return;
  fwrite(s, 1, (size_t)n, s_logf);
  fflush(s_logf);
#endif
}

static void log_stamp(char* out, int32_t cap) {
  /* 不能用 AWTK 的 time_now_ms()：日志在 tk_init 之前就开，那时它的计时模块还没装好，
     调用会打空指针（实测就是双击闪退的那个原因）。所以时间戳自己拿。 */
#ifdef _WIN32
  SYSTEMTIME st;
  GetLocalTime(&st);
  snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d.%03d", (int)st.wYear, (int)st.wMonth,
           (int)st.wDay, (int)st.wHour, (int)st.wMinute, (int)st.wSecond, (int)st.wMilliseconds);
#else
  time_t t = time(NULL);
  struct tm tmv;
  tmv = *localtime(&t);
  snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d.000", tmv.tm_year + 1900, tmv.tm_mon + 1,
           tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
#endif
}

static const char* log_level_name(tk_log_level_t level) {
  switch (level) {
    case LOG_LEVEL_DEBUG:
      return "DEBUG";
    case LOG_LEVEL_INFO:
      return "INFO";
    case LOG_LEVEL_WARN:
      return "WARN";
    case LOG_LEVEL_ERROR:
      return "ERROR";
    default:
      return "OTHER";
  }
}

/* AWTK 的宏里是 log_notify(...) 然后 printf(...)，所以钩子只负责写文件，屏幕上照旧。 */
static ret_t log_hook(void* ctx, tk_log_level_t level, const char* format, va_list ap) {
  char stamp[40];
  char msg[LOG_LINE_MAX];
  char line[LOG_LINE_MAX + 64];
  va_list ap2;
  int32_t n, m, total;
  (void)ctx;
  va_copy(ap2, ap);
  n = vsnprintf(msg, sizeof(msg), format, ap2);
  va_end(ap2);
  if (n < 0) return RET_OK;
  n = (int32_t)strlen(msg);
  while (n > 0 && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = '\0';
  log_stamp(stamp, sizeof(stamp));
  m = (int32_t)snprintf(line, sizeof(line), "%s [%-5s] %s\r\n", stamp, log_level_name(level), msg);
  if (m < 0 || m >= (int32_t)sizeof(line)) m = (int32_t)strlen(line);
  total = m;
  {
    bool_t lk = log_lock();
    log_write_raw(line, total);
    log_unlock(lk);
  }
  return RET_OK;
}

const char* log_file_path(void) {
  return s_log_path[0] == '\0' ? "(没写成文件)" : s_log_path;
}

static bool_t log_try_open(const char* path) {
#ifdef _WIN32
  wchar_t* w;
  HANDLE h;
  if (path == NULL || path[0] == '\0') return FALSE;
  w = log_u8_to_w(path);
  if (w == NULL) return FALSE;
  /* FILE_APPEND_DATA：写永远落在文件尾（系统保证）。GPU 版转交给软件渲染版时两个进程会
     同时写同一个日志文件，用 GENERIC_WRITE 各自的文件指针会互相盖掉对方的行。 */
  h = CreateFileW(w, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                  FILE_ATTRIBUTE_NORMAL, NULL);
  TKMEM_FREE(w);
  if (h == INVALID_HANDLE_VALUE) {
    fprintf(stderr, "piGui: 日志写不了 %s（错误 %lu）\n", path, (unsigned long)GetLastError());
    return FALSE;
  }
  SetFilePointer(h, 0, NULL, FILE_END);
  s_logf = h;
  snprintf(s_log_path, sizeof(s_log_path), "%s", path);
  return TRUE;
#else
  FILE* f;
  if (path == NULL || path[0] == '\0') return FALSE;
  /* "ab"：追加写（跟 Windows 那边用 FILE_APPEND_DATA 同一个意思）。
     打开后不用 Seek：追加模式由系统保证写到尾部。 */
  f = fopen(path, "ab");
  if (f == NULL) {
    fprintf(stderr, "piGui: 日志写不了 %s（%s）\n", path, strerror(errno));
    return FALSE;
  }
  s_logf = f;
  snprintf(s_log_path, sizeof(s_log_path), "%s", path);
  return TRUE;
#endif
}

/* 本 exe 的完整路径（UTF-8）。Windows 必须走 GetModuleFileNameW（中文目录里 A 接口会乱码）。 */
static bool_t log_exe_path(char* exe, int32_t cap) {
  if (exe == NULL || cap <= 0) return FALSE;
  exe[0] = '\0';
#ifdef _WIN32
  {
    wchar_t wexe[MAX_PATH * 2];
    DWORD wn = GetModuleFileNameW(NULL, wexe, (DWORD)(cap - 1));
    if (wn > 0 && wn < (DWORD)(cap - 1)) {
      char* u8 = log_w_to_u8(wexe);
      if (u8 != NULL) {
        tk_strncpy(exe, u8, (size_t)cap - 1);
        TKMEM_FREE(u8);
      }
    }
  }
#else
  /* Linux：AWTK 的 path_exe 走 /proc/self/exe（软链接已解析）。 */
  if (path_exe(exe) != RET_OK) return FALSE;
#endif
  return exe[0] != '\0' ? TRUE : FALSE;
}

/* 日志目录的最后一档退路：Windows 是 %TEMP%\piGui，其仙平台是 $TMPDIR（没有就 /tmp）。 */
static char* log_tmp_base(void) {
#ifdef _WIN32
  char* tmp = platform_get_env("TEMP"); /* ANSI getenv 对非 ASCII 路径会坏 */
  if (tmp == NULL || tmp[0] == '\0') {
    if (tmp != NULL) TKMEM_FREE(tmp);
    tmp = platform_get_env("TMP");
  }
  return tmp;
#else
  char* tmp = platform_get_env("TMPDIR");
  if (tmp == NULL || tmp[0] == '\0') {
    if (tmp != NULL) TKMEM_FREE(tmp);
    tmp = tk_strdup("/tmp");
  }
  return tmp;
#endif
}

static void log_puts_raw(const char* s) {
  bool_t lk = log_lock();
  log_write_raw(s, (int32_t)strlen(s));
  log_unlock(lk);
}

static char* log_env_name(const char* suffix) {
  size_t n = strlen(s_log_app_name);
  size_t m = strlen(suffix);
  char* out = (char*)TKMEM_ALLOC(n + m + 1);
  size_t i;
  if (out == NULL) return NULL;
  for (i = 0; i < n; i++) {
    char c = s_log_app_name[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    out[i] = c;
  }
  memcpy(out + n, suffix, m + 1);
  return out;
}

ret_t log_file_open(const char* app_name, const char* version, const char* argv0) {
  char exe[MAX_PATH * 2];
  size_t n;
  char* env;
  char logfile[128];
  bool_t opened = FALSE;
  (void)argv0;
  if (s_log_started) return RET_OK;
  s_log_started = TRUE;
  if (app_name != NULL && app_name[0] != '\0') {
    size_t i;
    s_log_app_name = tk_strdup(app_name);
    for (i = 0; i < sizeof(s_log_lower_name) - 1 && app_name[i] != '\0'; i++) {
      char c = app_name[i];
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
      s_log_lower_name[i] = c;
    }
    s_log_lower_name[i] = '\0';
  }
  if (s_log_mutex == NULL) s_log_mutex = tk_mutex_create();
  tk_snprintf(logfile, sizeof(logfile), "%s.log", s_log_lower_name);
  {
    char* key = log_env_name("_NOLOG");
    bool_t nolog = key != NULL && platform_env_get_bool(key);
    TKMEM_FREE(key);
    if (nolog) return RET_OK;
  }
  {
    char* key = log_env_name("_LOG");
    env = key == NULL ? NULL : platform_get_env(key);
    TKMEM_FREE(key);
    if (env != NULL && env[0] != '\0') opened = log_try_open(env);
    TKMEM_FREE(env);
    if (opened) goto ok;
  }
  log_exe_path(exe, (int32_t)sizeof(exe));
  n = strlen(exe);
  if (n > 0 && n < sizeof(exe) - 1) {
    char* slash = strrchr(exe, '\\');
    if (slash == NULL) slash = strrchr(exe, '/');
    if (slash != NULL) {
      char* dir;
      *slash = '\0';
      dir = log_path_join(exe, logfile);
      if (log_try_open(dir)) {
        TKMEM_FREE(dir);
        goto ok;
      }
      TKMEM_FREE(dir);
    }
  }
  {
    char* base = platform_get_appdata_dir();
    if (base != NULL) {
      char* dir = log_path_join(base, s_log_app_name);
      char* p = dir == NULL ? NULL : log_path_join(dir, logfile);
      fs_create_dir_r(os_fs(), dir);
      if (p != NULL && log_try_open(p)) {
        TKMEM_FREE(p);
        TKMEM_FREE(dir);
        TKMEM_FREE(base);
        goto ok;
      }
      TKMEM_FREE(p);
      TKMEM_FREE(dir);
      TKMEM_FREE(base);
    }
  }
  {
    char* tmp = platform_get_temp_dir();
    if (tmp != NULL) {
      char* dir = log_path_join(tmp, s_log_app_name);
      char* p = dir == NULL ? NULL : log_path_join(dir, logfile);
      fs_create_dir_r(os_fs(), dir);
      if (p != NULL && log_try_open(p)) {
        TKMEM_FREE(p);
        TKMEM_FREE(dir);
        TKMEM_FREE(tmp);
        goto ok;
      }
      TKMEM_FREE(p);
      TKMEM_FREE(dir);
      TKMEM_FREE(tmp);
    }
  }
  fprintf(stderr, "%s: log file not writable, printing to stdout only\n", s_log_app_name);
  return RET_FAIL;

ok: {
  char stamp[40];
  char line[256];
  log_stamp(stamp, sizeof(stamp));
  snprintf(line, sizeof(line), "\n%s [STEP ] ===== %s %s =====\r\n", stamp, s_log_app_name,
           version == NULL ? "" : version);
  log_puts_raw(line);
  log_info("%s: log file %s\n", s_log_app_name, log_file_path());
}
  return RET_OK;
}


void log_file_printf(const char* tag, const char* fmt, ...) {
  char stamp[40];
  char msg[LOG_LINE_MAX];
  char line[LOG_LINE_MAX + 64];
  va_list ap;
  int32_t n, m;
  if (fmt == NULL) return;
  if (tag == NULL) tag = "STEP";
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  log_stamp(stamp, sizeof(stamp));
  n = (int32_t)strlen(msg);
  while (n > 0 && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = '\0';
  m = (int32_t)snprintf(line, sizeof(line), "%s [%-5s] %s\r\n", stamp, tag, msg);
  if (m < 0 || m >= (int32_t)sizeof(line)) m = (int32_t)strlen(line);
  {
    bool_t lk = log_lock();
    log_write_raw(line, m);
    log_unlock(lk);
  }
  printf("%s\n", msg);
  fflush(stdout);
}

void log_file_flush(void) {
#ifdef _WIN32
  if (s_logf == INVALID_HANDLE_VALUE) return;
  FlushFileBuffers(s_logf);
#else
  if (s_logf == NULL) return;
  fflush(s_logf);
#endif
}


/* ============================ 崩溃现场 ============================ */
/* ---------------- 崩溃现场 ---------------- */

typedef struct _log_mod_t {
  uintptr_t base;
  uintptr_t end;
  char name[64];
} log_mod_t;

#define LOG_MOD_MAX 512
static log_mod_t s_mods[LOG_MOD_MAX];
static int32_t s_nmods = 0;

#ifdef _WIN32
typedef BOOL(WINAPI* fn_enum_mods)(HANDLE, HMODULE*, DWORD, DWORD*);
typedef DWORD(WINAPI* fn_mod_name)(HANDLE, HMODULE, char*, DWORD);
typedef struct {
  LPVOID base_of_dll;
  DWORD size_of_image;
  LPVOID entry_point;
} log_moduleinfo;
typedef BOOL(WINAPI* fn_mod_info)(HANDLE, HMODULE, log_moduleinfo*, DWORD);

/* psapi 不编译期链接，但句柄在启动（app_log_install）时就预加载好：
 * 崩的瞬间再 LoadLibraryA 很容易死锁（加载器锁可能正被出事线程拿着）。 */
static HMODULE s_psapi = NULL;

static void log_mods_refresh(void) {
  HMODULE ps;
  fn_enum_mods p_enum;
  fn_mod_name p_name;
  fn_mod_info p_info;
  HMODULE mods[LOG_MOD_MAX];
  DWORD need = 0, cnt;
  int32_t i;
  s_nmods = 0;
  if (s_psapi == NULL && s_logf != LOGF_INVALID) s_psapi = LoadLibraryA("psapi.dll");
  ps = s_psapi;
  if (ps == NULL) return;
  p_enum = (fn_enum_mods)GetProcAddress(ps, "EnumProcessModules");
  p_name = (fn_mod_name)GetProcAddress(ps, "GetModuleFileNameExA");
  p_info = (fn_mod_info)GetProcAddress(ps, "GetModuleInformation");
  if (p_enum == NULL || p_name == NULL || p_info == NULL) return;
  if (!p_enum(GetCurrentProcess(), mods, sizeof(mods), &need)) return;
  cnt = need / sizeof(HMODULE);
  if (cnt > LOG_MOD_MAX) cnt = LOG_MOD_MAX;
  for (i = 0; i < (int32_t)cnt; i++) {
    log_moduleinfo mi;
    char path[MAX_PATH * 2];
    const char* base_name;
    if (!p_info(GetCurrentProcess(), mods[i], &mi, sizeof(mi))) continue;
    if (p_name(GetCurrentProcess(), mods[i], path, sizeof(path) - 1) == 0) continue;
    base_name = path;
    {
      char* s = strrchr(path, '\\');
      if (s != NULL) base_name = s + 1;
      s = strrchr((char*)base_name, '/');
      if (s != NULL) base_name = s + 1;
    }
    s_mods[s_nmods].base = (uintptr_t)mi.base_of_dll;
    s_mods[s_nmods].end = (uintptr_t)mi.base_of_dll + mi.size_of_image;
    snprintf(s_mods[s_nmods].name, sizeof(s_mods[s_nmods].name), "%s", base_name);
    s_nmods++;
  }
}
#else /*_WIN32*/
/* Linux：模块表直接读 /proc/self/maps（一行一个映射：起-止 权限 ... 路径）。
   不需要 psapi 那种东西，崩之前刷一次就行。 */
static uintptr_t maps_hex(const char* s, const char** end_out) {
  uintptr_t v = 0;
  const char* p = s;
  while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) {
    int d = (*p <= '9') ? (*p - '0') : ((*p & 0xF) + 9);
    v = (v << 4) | (uintptr_t)d;
    p++;
  }
  if (end_out != NULL) *end_out = p;
  return v;
}

static void log_mods_refresh(void) {
  FILE* f = NULL;
  char line[1024];
  s_nmods = 0;
  f = fopen("/proc/self/maps", "r");
  if (f == NULL) return;
  while (fgets(line, sizeof(line), f) != NULL && s_nmods < LOG_MOD_MAX) {
    const char* p = line;
    uintptr_t base = maps_hex(p, &p);
    uintptr_t end = 0;
    const char* path = NULL;
    const char* slash = NULL;
    int32_t j;
    bool_t dup = FALSE;
    if (base == 0 || *p != '-') continue;
    end = maps_hex(p + 1, &p);
    if (end <= base) continue;
    path = strchr(line, '/');
    if (path == NULL) continue; /* [heap]/[stack]/[vdso] 这些不算模块 */
    slash = strrchr(path, '/');
    /* 同一个库在 maps 里会有好几段（r-x/r--/rw-）：只留第一段，
       那个地址才是 addr2line 要的偏移基准。 */
    for (j = 0; j < s_nmods; j++) {
      if (strcmp(s_mods[j].name, slash == NULL ? path : slash + 1) == 0) {
        /* 同一个库后面那几段（r--/rw-）也算进范围；maps 一般是按地址排的，
           但顺序不稳就把区间两头都夹一下。 */
        if (end > s_mods[j].end) s_mods[j].end = end;
        if (base < s_mods[j].base) s_mods[j].base = base;
        dup = TRUE;
        break;
      }
    }
    if (dup) continue;
    s_mods[s_nmods].base = base;
    s_mods[s_nmods].end = end;
    snprintf(s_mods[s_nmods].name, sizeof(s_mods[s_nmods].name), "%s",
             slash == NULL ? path : slash + 1);
    s_nmods++;
  }
  fclose(f);
}
#endif /*_WIN32*/

/* 地址 -> "awtk.dll + 0x1a2b3"，回来 addr2line -f -e awtk.dll 0x1a2b3 */
static void log_mod_of(uintptr_t addr, char* out, int32_t cap) {
  int32_t i;
  out[0] = '\0';
  for (i = 0; i < s_nmods; i++) {
    if (addr >= s_mods[i].base && addr < s_mods[i].end) {
      snprintf(out, cap, "%s + 0x%llX", s_mods[i].name, (unsigned long long)(addr - s_mods[i].base));
      return;
    }
  }
  snprintf(out, cap, "未知模块（绝对地址 0x%llX）", (unsigned long long)addr);
}

#ifdef _WIN32
static const char* log_exc_name(DWORD code) {
  switch (code) {
    case 0xC0000005:
      return "访问违规（读到/写到不该碰的内存，最常见是野指针）";
    case 0xC00000FD:
      return "栈溢出（递归太深或局部变量太大）";
    case 0xC0000374:
      return "堆被写坏（之前某处越界写了内存）";
    case 0xC0000017:
      return "堆里参数不对";
    case 0x80000003:
      return "断点/断言";
    case 0xC0000094:
      return "除以 0";
    case 0xC0000095:
      return "整数溢出";
    case 0xC0000096:
      return "特权指令（普通程序碰了内核指令）";
    case 0xC000001D:
      return "这条机器不支持的指令（比如 CPU/显卡驱动太老）";
    case 0xC0000006:
      return "读文件页面失败（文件被删/杀软拦）";
    default:
      return "未知异常";
  }
}

static void log_stack_scan(uintptr_t sp, uintptr_t rip) {
  MEMORY_BASIC_INFORMATION mbi;
  uintptr_t shown = 0;
  uintptr_t last = 0;
  uintptr_t cur;
  char where[128];

  if (sp == 0) return;
  /* 不碰丌得读的内存：一region 一region 用 VirtualQuery 筛，崩在栈上时也不会再崩一次 */
  cur = sp & ~(uintptr_t)7;
  while (shown < 20 && cur != 0) {
    if (VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi)) == 0) break;
    if (mbi.State != MEM_COMMIT || mbi.Protect == PAGE_NOACCESS ||
        (mbi.Protect & PAGE_GUARD) != 0) {
      break;
    } else {
      uintptr_t p = (uintptr_t)mbi.BaseAddress;
      uintptr_t end = p + mbi.RegionSize;
      if (p < cur) p = cur;
      p = (p + 7) & ~(uintptr_t)7;
      if (end > p + 64 * 1024) end = p + 64 * 1024; /* 只看够用的那一段 */
      for (; p + sizeof(uintptr_t) <= end; p += sizeof(uintptr_t)) {
        uintptr_t v = *(const uintptr_t*)p;
        int32_t i;
        bool_t hit = FALSE;
        if (v == 0 || v == last || v == rip) continue;
        for (i = 0; i < s_nmods; i++) {
          if (v >= s_mods[i].base && v < s_mods[i].end) {
            hit = TRUE;
            break;
          }
        }
        if (!hit) continue;
        log_mod_of(v, where, sizeof(where));
        log_file_eprintf("!!! 栈里第 %d 个可能是返回地址：%s", (int)(shown + 1), where);
        last = v;
        shown++;
        if (shown >= 20) break;
      }
      cur = (uintptr_t)mbi.BaseAddress + mbi.RegionSize; /* 往上走（栈向低地址长，所以往回看） */
    }
  }
}

static LONG WINAPI log_exc_filter(EXCEPTION_POINTERS* ep) {
  EXCEPTION_RECORD* r;
  CONTEXT* c;
  char where[128];
  if (ep == NULL) return EXCEPTION_EXECUTE_HANDLER;
  r = ep->ExceptionRecord;
  c = ep->ContextRecord;
  log_file_eprintf("!!! 崩了：异常代码 0x%08X（%s）", (unsigned)r->ExceptionCode,
           log_exc_name(r->ExceptionCode));
  if (r->ExceptionCode == 0xC0000005 && r->NumberParameters >= 2) {
    log_file_eprintf("!!! 操作=%s 目标地址=0x%llX", r->ExceptionInformation[0] == 0 ? "读" :
             (r->ExceptionInformation[0] == 1 ? "写" : "执行"),
             (unsigned long long)r->ExceptionInformation[1]);
  }
  log_mods_refresh();
  if (c != NULL) {
    log_mod_of((uintptr_t)c->Rip, where, sizeof(where));
    log_file_eprintf("!!! 出事的指令位置：%s", where);
    log_file_eprintf("!!! 回去查：addr2line -f -e <那个 dll/exe> <偏移>");
    log_stack_scan((uintptr_t)c->Rsp, (uintptr_t)c->Rip);
  } else if (r != NULL) {
    log_mod_of((uintptr_t)r->ExceptionAddress, where, sizeof(where));
    log_file_eprintf("!!! 出事的指令位置：%s", where);
  }
  log_file_eprintf("!!! 把这整个日志文件发给开发者（日志：%s）", log_file_path());
  log_file_flush();
  return EXCEPTION_EXECUTE_HANDLER;
}

static void log_on_signal(int sig) {
  log_file_eprintf("!!! 收到信号 %d（断言/中止）", sig);
  log_file_flush();
}

void log_file_install(void) {
  if (s_logf == LOGF_INVALID) return;
  log_set_hook(log_hook, NULL);
  log_mods_refresh();
  SetUnhandledExceptionFilter(log_exc_filter);
  signal(SIGSEGV, log_on_signal);
  signal(SIGABRT, log_on_signal);
  signal(SIGFPE, log_on_signal);
  signal(SIGILL, log_on_signal);
  platform_install_term_handler();
}
#else /*_WIN32*/
static const char* sig_name(int sig) {
  switch (sig) {
    case SIGSEGV:
      return "段错（访问了不该碰的内存，最常见是野指针）";
    case SIGABRT:
      return "abort（断言失败 / 自己调的）";
    case SIGFPE:
      return "算术错（除以 0 之类）";
    case SIGILL:
      return "非法指令（CPU 不支持 / 跳到数据上执行）";
#ifdef SIGBUS
    case SIGBUS:
      return "总线错（对齐不对 / 文件映射坏了）";
#endif
    case SIGTERM:
      return "终止信号";
    default:
      return "未知信号";
  }
}

static void log_on_signal(int sig) {
  log_file_eprintf("!!! 收到信号 %d（%s）", sig, sig_name(sig));
  log_file_flush();
}

/* 带地址的崩溃现场：出事指令 + 模块偏移（同 Windows 那边一样用 addr2line 能回到源码行）。
 * 写完后把默认处置装回去再 raise 一次，退出码 / core 文件跟没接一样。 */
static void log_fault_handler(int sig, siginfo_t* info, void* ucontext) {
  char where[160];
  log_file_eprintf("!!! 崩了：%s（信号 %d）", sig_name(sig), sig);
  if (info != NULL && (sig == SIGSEGV || sig == SIGBUS || sig == SIGFPE)) {
    log_file_eprintf("!!! 出事地址=0x%llX", (unsigned long long)(uintptr_t)info->si_addr);
  }
  log_mods_refresh();
#if defined(__linux__) && defined(__x86_64__) && defined(REG_RIP)
  {
    ucontext_t* uc = (ucontext_t*)ucontext;
    if (uc != NULL) {
      uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
      /* 先问 dladdr：它按动态链接器的模块表查，比 maps 表准（新 dlopen 的库
         在 maps 里可能排在很后面，被 LOG_MOD_MAX 截掉）。 */
      Dl_info di;
      if (dladdr((void*)rip, &di) != 0 && di.dli_fname != NULL) {
        const char* base_name = strrchr(di.dli_fname, '/');
        base_name = (base_name == NULL) ? di.dli_fname : base_name + 1;
        snprintf(where, sizeof(where), "%s + 0x%llX", base_name,
                 (unsigned long long)(rip - (uintptr_t)di.dli_fbase));
      } else {
        log_mod_of(rip, where, (int32_t)sizeof(where));
      }
      log_file_eprintf("!!! 出事的指令位置：%s", where);
      log_file_eprintf("!!! 回去查：addr2line -f -e <那个 so/exe> <偏移>");
    }
  }
#endif
#ifdef AWTK_LOG_FILE_HAVE_BACKTRACE
  {
    void* frames[32];
    int n = backtrace(frames, (int)sizeof(frames) / sizeof(frames[0]));
    int i;
    for (i = 0; i < n; i++) {
      log_mod_of((uintptr_t)frames[i], where, (int32_t)sizeof(where));
      log_file_eprintf("!!! 栈 %d: %s", i + 1, where);
    }
  }
#endif
  log_file_eprintf("!!! 把这整个日志文件发给开发者（日志：%s）", log_file_path());
  log_file_flush();
  signal(sig, SIG_DFL);
  raise(sig);
}

void log_file_install(void) {
  struct sigaction sa;
  if (s_logf == LOGF_INVALID) return;
  log_set_hook(log_hook, NULL);
  log_mods_refresh();
  memset(&sa, 0, sizeof(sa));
  sa.sa_sigaction = log_fault_handler;
  sa.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, NULL);
  sigaction(SIGABRT, &sa, NULL);
  sigaction(SIGFPE, &sa, NULL);
  sigaction(SIGILL, &sa, NULL);
#ifdef SIGBUS
  sigaction(SIGBUS, &sa, NULL);
#endif
  platform_install_term_handler();
}
#endif /*_WIN32*/
