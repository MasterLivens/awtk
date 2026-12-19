/**
 * File:   platform_service.c
 * Author: AWTK Develop Team
 * Brief:  platform services for desktop (Windows / Linux / macOS)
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
 * 2026-12-15 从 piGui 的 util.c 迁入：环境变量、目录、查找可执行文件、选框、
 *            DPI/文本缩放、控制台/URL/消息框、OpenGL 探测、模块路径等。
 * ================================================================
 */

#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "tkc/platform.h"
#include "tkc/mem.h"
#include "tkc/str.h"
#include "tkc/fs.h"
#include "tkc/path.h"
#include "tkc/utf8.h"
#include "tkc/utils.h"
#include "tkc/log.h"
#include "tkc/darray.h"
#include "tkc/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <signal.h>
#include <wchar.h>
#else
#include <errno.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(LINUX) || defined(__linux__)
#include <link.h>
#if defined(__has_include)
#if __has_include(<X11/Xlib.h>)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#define AWTK_PLATFORM_HAVE_X11 1
#endif
#endif
#endif
#endif

static char* pstrdupf(const char* fmt, ...) {
  va_list ap;
  va_list ap2;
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
  if (out != NULL) {
    vsnprintf(out, (size_t)n + 1, fmt, ap2);
  }
  va_end(ap2);
  return out;
}

static bool_t path_exists_any(const char* path) {
  fs_stat_info_t st;
  if (path == NULL || *path == '\0') return FALSE;
  return fs_stat(os_fs(), path, &st) == RET_OK ? TRUE : FALSE;
}

static bool_t path_is_regular_file(const char* path) {
  fs_stat_info_t st;
  if (path == NULL || *path == '\0') return FALSE;
  return (fs_stat(os_fs(), path, &st) == RET_OK && st.is_reg_file) ? TRUE : FALSE;
}

#ifdef _WIN32
/* UTF-8 <-> UTF-16 小包装（走 AWTK tkc 的 utf8） */
static void* plat_u8_to_w(const char* s) {
  size_t len;
  wchar_t* out;
  if (s == NULL) return NULL;
  len = strlen(s);
  out = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (len + 1));
  if (out == NULL) return NULL;
  if (tk_utf8_to_utf16(s, out, (uint32_t)(len + 1)) == NULL) {
    TKMEM_FREE(out);
    return NULL;
  }
  return (void*)out;
}
static char* plat_w_to_u8(const void* wp) {
  if (wp == NULL) return NULL;
  return tk_utf8_dup_utf16((const wchar_t*)wp, -1);
}
static wchar_t* platform_build_env_block_w(char* const* env) {
  size_t total = 1;
  size_t pos = 0;
  int32_t i;
  wchar_t* out;
  if (env == NULL) return NULL;
  for (i = 0; env[i] != NULL; i++) total += strlen(env[i]) + 2;
  out = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (total + 1));
  if (out == NULL) return NULL;
  for (i = 0; env[i] != NULL; i++) {
    wchar_t* w = (wchar_t*)plat_u8_to_w(env[i]);
    size_t len;
    if (w == NULL) continue;
    len = wcslen(w);
    memcpy(out + pos, w, sizeof(wchar_t) * (len + 1));
    pos += len + 1;
    TKMEM_FREE(w);
  }
  out[pos] = L'\0';
  return out;
}
#endif

/* ---------------------------------------------------------------- 环境变量/目录 */

char* platform_get_env(const char* name) {
#ifdef _WIN32
  wchar_t buf[1024];
  DWORD n;
  wchar_t* wname;
  if (name == NULL) return NULL;
  wname = (wchar_t*)plat_u8_to_w(name);
  if (wname == NULL) return NULL;
  n = GetEnvironmentVariableW(wname, buf, ARRAY_SIZE(buf));
  TKMEM_FREE(wname);
  if (n == 0 || n >= ARRAY_SIZE(buf)) return NULL;
  {
    uint32_t cap = n * 4 + 4;
    char* out = (char*)TKMEM_ALLOC(cap);
    if (out == NULL) return NULL;
    tk_utf8_from_utf16(buf, out, cap);
    return out;
  }
#else
  const char* v = getenv(name);
  return v == NULL ? NULL : tk_strdup(v);
#endif
}

bool_t platform_env_exist(const char* name) {
  char* v = platform_get_env(name);
  if (v == NULL) return FALSE;
  TKMEM_FREE(v);
  return TRUE;
}

bool_t platform_env_get_bool(const char* name) {
  char* v = platform_get_env(name);
  bool_t ret = FALSE;
  if (v == NULL) return FALSE;
  if (tk_str_eq(v, "1") || tk_str_eq(v, "true") || tk_str_eq(v, "yes") || tk_str_eq(v, "on")) {
    ret = TRUE;
  }
  TKMEM_FREE(v);
  return ret;
}

char* platform_get_home_dir(void) {
#ifdef _WIN32
  char* p = platform_get_env("USERPROFILE");
  if (p != NULL) return p;
  return platform_get_env("HOME");
#else
  char* p = platform_get_env("HOME");
  if (p != NULL && p[0] != '\0') return p;
  TKMEM_FREE(p);
  return NULL;
#endif
}

char* platform_get_appdata_dir(void) {
#ifdef _WIN32
  return platform_get_env("LOCALAPPDATA");
#else
  char* p = platform_get_env("XDG_DATA_HOME");
  if (p != NULL && p[0] != '\0') return p;
  TKMEM_FREE(p);
  return platform_get_home_dir();
#endif
}

char* platform_get_temp_dir(void) {
#ifdef _WIN32
  char* tmp = platform_get_env("TEMP");
  if (tmp == NULL || tmp[0] == '\0') {
    TKMEM_FREE(tmp);
    tmp = platform_get_env("TMP");
  }
  return tmp;
#else
  char* tmp = platform_get_env("TMPDIR");
  if (tmp == NULL || tmp[0] == '\0') {
    TKMEM_FREE(tmp);
    tmp = tk_strdup("/tmp");
  }
  return tmp;
#endif
}

/* ---------------------------------------------------------------- 查找可执行文件 */

#ifdef _WIN32
static char* platform_find_in_path_ex(const char* name) {
  static const char* const exts[] = {".exe", ".cmd", ".bat", "", NULL};
  int32_t i;
  if (name == NULL || *name == '\0') return NULL;
  /* 名字自带路径：直接看文件在不在（带 .cmd/.exe 也认） */
  if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL || strchr(name, ':') != NULL) {
    for (i = 0; exts[i] != NULL; i++) {
      char* cand = pstrdupf("%s%s", name, exts[i]);
      if (cand != NULL && path_is_regular_file(cand)) return cand;
      TKMEM_FREE(cand);
    }
    return NULL;
  }
  for (i = 0; exts[i] != NULL; i++) {
    wchar_t wname[1024];
    wchar_t out[1024];
    DWORD n;
    char* nm = pstrdupf("%s%s", name, exts[i]);
    if (nm == NULL) continue;
    if (tk_utf8_to_utf16(nm, wname, ARRAY_SIZE(wname)) != NULL) {
      n = SearchPathW(NULL, wname, NULL, ARRAY_SIZE(out), out, NULL);
      if (n > 0 && n < ARRAY_SIZE(out)) {
        char* u8 = plat_w_to_u8(out);
        TKMEM_FREE(nm);
        if (u8 != NULL) return u8;
      }
    }
    TKMEM_FREE(nm);
  }
  /* npm 全局目录 / nodejs 默认安装目录兜底（新装完 PATH 还没刷新时）。
   * 注意 %LOCALAPPDATA% 也包含 "APPDATA" 子串，不能按子串判断，必须逐个拼路径。 */
  {
    char* appdata = platform_get_env("APPDATA");
    char* pf = platform_get_env("ProgramFiles");
    char* local = platform_get_env("LOCALAPPDATA");
    char* dirs[4] = {NULL, NULL, NULL, NULL};
    int32_t d = 0;
    char* found = NULL;
    if (appdata != NULL && appdata[0] != '\0') dirs[d++] = pstrdupf("%s\\npm", appdata);
    dirs[d++] = pstrdupf("%s\\nodejs", (pf != NULL && pf[0] != '\0') ? pf : "C:\\Program Files");
    if (local != NULL && local[0] != '\0') dirs[d++] = pstrdupf("%s\\Programs\\nodejs", local);
    TKMEM_FREE(appdata);
    TKMEM_FREE(pf);
    TKMEM_FREE(local);
    for (i = 0; i < d && found == NULL; i++) {
      int32_t k;
      if (dirs[i] == NULL) continue;
      for (k = 0; exts[k] != NULL; k++) {
        char* cand = pstrdupf("%s\\%s%s", dirs[i], name, exts[k]);
        if (cand != NULL && path_is_regular_file(cand)) {
          found = cand;
          break;
        }
        TKMEM_FREE(cand);
      }
    }
    for (i = 0; i < d; i++) TKMEM_FREE(dirs[i]);
    if (found != NULL) return found;
  }
  return NULL;
}
#else
static bool_t path_is_executable(const char* path) {
  return (path != NULL && access(path, X_OK) == 0) ? TRUE : FALSE;
}

static char* platform_find_via_login_shell(const char* name) {
  const char* p;
  const char* sh;
  char cmd[256];
  char line[1024];
  FILE* fp;
  if (name == NULL || name[0] == '\0') return NULL;
  for (p = name; *p != '\0'; p++) {
    char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
          c == '_' || c == '.')) {
      return NULL;
    }
  }
  sh = getenv("SHELL");
  if (sh == NULL || sh[0] == '\0' || access(sh, X_OK) != 0) sh = "/bin/sh";
  tk_snprintf(cmd, sizeof(cmd), "\"%s\" -lc \"which %s\" 2>/dev/null", sh, name);
  fp = popen(cmd, "r");
  if (fp == NULL) return NULL;
  line[0] = '\0';
  if (fgets(line, (int)sizeof(line), fp) != NULL) {
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
      line[--len] = '\0';
    }
  }
  pclose(fp);
  if (line[0] == '/' && access(line, X_OK) == 0) return tk_strdup(line);
  return NULL;
}

static char* platform_find_in_path_ex(const char* name) {
  const char* path;
  const char* p;
  char* home;
  if (name == NULL || name[0] == '\0') return NULL;
  if (strchr(name, '/') != NULL) {
    return access(name, X_OK) == 0 ? tk_strdup(name) : NULL;
  }
  path = getenv("PATH");
  if (path != NULL && path[0] != '\0') {
    p = path;
    while (*p != '\0') {
      const char* e = strchr(p, ':');
      size_t len = (e == NULL) ? strlen(p) : (size_t)(e - p);
      char dir[1025];
      char* cand;
      if (len == 0) len = 1;
      if (len > 1024) len = 1024;
      memcpy(dir, p, len);
      dir[len] = '\0';
      if (dir[0] == '\0') dir[0] = '.';
      cand = pstrdupf("%s/%s", dir, name);
      if (cand != NULL && path_is_executable(cand)) return cand;
      TKMEM_FREE(cand);
      if (e == NULL) break;
      p = e + 1;
    }
  }
  {
    char* via = platform_find_via_login_shell(name);
    if (via != NULL) return via;
  }
  home = platform_get_home_dir();
  if (home != NULL && home[0] != '\0') {
    static const char* const rel[] = {".local/bin", ".npm-global/bin", ".volta/bin",
                                      ".fnm/current/bin", ".asdf/shims",
                                      ".local/share/mise/shims", ".pi/agent/bin", NULL};
    int32_t i;
    for (i = 0; rel[i] != NULL; i++) {
      char* cand = pstrdupf("%s/%s/%s", home, rel[i], name);
      if (cand != NULL && path_is_executable(cand)) {
        TKMEM_FREE(home);
        return cand;
      }
      TKMEM_FREE(cand);
    }
    {
      char* nvm_root = pstrdupf("%s/.nvm/versions/node", home);
      fs_dir_t* d = (nvm_root != NULL && fs_dir_exist(os_fs(), nvm_root))
                        ? fs_open_dir(os_fs(), nvm_root)
                        : NULL;
      if (d != NULL) {
        fs_item_t item;
        char best_ver[128] = "";
        char* best_path = NULL;
        while (fs_dir_read(d, &item) == RET_OK) {
          char* cand;
          if (item.name[0] != 'v') continue;
          cand = pstrdupf("%s/%s/bin/%s", nvm_root, item.name, name);
          if (cand != NULL && path_is_executable(cand)) {
            if (best_ver[0] == '\0' || strcmp(item.name, best_ver) > 0) {
              tk_strncpy(best_ver, item.name, sizeof(best_ver) - 1);
              TKMEM_FREE(best_path);
              best_path = cand;
              cand = NULL;
            }
          }
          TKMEM_FREE(cand);
        }
        fs_dir_close(d);
        TKMEM_FREE(nvm_root);
        if (best_path != NULL) {
          TKMEM_FREE(home);
          return best_path;
        }
      } else {
        TKMEM_FREE(nvm_root);
      }
    }
  }
  TKMEM_FREE(home);
  {
    static const char* const sys[] = {"/usr/local/bin", "/opt/homebrew/bin", "/usr/bin", NULL};
    int32_t i;
    for (i = 0; sys[i] != NULL; i++) {
      char* cand = pstrdupf("%s/%s", sys[i], name);
      if (cand != NULL && path_is_executable(cand)) return cand;
      TKMEM_FREE(cand);
    }
  }
  return NULL;
}
#endif /*_WIN32*/

char* platform_find_in_path(const char* name) {
  return platform_find_in_path_ex(name);
}


/* ============================ Windows 实现 ============================ */
#ifdef _WIN32
#define GL_PROBE_VENDOR 0x1F00
#define GL_PROBE_RENDERER 0x1F01
#define GL_PROBE_VERSION 0x1F02

typedef const char*(APIENTRY* fn_glGetString)(uint32_t name);
typedef HGLRC(WINAPI* fn_wglCreateContext)(HDC);
typedef BOOL(WINAPI* fn_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL(WINAPI* fn_wglDeleteContext)(HGLRC);
typedef int(WINAPI* fn_choosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR*);
typedef int(WINAPI* fn_setPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR*);

bool_t platform_get_gl_info(int32_t* major, int32_t* minor, char* renderer, int32_t cap) {
  HMODULE gl = LoadLibraryA("opengl32.dll");
  HMODULE gdi = LoadLibraryA("gdi32.dll");
  WNDCLASSEXA wc;
  ATOM atom = 0;
  HWND hwnd = NULL;
  HDC dc = NULL;
  HGLRC rc = NULL;
  PIXELFORMATDESCRIPTOR pfd;
  const char* ver = NULL;
  const char* rend = NULL;
  const char* vend = NULL;
  char ver_buf[64] = {0};
  char rend_buf[128] = {0};
  char vend_buf[128] = {0};

  if (major != NULL) *major = 0;
  if (minor != NULL) *minor = 0;
  if (renderer != NULL && cap > 0) renderer[0] = '\0';
  if (gl == NULL || gdi == NULL) {
    /* 只到一个得了另一个也得放：这两句柄一直拿着就是泄漏 */
    if (gl != NULL) FreeLibrary(gl);
    if (gdi != NULL) FreeLibrary(gdi);
    return FALSE;
  }

  memset(&wc, 0, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.style = CS_OWNDC;
  wc.lpfnWndProc = DefWindowProcA;
  wc.hInstance = GetModuleHandleA(NULL);
  wc.lpszClassName = "piGuiGlProbe";
  atom = RegisterClassExA(&wc);
  hwnd = CreateWindowExA(0, wc.lpszClassName, "piGui 探 OpenGL", WS_OVERLAPPEDWINDOW, -32000, -32000,
                         64, 64, NULL, NULL, wc.hInstance, NULL);
  if (hwnd == NULL) {
    if (atom != 0) UnregisterClassA(wc.lpszClassName, wc.hInstance);
    FreeLibrary(gl);
    FreeLibrary(gdi);
    return FALSE;
  }
  dc = GetDC(hwnd);
  memset(&pfd, 0, sizeof(pfd));
  pfd.nSize = sizeof(pfd);
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.cDepthBits = 24;
  pfd.iLayerType = PFD_MAIN_PLANE;

  if (dc != NULL) {
    fn_choosePixelFormat p_choose = (fn_choosePixelFormat)GetProcAddress(gdi, "ChoosePixelFormat");
    fn_setPixelFormat p_set = (fn_setPixelFormat)GetProcAddress(gdi, "SetPixelFormat");
    fn_wglCreateContext p_create = (fn_wglCreateContext)GetProcAddress(gl, "wglCreateContext");
    fn_wglMakeCurrent p_current = (fn_wglMakeCurrent)GetProcAddress(gl, "wglMakeCurrent");
    fn_wglDeleteContext p_del = (fn_wglDeleteContext)GetProcAddress(gl, "wglDeleteContext");
    fn_glGetString p_str = (fn_glGetString)GetProcAddress(gl, "glGetString");
    int fmt = p_choose == NULL ? 0 : p_choose(dc, &pfd);
    if (fmt != 0 && p_set != NULL && p_set(dc, fmt, &pfd) && p_create != NULL) {
      rc = p_create(dc);
      if (rc != NULL && p_current != NULL && p_current(dc, rc) && p_str != NULL) {
        /* glGetString 的字符串属于这个上下文：必须在删上下文之前拷走，
         * 不然下面读的是已释放内存（UAF）。 */
        const char* v = p_str(GL_PROBE_VERSION);
        const char* r = p_str(GL_PROBE_RENDERER);
        const char* vd = p_str(GL_PROBE_VENDOR);
        if (v != NULL) { strncpy(ver_buf, v, sizeof(ver_buf) - 1); ver_buf[sizeof(ver_buf) - 1] = '\0'; ver = ver_buf; }
        if (r != NULL) { strncpy(rend_buf, r, sizeof(rend_buf) - 1); rend_buf[sizeof(rend_buf) - 1] = '\0'; rend = rend_buf; }
        if (vd != NULL) { strncpy(vend_buf, vd, sizeof(vend_buf) - 1); vend_buf[sizeof(vend_buf) - 1] = '\0'; vend = vend_buf; }
      }
    }
    if (rc != NULL) {
      if (p_current != NULL) p_current(NULL, NULL);
      if (p_del != NULL) p_del(rc);
    }
    ReleaseDC(hwnd, dc);
  }
  DestroyWindow(hwnd);
  if (atom != 0) UnregisterClassA(wc.lpszClassName, wc.hInstance);

  if (ver == NULL) {
    FreeLibrary(gl);
    FreeLibrary(gdi);
    return FALSE;
  }
  if (major != NULL && minor != NULL) sscanf(ver, "%d.%d", (int*)major, (int*)minor);
  if (renderer != NULL && cap > 0) {
    snprintf(renderer, cap, "%s / %s（版本串 %s）", rend == NULL ? "?" : rend,
             vend == NULL ? "?" : vend, ver);
  }
  FreeLibrary(gl); /* 探一次就完：dll 句柄别老拿着 */
  FreeLibrary(gdi);
  return TRUE;
}

bool_t platform_get_module_file(const char* name_utf8, char* out, int32_t cap) {
  wchar_t* w;
  HMODULE h;
  wchar_t path[MAX_PATH + 2];
  char* u8;
  if (name_utf8 == NULL || out == NULL || cap < 1) return FALSE;
  out[0] = '\0';
  w = plat_u8_to_w(name_utf8);
  if (w == NULL) return FALSE;
  h = GetModuleHandleW((const wchar_t*)w);
  TKMEM_FREE(w);
  if (h == NULL) return FALSE;
  if (GetModuleFileNameW(h, path, MAX_PATH) == 0) return FALSE;
  u8 = plat_w_to_u8(path);
  if (u8 == NULL) return FALSE;
  snprintf(out, cap, "%s", u8);
  TKMEM_FREE(u8);
  return TRUE;
}

void platform_message_box(const char* text_utf8, const char* title_utf8) {
  wchar_t* wtext;
  wchar_t* wtitle;
  if (text_utf8 == NULL || platform_env_get_bool("PIGUI_NO_MSGBOX")) return;
  wtext = plat_u8_to_w(text_utf8);
  wtitle = plat_u8_to_w(title_utf8 == NULL ? "piGui" : title_utf8);
  if (wtext != NULL) {
    MessageBoxW(NULL, (const wchar_t*)wtext, (const wchar_t*)(wtitle == NULL ? L"piGui" : wtitle),
                MB_OK | MB_ICONWARNING | MB_TOPMOST);
  }
  TKMEM_FREE(wtext);
  TKMEM_FREE(wtitle);
}

bool_t platform_open_url(const char* url) {
  wchar_t* wurl;
  HINSTANCE r;
  if (url == NULL || (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0)) {
    return FALSE;
  }
  wurl = (wchar_t*)plat_u8_to_w(url);
  if (wurl == NULL) return FALSE;
  r = ShellExecuteW(NULL, L"open", wurl, NULL, NULL, SW_SHOWNORMAL);
  TKMEM_FREE(wurl);
  return ((INT_PTR)r > 32) ? TRUE : FALSE;
}

typedef struct _enum_win_ctx {
  DWORD pid;
  bool_t maximize;
  HWND found;
} enum_win_ctx_t;

static BOOL CALLBACK pigui_enum_window(HWND hwnd, LPARAM lparam) {
  enum_win_ctx_t* ctx = (enum_win_ctx_t*)lparam;
  DWORD pid = 0;
  wchar_t title[128] = {0};
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != ctx->pid) return TRUE;
  if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
  if (GetWindowTextW(hwnd, title, ARRAY_SIZE(title)) <= 0) return TRUE;
  ctx->found = hwnd;
  if (ctx->maximize) ShowWindow(hwnd, SW_SHOWMAXIMIZED);
  return FALSE;
}

static HWND my_hwnd(void) {
  enum_win_ctx_t ctx;
  ctx.pid = GetCurrentProcessId();
  ctx.maximize = FALSE;
  ctx.found = NULL;
  EnumWindows(pigui_enum_window, (LPARAM)&ctx);
  return ctx.found;
}

bool_t platform_maximize_window(void) {
  /* 以前把进程 PID 和 1 比（传的是 (LPARAM)1）：永远找不到自己的窗口，
   * 最大化从来没成功过。现在把 pid + 动作打包递进去。 */
  enum_win_ctx_t ctx;
  ctx.pid = GetCurrentProcessId();
  ctx.maximize = TRUE;
  ctx.found = NULL;
  EnumWindows(pigui_enum_window, (LPARAM)&ctx);
  if (ctx.found != NULL) {
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HICON hbig = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    HICON hsmall = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (hbig != NULL) SendMessageW(ctx.found, WM_SETICON, ICON_BIG, (LPARAM)hbig);
    if (hsmall != NULL) SendMessageW(ctx.found, WM_SETICON, ICON_SMALL, (LPARAM)hsmall);
  }
  return ctx.found != NULL ? TRUE : FALSE;
}

/* 选一个文件夹：Windows 原生对话框（IFileOpenDialog + FOS_PICKFOLDERS）。
 * 为什么不用 AWTK 的 file_chooser：它要 folder_chooser.xml 这套界面资源，本项目的 res 里没带，
 * window_open 打不开却仍然返 RET_OK（cwd 是空串）——就是“点新建/打开什么反应都没”。
 * 返回 TKMEM_ALLOC 的 UTF-8 路径；用户取消或出错返回 NULL。
 * 注意：对话框期间 AWTK 主循环（包括读 pi 管道的泵）会停，但后台 pi 那一轮不会丢
 *（输出堆在管道里），和“附件”按钮的 GetOpenFileNameW 一样。 */
char* platform_pick_folder(const char* init_dir_utf8) {
  HRESULT hr;
  HRESULT hr_init;
  bool_t we_init_com = FALSE;
  IFileOpenDialog* dlg = NULL;
  IShellItem* item = NULL;
  IShellItem* folder = NULL;
  wchar_t* wpath = NULL;
  wchar_t* winit = NULL;
  char* out = NULL;
  HWND owner = my_hwnd();
  FILEOPENDIALOGOPTIONS opts = 0;

  hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  /* S_FALSE = 本线程已初始化过：这次也得配对一个 CoUninitialize，不然计数漏增 */
  we_init_com = (hr_init == S_OK || hr_init == S_FALSE) ? TRUE : FALSE;

  hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog,
                        (void**)&dlg);
  if (FAILED(hr) || dlg == NULL) {
    log_debug("piGui: 选文件夹：建 IFileOpenDialog 失败 hr=%08lx\n", (unsigned long)hr);
    if (we_init_com) CoUninitialize();
    return NULL;
  }
  if (SUCCEEDED(dlg->lpVtbl->GetOptions(dlg, &opts))) {
    dlg->lpVtbl->SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
  }
  {
    /* 标题默认是“选择文件”，读着歧义，改成“选择文件夹” */
    wchar_t* wtitle = plat_u8_to_w("Choose a folder");
    if (wtitle != NULL) {
      HRESULT hr_t = dlg->lpVtbl->SetTitle(dlg, wtitle);
      if (FAILED(hr_t)) log_debug("piGui: 选文件夹：设标题失败 hr=%08lx\n", (unsigned long)hr_t);
      TKMEM_FREE(wtitle);
    }
  }
  if (init_dir_utf8 != NULL && init_dir_utf8[0] != '\0') {
    winit = plat_u8_to_w(init_dir_utf8);
    if (winit != NULL &&
        SUCCEEDED(SHCreateItemFromParsingName(winit, NULL, &IID_IShellItem, (void**)&folder))) {
      dlg->lpVtbl->SetFolder(dlg, folder);
      dlg->lpVtbl->SetDefaultFolder(dlg, folder);
    }
  }
  hr = dlg->lpVtbl->Show(dlg, owner);
  if (folder != NULL) folder->lpVtbl->Release(folder);
  TKMEM_FREE(winit); /* 初始目录那份 UTF-16 用完了就放 */
  if (FAILED(hr)) {
    /* 0x800704c7 = 用户取消（点 X / Esc）；其它 hr 多半是框根本没弹出来 */
    log_debug("piGui: 选文件夹：没选成 hr=%08lx\n", (unsigned long)hr);
    dlg->lpVtbl->Release(dlg);
    if (we_init_com) CoUninitialize();
    return NULL;
  }
  if (SUCCEEDED(dlg->lpVtbl->GetResult(dlg, &item)) && item != NULL) {
    if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &wpath)) && wpath != NULL) {
      out = plat_w_to_u8(wpath);
      CoTaskMemFree(wpath); /* 这个缓冲是 shell 给的，必须用 CoTaskMemFree 放 */
    }
    item->lpVtbl->Release(item);
  }
  dlg->lpVtbl->Release(dlg);
  if (we_init_com) CoUninitialize();
  return out;
}

/* DPI 感知：必须在创建窗口之前调。
 * Per-Monitor V2：跨不同 DPI 屏幕时 Windows 会重发 WM_DPICHANGED，窗口像素尺寸跟着变，
 * 我们再用 GetDpiForWindow 重算字号 —— 而不是假设 96dpi 固定像素。 */
typedef BOOL(WINAPI* SetProcessDpiAwarenessContext_fn)(void* ctx);

bool_t platform_set_dpi_aware(void) {
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32 != NULL) {
    SetProcessDpiAwarenessContext_fn fn =
        (SetProcessDpiAwarenessContext_fn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (void*)-4 */
    if (fn != NULL && fn((void*)-4)) return TRUE;
    fn = (SetProcessDpiAwarenessContext_fn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (fn != NULL && fn((void*)-3)) return TRUE; /* PER_MONITOR_AWARE */
  }
  return SetProcessDPIAware();
}

void platform_hide_console(void) {
  /* 运行时不想要那个黑底控制台：日志已经写 pigui.log，控制台只会挡在窗口后面。
     （它是 AWTK 的 TK_ENABLE_CONSOLE / SDL 给进程开的，不是我们自己建的。）
     PIGUI_CONSOLE=1 就留着，方便在终端里看日志。 */
  HWND h = GetConsoleWindow();
  if (h == NULL) return;
  log_debug("piGui: 检测到控制台窗口，隐掉并摘钩（要留着就设 PIGUI_CONSOLE=1）\n");
  ShowWindow(h, SW_HIDE);
  FreeConsole();
}

typedef UINT(WINAPI* GetDpiForWindow_fn)(HWND);

/* 真 DPI（不是比例）：字号按物理尺寸走（磅→像素）要用它。
   窗口拿不到就退到屏幕 DPI，再拿不到才算 96（那等于系统 100%）。 */
float platform_get_window_dpi(void) {
  HWND hwnd = my_hwnd();
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (hwnd != NULL && user32 != NULL) {
    GetDpiForWindow_fn fn = (GetDpiForWindow_fn)GetProcAddress(user32, "GetDpiForWindow");
    if (fn != NULL) {
      UINT dpi = fn(hwnd);
      if (dpi > 0) return (float)dpi;
    }
  }
  {
    HDC dc = GetDC(NULL);
    float dpi = 96.0f;
    if (dc != NULL) {
      int32_t v = GetDeviceCaps(dc, LOGPIXELSX);
      ReleaseDC(NULL, dc);
      if (v > 0) dpi = (float)v;
    }
    return dpi;
  }
}

float platform_get_window_dpi_scale(void) {
  HWND hwnd = my_hwnd();
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (hwnd != NULL && user32 != NULL) {
    GetDpiForWindow_fn fn = (GetDpiForWindow_fn)GetProcAddress(user32, "GetDpiForWindow");
    if (fn != NULL) {
      UINT dpi = fn(hwnd);
      if (dpi > 0) return (float)dpi / 96.0f;
    }
  }
  return platform_get_dpi_scale();
}

/* 系统“文本大小”（设置 → 辅助功能 → 让文本更大 / Make text bigger）。
 * 这条跟显示缩放是两套：GetDpiForWindow 不体它，它在注册表里
 *（HKCU\Software\Microsoft\Accessibility\TextScaleFactor，100 = 不放大，滑杆最大 225）。
 * 不跟它走的话，用户在系统里把字调大，本程序照旧小字。
 * 读注册表而不是 SPI_GETNONCLIENTMETRICS：后者的 lfHeight 跟着进程 DPI 感知变，算不出这个倍数。 */
float platform_get_text_scale(void) {
  DWORD pct = 0;
  DWORD cb = sizeof(pct); /* RegGetValue：传了 pvData 就必须给 pcbData，否则直接 ERROR_INVALID_PARAMETER(87) */
  LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility",
                            L"TextScaleFactor", RRF_RT_REG_DWORD, NULL, &pct, &cb);
  if (st != ERROR_SUCCESS || pct < 100) return 1.0f; /* 没设过 / 老系统：就是 100% */
  if (pct > 400) pct = 400;
  return (float)pct / 100.0f;
}

float platform_get_dpi_scale(void) {
  HDC dc = GetDC(NULL);
  float s = 1.0f;
  if (dc != NULL) {
    int32_t dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    if (dpi > 0) s = (float)dpi / 96.0f;
  }
  if (s < 1.0f) s = 1.0f;
  return s;
}

#else /*_WIN32*/
/* ============================ POSIX 实现 ============================ */

/* ---------- 非 Windows：把 OpenGL / DPI 真正探出来 ----------
 * Windows 那边靠 WGL + GetDpiForWindow；这里同思路：自己探，不靠 SDL/AWTK，
 * 并且所有函数都是运行时 dlopen 取地址（跟 Windows 用 LoadLibrary/GetProcAddress 一致）。
 * Xlib 头只在 AWTK_PLATFORM_HAVE_X11（CMake 探测到 X11/Xlib.h 时定义）下引；没探到时下面退回 96dpi/无 GL，
 * 并在日志里说清楚是“没 X11 支持”，不是“这台机器没 OpenGL”。 */
#define GL_PROBE_VENDOR 0x1F00
#define GL_PROBE_RENDERER 0x1F01
#define GL_PROBE_VERSION 0x1F02
#ifdef AWTK_PLATFORM_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h> /* XVisualInfo / XSetWindowAttributes：GL 探验要按选中的可视化建窗口 */
#include <X11/Xatom.h>

typedef struct _x11_t {
  void* lib;
  Display* (*x_OpenDisplay)(const char* name);
  int (*x_CloseDisplay)(Display* display);
  int (*x_DefaultScreen)(Display* display);
  Window (*x_RootWindow)(Display* display, int screen);
  Window (*x_DefaultRootWindow)(Display* display);
  int (*x_DisplayWidth)(Display* display, int screen);
  int (*x_DisplayHeight)(Display* display, int screen);
  int (*x_DisplayWidthMM)(Display* display, int screen);
  int (*x_DisplayHeightMM)(Display* display, int screen);
  char* (*x_ResourceManagerString)(Display* display);
  char* (*x_ScreenResourceString)(Screen* screen);
  Screen* (*x_ScreenOfDisplay)(Display* display, int screen_number);
  char* (*x_GetDefault)(Display* display, const char* res_name, const char* res_class);
  Atom (*x_InternAtom)(Display* display, const char* atom_name, int only_if_exists);
  char* (*x_GetAtomName)(Display* display, Atom atom);
  Window (*x_GetSelectionOwner)(Display* display, Atom selection);
  /* 参数顺序按 Xlib.h 原样（末尾三个：nitems_return、bytes_after_return、prop_return）：
       int XGetWindowProperty(Display*, Window w, Atom property, long long_offset,
            long long_length, Bool delete, Atom req_type,
            Atom* actual_type_return, int* actual_format_return,
            unsigned long* nitems_return, unsigned long* bytes_after_return,
            unsigned char** prop_return);
     这三个都是指针，写反了编译器不报错，但 Xlib 会把“条目数”写进存数据的变量里，
     紧接着 XFree(1) 就是段错（实测在 libX11 里崩）。
     顺序以 Xlib.h 为准：nitems_return, bytes_after_return, prop_return
     （网上那份 man 页把后两个写成反的，别照抄）。 */
  int (*x_GetWindowProperty)(Display* display, Window w, Atom property, long prop_offset,
                             long prop_length, int delete, Atom req_type, Atom* actual_type,
                             int* actual_format, unsigned long* nitems, unsigned long* bytes_after,
                             unsigned char** prop);
  int (*x_GetWindowAttributes)(Display* display, Window w, XWindowAttributes* attribs_return);
  int (*x_SetErrorHandler)(int (*handler)(Display*, XErrorEvent*));
  Window (*x_CreateSimpleWindow)(Display* display, Window parent, int x, int y, unsigned int w,
                               unsigned int h, unsigned int border, unsigned long bg,
                               unsigned long fg);
  Colormap (*x_CreateColormap)(Display* display, Window w, Visual* visual, int alloc);
  Window (*x_CreateWindow)(Display* display, Window parent, int x, int y, unsigned int w,
                           unsigned int h, unsigned int border_width, int depth, unsigned int wc,
                           Visual* visual, unsigned long valuemask,
                           XSetWindowAttributes* attributes);
  int (*x_FreeColormap)(Display* display, Colormap cmap);
  int (*x_DestroyWindow)(Display* display, Window w);
  int (*x_SendEvent)(Display* display, Window dest, int propagate, long mask, XEvent* event);
  int (*x_Sync)(Display* display, int flush);
  int (*x_MoveResizeWindow)(Display* display, Window w, int x, int y, unsigned int w_, unsigned int h_);
  int (*x_QueryTree)(Display* display, Window w, Window* root_return, Window* parent_return,
                   Window** children_return, unsigned int* nchildren_return);
  int (*x_XGetErrorText)(Display* display, int code, char* buffer, int nbytes);
  void (*x_Free)(void* data); /* XFree：上面那些查询返的内存都由 Xlib 分配 */
} x11_t;

static x11_t s_x11;
static bool_t s_x11_tried = FALSE;
/* 连接开着不关：DPI 是定时查的（跳屏要重算），每次重新连一太贵。进程退出时系统回收。 */
static Display* s_x11_dpy = NULL;

static int x11_quiet_error(Display* display, XErrorEvent* ev) {
  /* 属性/窗口查询遇到并发销毁（WM 正在改窗口）不能把进程带下去：吐下就继续。 */
  (void)display;
  (void)ev;
  return 0;
}

static const x11_t* x11_api(void) {
  if (s_x11_tried) return s_x11.lib != NULL ? &s_x11 : NULL;
  s_x11_tried = TRUE;
  /* libSDL2 已经把 libX11 带进进程了：dlopen 拿到的是同一份，不会开第二套 Xlib。 */
  s_x11.lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_GLOBAL);
  if (s_x11.lib == NULL) s_x11.lib = dlopen("libX11.so", RTLD_LAZY | RTLD_GLOBAL);
  if (s_x11.lib == NULL) {
    log_warn("piGui: 找不到 libX11（%s）：拿不到屏幕 DPI，也无法最大化窗口\n",
             dlerror() == NULL ? "?" : dlerror());
    return NULL;
  }
#define X11_LOAD(field, sym) \
  s_x11.x_##field = (__typeof__(s_x11.x_##field))dlsym(s_x11.lib, sym)
  X11_LOAD(OpenDisplay, "XOpenDisplay");
  X11_LOAD(CloseDisplay, "XCloseDisplay");
  X11_LOAD(DefaultScreen, "XDefaultScreen");
  X11_LOAD(RootWindow, "XRootWindow");
  X11_LOAD(DefaultRootWindow, "XDefaultRootWindow");
  X11_LOAD(DisplayWidth, "XDisplayWidth");
  X11_LOAD(DisplayHeight, "XDisplayHeight");
  X11_LOAD(DisplayWidthMM, "XDisplayWidthMM");
  X11_LOAD(DisplayHeightMM, "XDisplayHeightMM");
  X11_LOAD(ResourceManagerString, "XResourceManagerString");
  X11_LOAD(ScreenResourceString, "XScreenResourceString");
  X11_LOAD(GetDefault, "XGetDefault");
  X11_LOAD(InternAtom, "XInternAtom");
  X11_LOAD(GetAtomName, "XGetAtomName");
  X11_LOAD(GetSelectionOwner, "XGetSelectionOwner");
  X11_LOAD(GetWindowProperty, "XGetWindowProperty");
  X11_LOAD(GetWindowAttributes, "XGetWindowAttributes");
  X11_LOAD(GetWindowAttributes, "XGetWindowAttributes");
  X11_LOAD(SetErrorHandler, "XSetErrorHandler");
  X11_LOAD(CreateSimpleWindow, "XCreateSimpleWindow");
  X11_LOAD(CreateColormap, "XCreateColormap");
  X11_LOAD(CreateWindow, "XCreateWindow");
  X11_LOAD(FreeColormap, "XFreeColormap");
  X11_LOAD(DestroyWindow, "XDestroyWindow");
  X11_LOAD(SendEvent, "XSendEvent");
  X11_LOAD(Sync, "XSync");
  X11_LOAD(MoveResizeWindow, "XMoveResizeWindow");
  X11_LOAD(QueryTree, "XQueryTree");
  X11_LOAD(Free, "XFree");
#undef X11_LOAD
  if (s_x11.x_OpenDisplay == NULL || s_x11.x_DefaultScreen == NULL || s_x11.x_DisplayWidth == NULL ||
      s_x11.x_DisplayWidthMM == NULL) {
    log_warn("piGui: libX11 里少了必要的函数：拿不到屏幕 DPI\n");
    return NULL;
  }
  return &s_x11;
}

/* 释放 Xlib 给的缓冲（不链 libX11，所以不能用 XFree 宏，只能走取到的函数指针）。 */
static void x11_free(const x11_t* api, void* p) {
  if (p == NULL) return;
  if (api != NULL && api->x_Free != NULL) api->x_Free(p);
}

/* 自己的 X 连接（探 DPI / 探 GL / 最大化都用它）。失败返回 NULL（没 DISPLAY / X 挂了）。 */
static Display* x11_dpy(const x11_t** api_out) {
  const x11_t* api = x11_api();
  if (api_out != NULL) *api_out = api;
  if (api == NULL) return NULL;
  if (s_x11_dpy == NULL) {
    s_x11_dpy = api->x_OpenDisplay(NULL);
    if (s_x11_dpy == NULL) {
      log_debug("piGui: 连不上 X 服务器（DISPLAY=%s）\n",
                getenv("DISPLAY") == NULL ? "(未设)" : getenv("DISPLAY"));
      return NULL;
    }
    if (api->x_SetErrorHandler != NULL) api->x_SetErrorHandler(x11_quiet_error);
  }
  return s_x11_dpy;
}

/* 在一份 X 资源串里找 “Xft.dpi: <数>”（RESOURCE_MANAGER / SCREEN_RESOURCES 就这个格式）。 */
static bool_t xft_dpi_from_resources(const char* res, float* out) {
  const char* p = res;
  if (res == NULL || out == NULL) return FALSE;
  while ((p = strstr(p, "Xft.dpi")) != NULL) {
    const char* q = p + 7;
    while (*q == ' ' || *q == '\t' || *q == ':') q++;
    if (*q != '\0') {
      char* end = NULL;
      double v = strtod(q, &end);
      if (end != q && v >= 20.0 && v <= 1000.0) {
        *out = (float)v;
        return TRUE;
      }
    }
    p = (q > p) ? q : p + 7;
  }
  return FALSE;
}

/* 把根窗上的一个文本属性整份拿下来（X11 的 RESOURCE_MANAGER / SCREEN_RESOURCES 就是根窗属性）。
 * 返自己分配的 NUL 结尾串（调用方 TKMEM_FREE），拿不到返 NULL。
 * 为什么不直接用 XResourceManagerString()：那份数据库是“懒加载 + 只加载一次”，
 * 先叫 XScreenResourceString() 会把连接里的加载标记立起来，之后 XResourceManagerString()
 * 永远返 NULL（实测：xrdb 设了 Xft.dpi 也读不到）。属性自已是去 X 服务器读的，没这个坑。 */
static char* x11_root_prop_text(const x11_t* api, Display* dpy, const char* prop_name) {
  Atom prop;
  Atom actual = None;
  unsigned char* data = NULL;
  unsigned long nitems = 0, after = 0;
  int fmt = 0;
  Window root;
  char* out = NULL;

  if (api->x_InternAtom == NULL || api->x_GetWindowProperty == NULL) return NULL;
  root = api->x_DefaultRootWindow != NULL ? api->x_DefaultRootWindow(dpy)
                                          : api->x_RootWindow(dpy, api->x_DefaultScreen(dpy));
  if (root == None) return NULL;
  prop = api->x_InternAtom(dpy, prop_name, 0);
  if (prop == None) return NULL;
  /* long_length 的单位是 4 字节：65536 就是最多拿 256KB（ RESOURCE_MANAGER 一般不会过这个数） */
  if (api->x_GetWindowProperty(dpy, root, prop, 0, 65536, 0, AnyPropertyType, &actual, &fmt, &nitems,
                               &after, &data) != Success ||
      fmt != 8 || data == NULL || nitems == 0) {
    x11_free(api, data);
    return NULL;
  }
  out = TKMEM_ZALLOCN(char, nitems + 1);
  if (out != NULL) memcpy(out, data, nitems);
  x11_free(api, data);
  return out;
}

/* XSETTINGS（GNOME/XFCE 的 xsettings daemon 把 Xft/DPI 经这条通道发出来）。
 * 位置：选择子 _XSETTINGS_S<screen> 的拥有者窗口上的 _XSETTINGS_SETTINGS 属性。
 * 格式：头 4+4+4，然后 n 个条目；整数条目值占 4 字节；Xft/DPI 的单位是 1/1024 dpi。 */
static float xsettings_xft_dpi(const x11_t* api, Display* dpy, int screen) {
  char sel_name[64];
  Atom sel, prop, type;
  Window owner;
  unsigned char* data = NULL;
  unsigned long nitems = 0, bytes_after = 0;
  Atom actual_type = None; /* Xlib 无条件写这个输出参数：传 NULL 就是在 libX11 里写空指针 */
  int fmt = 0;
  float ret = 0.0f;

  if (api->x_InternAtom == NULL || api->x_GetSelectionOwner == NULL ||
      api->x_GetWindowProperty == NULL) {
    return 0.0f;
  }
  tk_snprintf(sel_name, sizeof(sel_name), "_XSETTINGS_S%d", screen);
  sel = api->x_InternAtom(dpy, sel_name, 0);
  prop = api->x_InternAtom(dpy, "_XSETTINGS_SETTINGS", 0);
  type = api->x_InternAtom(dpy, "_XSETTINGS_SETTINGS", 0);
  if (sel == None || prop == None) return 0.0f;
  owner = api->x_GetSelectionOwner(dpy, sel);
  if (owner == None) return 0.0f;
  if (api->x_GetWindowProperty(dpy, owner, prop, 0, 4096, 0, type, &actual_type, &fmt, &nitems,
                               &bytes_after, &data) != Success ||
      data == NULL || fmt != 8 || nitems < 12) {
    x11_free(api, data);
    return 0.0f;
  }
  {
    /* XSETTINGS 自带字节序标志；本机是小端，不是小端就放弃（不猜）。 */
    const unsigned char* b = (const unsigned char*)data;
    size_t n = (size_t)nitems;
    size_t o = 0;
    size_t count = 0;
    int big = (b[0] == 'B') ? 1 : 0;
    if (b[0] != 'B' && b[0] != 'l') goto done;
    if (big) goto done;
    count = (size_t)((uint32_t)b[8] | ((uint32_t)b[9] << 8) | ((uint32_t)b[10] << 16) |
                     ((uint32_t)b[11] << 24));
    o = 12;
    while (count-- > 0 && o + 4 <= n) {
      unsigned char vtype = b[o];
      size_t name_len;
      size_t start = o;
      char namebuf[64];
      o += 2;
      name_len = (size_t)((uint32_t)b[o] | ((uint32_t)b[o + 1] << 8));
      o += 2;
      if (o + name_len > n) break;
      if (name_len >= sizeof(namebuf)) name_len = sizeof(namebuf) - 1;
      memcpy(namebuf, b + o, name_len);
      namebuf[name_len] = '\0';
      o += ((name_len + 3u) / 4u) * 4u; /* 名字补到 4 字节 */
      o += 4;                          /* last_change_serial */
      if (o + 4 > n) break;
      {
        int32_t ival = (int32_t)((uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) |
                                ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24));
        if (vtype == 0 && strcmp(namebuf, "Xft/DPI") == 0 && ival > 20 * 1024 &&
            ival < 1000 * 1024) {
          ret = (float)ival / 1024.0f;
          break;
        }
      }
      o += 4;
      (void)start;
    }
  }
done:
  x11_free(api, data);
  return ret;
}
/* 屏幕 DPI：优先级
 *   1) SCREEN_RESOURCES 里的 Xft.dpi（xrdb -screen / 部分发行版写这份）
 *   2) RESOURCE_MANAGER 里的 Xft.dpi（xrdb / 多数桌面环境设的就是这个）
 *   3) XSETTINGS 的 Xft/DPI（GNOME/XFCE 的 xsettings daemon）
 *   4) X 报的物理尺寸（XDisplayWidth / XDisplayWidthMM）——没有 Xft 设置时的标准退路
 *   5) 96（真查不到，写日志说明）
 * X11 本身没有“每窗口 DPI”这个东西（那是 Windows 的 GetDpiForWindow），
 * 上面这几条就是 X11 上工具链实际在用的口径。 */
static float x11_dpi_value(const char** source_out) {
  const x11_t* api = NULL;
  Display* dpy = x11_dpy(&api);
  int screen = 0;
  float dpi = 0.0f;

  if (source_out != NULL) *source_out = NULL;
  if (api == NULL || dpy == NULL) return 0.0f;
  screen = api->x_DefaultScreen != NULL ? api->x_DefaultScreen(dpy) : 0;

  {
    /* 资源库两条路，都是直读根窗属性：
       SCREEN_RESOURCES（有些驱动/会话只写屏上那份）、RESOURCE_MANAGER（xrdb -merge、
       GTK/Qt 用的就是这条）。Xft.dpi 是桌面环境“显示缩放”的事实标准入口。 */
    static const char* props[] = { "SCREEN_RESOURCES", "RESOURCE_MANAGER" };
    int pi = 0;
    for (pi = 0; pi < 2; pi++) {
      char* res = x11_root_prop_text(api, dpy, props[pi]);
      if (res == NULL) continue;
      if (xft_dpi_from_resources(res, &dpi)) {
        if (source_out != NULL) *source_out = props[pi];
        TKMEM_FREE(res);
        return dpi;
      }
      TKMEM_FREE(res);
    }
  }
  if (api->x_GetDefault != NULL) {
    char* v = api->x_GetDefault(dpy, "Xft", "dpi");
    if (v != NULL) {
      char* end = NULL;
      double d = strtod(v, &end);
      if (end != v && d >= 20.0 && d <= 1000.0) {
        if (source_out != NULL) *source_out = "XGetDefault Xft.dpi";
        return (float)d;
      }
    }
  }
  {
    float xs = xsettings_xft_dpi(api, dpy, screen);
    if (xs > 0.0f) {
      if (source_out != NULL) *source_out = "XSETTINGS Xft/DPI";
      return xs;
    }
  }
  if (api->x_DisplayWidthMM != NULL) {
    int px = api->x_DisplayWidth(dpy, screen);
    int mm = api->x_DisplayWidthMM(dpy, screen);
    int pxy = api->x_DisplayHeight != NULL ? api->x_DisplayHeight(dpy, screen) : 0;
    int mmy = api->x_DisplayHeightMM != NULL ? api->x_DisplayHeightMM(dpy, screen) : 0;
    double dx = (px > 0 && mm > 0) ? ((double)px * 25.4) / (double)mm : 0.0;
    double dy = (pxy > 0 && mmy > 0) ? ((double)pxy * 25.4) / (double)mmy : 0.0;
    double d = dx > 0 ? dx : dy;
    if (d >= 20.0 && d <= 1000.0) {
      if (source_out != NULL) *source_out = "X 报的屏幕物理尺寸";
      return (float)d;
    }
  }
  return 0.0f;
}

/* 本进程的 X11 窗口（按 _NET_WM_PID 认）：最大化要用。 */
static Window x11_my_window(const x11_t* api, Display* dpy) {
  Window root;
  Window* kids = NULL;
  unsigned int n = 0;
  Window found = None;
  int best_area = 0;
  unsigned int i;
  Atom net_wm_pid;
  if (api->x_QueryTree == NULL || api->x_GetWindowProperty == NULL || api->x_InternAtom == NULL) {
    return None;
  }
  root = api->x_DefaultRootWindow != NULL ? api->x_DefaultRootWindow(dpy)
                                        : api->x_RootWindow(dpy, api->x_DefaultScreen(dpy));
  if (root == None) return None;
  {
    /* Xlib 的 XQueryTree 无条件写 root_return/parent_return：传 NULL 就是在 libX11 里
       写空指针（协议上那俩是可选的，Xlib 不是）。 */
    Window q_root = None, q_parent = None;
    /* XQueryTree 返的是 Status（1=成功），不是 XGetWindowProperty 那种 Success(0)：
       拿 !=Success 判会把每次成功当成失败。 */
    int st = api->x_QueryTree(dpy, root, &q_root, &q_parent, &kids, &n);
    if (st == 0 || kids == NULL) {
      return None;
    }
  }
  net_wm_pid = api->x_InternAtom(dpy, "_NET_WM_PID", 0);
  if (net_wm_pid == None) {
    x11_free(api, kids);
    return None;
  }
  /* 本进程的窗口不止一个：SDL 还会建一个不上屏的“客户端领导窗”（WM_CLIENT_LEADER，
     10x10，没 map）。要的是“自家的、已映射上屏、面积最大的那个”。 */
  for (i = 0; i < n; i++) {
    unsigned char* data = NULL;
    unsigned long nitems = 0, bytes_after = 0;
    int fmt = 0;
    Atom actual = None;
    XWindowAttributes wa;
    long pid;
    if (api->x_GetWindowProperty(dpy, kids[i], net_wm_pid, 0, 1, 0, AnyPropertyType, &actual, &fmt,
                                 &nitems, &bytes_after, &data) != Success ||
        data == NULL || nitems == 0) {
      x11_free(api, data);
      continue;
    }
    pid = (fmt == 32) ? *(long*)data : (long)*(unsigned int*)data;
    x11_free(api, data);
    if (pid != (long)getpid()) continue;
    /* XGetWindowAttributes 也返 Status（1=成功，不是 Success=0）：
       拿 !=Success 判会把“拿到了”当成失败，只会拿到 SDL 那个 10x10 的领导窗。 */
    if (api->x_GetWindowAttributes == NULL ||
        api->x_GetWindowAttributes(dpy, kids[i], &wa) == 0) {
      if (found == None) found = kids[i];
      continue;
    }
    if (wa.map_state == IsUnmapped) continue;
    if (found == None || (wa.width * wa.height) > best_area) {
      found = kids[i];
      best_area = (int)wa.width * (int)wa.height;
    }
  }
  x11_free(api, kids);
  return found;
}

/* 按选中的可视化建一个探验用窗口（放在屏幕外）。
 * 两个坑：① 窗口必须用 GL 可视化/色深建，用根窗默认可视化建再去建 GL 上下文，Mesa 会在
 *    libGLX 里碰空指针；② Xlib 的 XCreateWindow 把 visual 这个参数当 Visual* 解引用
 *    （不是 XID），传 visualid 也一样崩（SDL 传的就是 vi->visual）。 */
static Window x11_gl_probe_window(const x11_t* api, Display* dpy, const XVisualInfo* vi,
                                  Colormap* out_cmap) {
  Window root;
  Window win = None;
  Colormap cmap = None;

  if (out_cmap != NULL) *out_cmap = None;
  if (api->x_CreateColormap == NULL || api->x_CreateWindow == NULL || vi == NULL) return None;
  root = api->x_RootWindow(dpy, api->x_DefaultScreen(dpy));
  cmap = api->x_CreateColormap(dpy, root, vi->visual, AllocNone);
  {
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap = cmap;
    swa.event_mask = StructureNotifyMask | ExposureMask;
    swa.border_pixel = 0;
    swa.background_pixel = 0;
    win = api->x_CreateWindow(dpy, root, -32000, -32000, 64, 64, 0, vi->depth, InputOutput,
                              vi->visual,
                              CWColormap | CWEventMask | CWBorderPixel | CWBackPixel, &swa);
  }
  if (win == None) {
    if (cmap != None && api->x_FreeColormap != NULL) api->x_FreeColormap(dpy, cmap);
    return None;
  }
  if (out_cmap != NULL) *out_cmap = cmap;
  if (api->x_Sync != NULL) api->x_Sync(dpy, 1);
  return win;
}
#endif /*AWTK_PLATFORM_HAVE_X11*/

bool_t platform_get_gl_info(int32_t* major, int32_t* minor, char* renderer, int32_t cap) {
  /* 缓存启动时（SDL2 建窗口前）的首次探测结果：
     主循环跑起来之后再调 glXMakeCurrent(dpy, None, NULL) 会把 SDL2/AWTK 当前的 OpenGL 上下文解绑，
     下一帧渲染立即段错误崩溃（例如点「关于」弹窗时）。 */
  static bool_t s_gl_done = FALSE;
  static bool_t s_gl_ok = FALSE;
  static int32_t s_gl_maj = 0;
  static int32_t s_gl_min = 0;
  static char s_gl_rend[256] = {0};

  if (s_gl_done) {
    if (major != NULL) *major = s_gl_maj;
    if (minor != NULL) *minor = s_gl_min;
    if (renderer != NULL && cap > 0) tk_strncpy(renderer, s_gl_rend, (size_t)cap - 1);
    return s_gl_ok;
  }
  s_gl_done = TRUE;

  /* 用 GLX 现场建一个上下文，读 GL_VERSION / GL_RENDERER / GL_VENDOR：
     和 Windows 那边用 WGL 探是同一路子。没显卡驱动时 Mesa 会回 llvmpipe（软实现，
     版本仍然很高）；没 libGL / 没 GLX 扩展 / 连不上 X 时这里返回 FALSE。
     全程 dlopen：链接期不依赖 libGL，没驱动的机器上程序还能起来。 */
  void* gl = NULL;
  const char* ver = NULL;
  const char* rend = NULL;
  const char* vend = NULL;
  char ver_buf[96] = {0};
  char rend_buf[128] = {0};
  char vend_buf[128] = {0};

  if (major != NULL) *major = 0;
  if (minor != NULL) *minor = 0;
  if (renderer != NULL && cap > 0) renderer[0] = '\0';

#ifdef AWTK_PLATFORM_HAVE_X11
  {
    const x11_t* api = NULL;
    Display* dpy = x11_dpy(&api);
    typedef const char* (*fn_glGetString)(unsigned int name);
    typedef int (*fn_glXQueryVersion)(Display*, int*, int*);
    typedef XVisualInfo* (*fn_glXChooseVisual)(Display*, int, int*);
    typedef void* (*fn_glXChooseFBConfig)(Display*, int, const int*, int*);
    typedef XVisualInfo* (*fn_glXGetVisualFromFBConfig)(Display*, void* /*GLXFBConfig*/);
    typedef void* (*fn_glXCreateContext)(Display*, XVisualInfo*, void*, int);
    typedef void* (*fn_glXCreateContextAttribsARB)(Display*, void* /*GLXFBConfig*/, void*, int,
                                                   const int*);
    typedef void (*fn_glXDestroyContext)(Display*, void*);
    typedef int (*fn_glXMakeCurrent)(Display*, unsigned long, void*);

    gl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_GLOBAL);
    if (gl == NULL) gl = dlopen("libGL.so", RTLD_LAZY | RTLD_GLOBAL);
    if (gl == NULL || api == NULL || dpy == NULL) {
      if (gl != NULL) dlclose(gl);
      log_debug("piGui: GL 探不了：libGL=%s X=%s\n", gl == NULL ? "没有" : "ok",
                dpy == NULL ? "没有" : "ok");
      return FALSE;
    }

    fn_glXQueryVersion p_query = (fn_glXQueryVersion)dlsym(gl, "glXQueryVersion");
    fn_glXChooseVisual p_choose = (fn_glXChooseVisual)dlsym(gl, "glXChooseVisual");
    fn_glXCreateContext p_create = (fn_glXCreateContext)dlsym(gl, "glXCreateContext");
    fn_glXDestroyContext p_destroy = (fn_glXDestroyContext)dlsym(gl, "glXDestroyContext");
    fn_glXMakeCurrent p_make = (fn_glXMakeCurrent)dlsym(gl, "glXMakeCurrent");
    fn_glGetString p_gstr = (fn_glGetString)dlsym(gl, "glGetString");

    int gmaj = 0, gmin = 0;
    if (p_query == NULL || p_choose == NULL || p_create == NULL || p_make == NULL ||
        p_gstr == NULL || !p_query(dpy, &gmaj, &gmin)) {
      if (gl != NULL) dlclose(gl);
      log_debug("piGui: 这台机器没有可用的 GLX（没 libGL 或屏上没 GLX 扩展）\n");
      return FALSE;
    }
    {
      /* 两条路：
         1) GLX 1.4：glXChooseFBConfig + glXCreateContextAttribsARB（要 3.2 Core）——
            SDL/AWTK 建真窗口时走的就是这条，所以按它报版本号才是 AWTK 实际会拿到的上下文；
         2) 只有老 GLX 的机器：glXChooseVisual + glXCreateContext（legacy 上下文），
            读到的版本会低，下面 main.c 的 3.2 门槛自然把它判掉。
         注意 glXCreateContextAttribsARB 的第 2 个参数是 GLXFBConfig（不是窗口！）。 */
      int fbattrs[] = { /* DRAWABLE_TYPE, WINDOW_BIT | RENDER_TYPE, RGBA_BIT | DOUBLEBUFFER,
                           True | RGBA8 | DEPTH>=16 | STENCIL>=8 */
                        0x8010, 0x0001, 0x8011, 0x0001, 5, 1, 8, 8, 9, 8, 10, 8, 11, 8,
                        12, 16, 13, 8, 0 };
      int visattrs[] = { /* GLX_RGBA, DOUBLEBUFFER, RGBA8, DEPTH>=16, STENCIL>=8 */
                         4, 5, 8, 8, 9, 8, 10, 8, 11, 8, 12, 16, 13, 8, 0 };
      int coreattrs[] = { /* 要 3.2 Core（AWTK 的 gl3 后端就是这份）。
                             CORE_PROFILE_BIT = 0x1：当成 0x8 发上去 Mesa 直接回
                             GLXBadProfileARB（实测）。 */
                          0x2091, 3, 0x2092, 2, 0x9126, 0x00000001, 0 };
      int screen = api->x_DefaultScreen(dpy);
      int ncfg = 0;
      void** cfgs = NULL;
      XVisualInfo* vi = NULL;
      Window win = None;
      Colormap cmap = None;
      void* rc = NULL;
      bool_t core_ctx = FALSE;
      fn_glXChooseFBConfig p_choosefb = (fn_glXChooseFBConfig)dlsym(gl, "glXChooseFBConfig");
      fn_glXGetVisualFromFBConfig p_vifb =
          (fn_glXGetVisualFromFBConfig)dlsym(gl, "glXGetVisualFromFBConfig");
      fn_glXCreateContextAttribsARB p_createarb =
          (fn_glXCreateContextAttribsARB)dlsym(gl, "glXCreateContextAttribsARB");

      (void)screen;
      if (p_choosefb != NULL && p_vifb != NULL && p_createarb != NULL) {
        cfgs = (void**)(void*)p_choosefb(dpy, screen, fbattrs, &ncfg);
        if (cfgs != NULL && ncfg > 0) {
          vi = p_vifb(dpy, cfgs[0]);
          win = x11_gl_probe_window(api, dpy, vi, &cmap);
          if (win != None) core_ctx = TRUE;
        }
      }
      if (win == None) {
        /* FBConfig 那条走不通：退回老 GLX（可视化 + legacy 上下文）。 */
        if (vi != NULL) {
          x11_free(api, vi);
          vi = NULL;
        }
        vi = p_choose(dpy, screen, visattrs);
        win = x11_gl_probe_window(api, dpy, vi, &cmap);
      }
      if (win == None) {
        if (vi != NULL) x11_free(api, vi);
        if (cfgs != NULL) x11_free(api, cfgs);
        if (gl != NULL) dlclose(gl);
        log_debug("piGui: 屏上没有可用的 GL 可视化（没装 GL 驱动？）\n");
        return FALSE;
      }
      if (core_ctx) rc = p_createarb(dpy, cfgs[0], NULL, 1, coreattrs);
      if (rc == NULL && vi != NULL) rc = p_create(dpy, vi, NULL, 1);
      if (rc != NULL && p_make(dpy, win, rc)) {
        ver = p_gstr(GL_PROBE_VERSION);
        rend = p_gstr(GL_PROBE_RENDERER);
        vend = p_gstr(GL_PROBE_VENDOR);
        if (ver != NULL) {
          tk_strncpy(ver_buf, ver, sizeof(ver_buf) - 1);
          ver = ver_buf;
        }
        if (rend != NULL) {
          tk_strncpy(rend_buf, rend, sizeof(rend_buf) - 1);
          rend = rend_buf;
        }
        if (vend != NULL) {
          tk_strncpy(vend_buf, vend, sizeof(vend_buf) - 1);
          vend = vend_buf;
        }
        p_make(dpy, None, NULL);
      }
      if (rc != NULL && p_destroy != NULL) p_destroy(dpy, rc);
      if (api->x_DestroyWindow != NULL) api->x_DestroyWindow(dpy, win);
      if (cmap != None && api->x_FreeColormap != NULL) api->x_FreeColormap(dpy, cmap);
      if (vi != NULL) x11_free(api, vi);
      if (cfgs != NULL) x11_free(api, cfgs);
      if (api->x_Sync != NULL) api->x_Sync(dpy, 1);
      /* X 连接继续拿着（DPI / 最大化还要用）：这里只拆掉探测用的窗口和上下文。 */
    }
    dlclose(gl);
    if (ver == NULL) return FALSE;
    sscanf(ver, "%d.%d", (int*)&s_gl_maj, (int*)&s_gl_min);
    snprintf(s_gl_rend, sizeof(s_gl_rend), "%s / %s（版本串 %s）", rend == NULL ? "?" : rend,
             vend == NULL ? "?" : vend, ver);
    s_gl_ok = TRUE;
    if (major != NULL) *major = s_gl_maj;
    if (minor != NULL) *minor = s_gl_min;
    if (renderer != NULL && cap > 0) tk_strncpy(renderer, s_gl_rend, (size_t)cap - 1);
    return TRUE;
  }
#elif defined(__APPLE__)
  /* macOS 原生通过 Cocoa/CGL 提供 OpenGL 4.1 Core Profile，不需要 X11/GLX 探测。 */
  (void)gl;
  (void)ver;
  (void)rend;
  (void)vend;
  (void)ver_buf;
  (void)rend_buf;
  (void)vend_buf;
  s_gl_maj = 4;
  s_gl_min = 1;
  snprintf(s_gl_rend, sizeof(s_gl_rend), "Apple OpenGL (macOS)");
  s_gl_ok = TRUE;
  if (major != NULL) *major = s_gl_maj;
  if (minor != NULL) *minor = s_gl_min;
  if (renderer != NULL && cap > 0) tk_strncpy(renderer, s_gl_rend, (size_t)cap - 1);
  return TRUE;
#else  /*AWTK_PLATFORM_HAVE_X11*/
  (void)gl;
  log_warn("piGui: 这份二进制没编进 X11 支持（AWTK_PLATFORM_HAVE_X11 未定义）：探不了 OpenGL\n");
  return FALSE;
#endif /*AWTK_PLATFORM_HAVE_X11*/
}

#if defined(__linux__)
typedef struct _mod_find_ctx {
  const char* want;
  char* out;
  int32_t cap;
  bool_t found;
} mod_find_ctx_t;

static int mod_find_cb(struct dl_phdr_info* info, size_t size, void* data) {
  mod_find_ctx_t* c = (mod_find_ctx_t*)data;
  const char* name = info->dlpi_name;
  (void)size;
  if (name == NULL || name[0] == '\0') return 0;
  {
    const char* base = strrchr(name, '/');
    base = (base == NULL) ? name : base + 1;
    if (strstr(base, c->want) != NULL) {
      snprintf(c->out, (size_t)c->cap, "%s", name);
      c->found = TRUE;
      return 1; /* 非 0 = 停 */
    }
  }
  return 0;
}

bool_t platform_get_module_file(const char* name_utf8, char* out, int32_t cap) {
  /* 跟 Windows 那边一样：回答“实际加载的是哪份库”（打包缺文件 / 加载错了版本靠这个看）。
     dl_iterate_phdr 遍历本进程已加载的模块，按文件名子串匹配（libawtk.so / awtk_be_gl3.so）。 */
  mod_find_ctx_t ctx;
  if (name_utf8 == NULL || out == NULL || cap < 1) return FALSE;
  out[0] = '\0';
  ctx.want = name_utf8;
  ctx.out = out;
  ctx.cap = cap;
  ctx.found = FALSE;
  dl_iterate_phdr(mod_find_cb, &ctx);
  return ctx.found ? TRUE : FALSE;
}
#elif defined(__APPLE__)
bool_t platform_get_module_file(const char* name_utf8, char* out, int32_t cap) {
  uint32_t i;
  uint32_t n;
  if (name_utf8 == NULL || out == NULL || cap < 1) return FALSE;
  out[0] = '\0';
  n = _dyld_image_count();
  for (i = 0; i < n; i++) {
    const char* path = _dyld_get_image_name(i);
    const char* base;
    if (path == NULL || path[0] == '\0') continue;
    base = strrchr(path, '/');
    base = (base == NULL) ? path : base + 1;
    if (strstr(base, name_utf8) != NULL) {
      snprintf(out, (size_t)cap, "%s", path);
      return TRUE;
    }
  }
  return FALSE;
}
#else
bool_t platform_get_module_file(const char* name_utf8, char* out, int32_t cap) {
  (void)name_utf8;
  if (out != NULL && cap > 0) out[0] = '\0';
  return FALSE;
}
#endif

void platform_message_box(const char* text_utf8, const char* title_utf8) {
  fprintf(stderr, "\n%s\n%s\n", title_utf8 == NULL ? "piGui" : title_utf8,
          text_utf8 == NULL ? "" : text_utf8);
}

bool_t platform_open_url(const char* url) {
  pid_t pid;
  if (url == NULL || (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0)) {
    return FALSE;
  }
  pid = fork();
  if (pid == 0) {
#ifdef __APPLE__
    execlp("open", "open", url, (char*)NULL);
#else
    execlp("xdg-open", "xdg-open", url, (char*)NULL);
#endif
    _exit(127);
  }
  return (pid > 0) ? TRUE : FALSE;
}

/* “让文本更大”这种系统滑杆在 X11 上没有统一的地方：
 * GNOME 的 text-scaling-factor 在 dconf 里，KDE 把它直接合进 Xft.dpi。
 * 为了不跟 DPI 重算两遍，这里只认 GDK_DPI_SCALE（用户显式设了就算他要文本再大一圈）；
 * 其余情况就是 1.0，屏幕缩放已经走 platform_get_window_dpi() 了。 */
float platform_get_text_scale(void) {
  char* e = platform_get_env("GDK_DPI_SCALE");
  float v = 0.0f;
  if (e != NULL) {
    v = (float)atof(e);
    TKMEM_FREE(e);
  }
  if (v < 1.0f) v = 1.0f;
  if (v > 4.0f) v = 4.0f;
  return v;
}

/* 最大化：有 WM 时发 EWMH 的 _NET_WM_STATE（跟点“最大化”按钮同一条路），
 * 没 WM（Xvfb / 一些平铺 WM）就直接把窗口摆满整个屏。
 * 注：SDL/AWTK 会在 ConfigureNotify 里看到新尺寸，后面的布局重算跟着走。 */
bool_t platform_maximize_window(void) {
#ifdef AWTK_PLATFORM_HAVE_X11
  const x11_t* api = NULL;
  Display* dpy = x11_dpy(&api);
  Window win;
  int screen;
  if (api == NULL || dpy == NULL) return FALSE;
  if (api->x_InternAtom == NULL || api->x_MoveResizeWindow == NULL) return FALSE;
  win = x11_my_window(api, dpy);
  if (win == None) {
    /* 窗口还没建好 / 没 _NET_WM_PID：下轮定时器再试（maximize_timer 会重试） */
    return FALSE;
  }
  screen = api->x_DefaultScreen != NULL ? api->x_DefaultScreen(dpy) : 0;
  if (api->x_GetWindowProperty != NULL) {
    Atom supporting = api->x_InternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", 0);
    if (supporting != None) {
      unsigned char* data = NULL;
      unsigned long nitems = 0, bytes_after = 0;
      int fmt = 0;
      Atom actual = None;
      bool_t has_wm = FALSE;
      if (api->x_GetWindowProperty(dpy, api->x_DefaultRootWindow(dpy), supporting, 0, 1, 0,
                                   AnyPropertyType, &actual, &fmt, &nitems, &bytes_after,
                                   &data) == Success &&
          data != NULL && nitems > 0) {
        has_wm = TRUE;
      }
      x11_free(api, data);
      if (has_wm && api->x_SendEvent != NULL) {
        Atom wm_state = api->x_InternAtom(dpy, "_NET_WM_STATE", 0);
        Atom max_v = api->x_InternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", 0);
        Atom max_h = api->x_InternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", 0);
        if (wm_state != None && max_v != None && max_h != None) {
          XEvent ev;
          Window root = api->x_DefaultRootWindow(dpy);
          memset(&ev, 0, sizeof(ev));
          ev.type = ClientMessage;
          ev.xclient.window = win;
          ev.xclient.message_type = wm_state;
          ev.xclient.format = 32;
          ev.xclient.data.l[0] = 1; /* _NET_WM_STATE_ADD */
          ev.xclient.data.l[1] = (long)max_v;
          ev.xclient.data.l[2] = (long)max_h;
          ev.xclient.data.l[3] = 1; /* 来自程序，不是用户点按钮 */
          if (api->x_SendEvent(dpy, root, 0,
                             (SubstructureNotifyMask | SubstructureRedirectMask), &ev) != 0) {
            if (api->x_Sync != NULL) api->x_Sync(dpy, 0);
            log_debug("piGui: 最大化：发 EWMH _NET_WM_STATE 给 WM\n");
            return TRUE;
          }
        }
      }
    }
  }
  /* 没 WM（或 EWMH 发没生效）：直接把窗口摆满屏。 */
  {
    int w = api->x_DisplayWidth != NULL ? api->x_DisplayWidth(dpy, screen) : 0;
    int h = api->x_DisplayHeight != NULL ? api->x_DisplayHeight(dpy, screen) : 0;
    if (w <= 0 || h <= 0) return FALSE;
    log_debug("piGui: 最大化：没 WM（或 EWMH 没接），直接摆满 %dx%d\n", w, h);
    api->x_MoveResizeWindow(dpy, win, 0, 0, (unsigned int)w, (unsigned int)h);
    if (api->x_Sync != NULL) api->x_Sync(dpy, 0);
    return TRUE;
  }
#else  /*AWTK_PLATFORM_HAVE_X11*/
  return FALSE;
#endif /*AWTK_PLATFORM_HAVE_X11*/
}

/* 在独立子进程里运行外部选框工具（zenity / kdialog / osascript），读取 stdout。
 * 独立进程完全隔离地址空间，不会与 AWTK 导出的 HarfBuzz 符号撞库。
 * 等待期间按 30ms 非阻塞轮询并调用 SDL_PumpEvents 响应窗口管理器 _NET_WM_PING，
 * 避免 GNOME/Mutter 弹出「程序无响应」提示。 */
static bool_t posix_run_capture(const char* exe, char* const argv[], str_t* out) {
  int fd[2];
  pid_t pid;
  int st = 0;
  bool_t exited = FALSE;
  bool_t eof = FALSE;
  char buf[1024];
  void (*p_sdl_pump)(void) = NULL;
  if (exe == NULL || argv == NULL || out == NULL) return FALSE;
  if (pipe(fd) != 0) return FALSE;
  pid = fork();
  if (pid < 0) {
    close(fd[0]);
    close(fd[1]);
    return FALSE;
  }
  if (pid == 0) {
    int devnull = open("/dev/null", O_WRONLY);
    close(fd[0]);
    dup2(fd[1], STDOUT_FILENO);
    close(fd[1]);
    if (devnull >= 0) {
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    execv(exe, argv);
    _exit(127);
  }
  close(fd[1]);
  fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL, 0) | O_NONBLOCK);
  p_sdl_pump = (void (*)(void))dlsym(RTLD_DEFAULT, "SDL_PumpEvents");
  while (!eof || !exited) {
    if (p_sdl_pump != NULL) p_sdl_pump();
    if (!eof) {
      struct pollfd pfd;
      pfd.fd = fd[0];
      pfd.events = POLLIN | POLLHUP;
      pfd.revents = 0;
      if (poll(&pfd, 1, 30) > 0) {
        for (;;) {
          ssize_t n = read(fd[0], buf, sizeof(buf));
          if (n > 0) {
            str_append_with_len(out, buf, (uint32_t)n);
          } else if (n == 0) {
            eof = TRUE;
            break;
          } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            eof = TRUE;
            break;
          }
        }
      }
    } else {
      struct pollfd dummy;
      dummy.fd = -1;
      dummy.events = 0;
      poll(&dummy, 0, 30);
    }
    if (!exited) {
      pid_t r = waitpid(pid, &st, WNOHANG);
      if (r == pid || (r < 0 && errno != EINTR)) exited = TRUE;
    }
  }
  close(fd[0]);
  return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? TRUE : FALSE;
}

char* platform_pick_folder(const char* init_dir_utf8) {
  str_t out;
  char* res = NULL;
  bool_t ok = FALSE;
  str_init(&out, 256);
#ifdef __APPLE__
  {
    char* osa = platform_find_in_path("osascript");
    if (osa != NULL) {
      char* argv[] = {osa, (char*)"-e", (char*)"POSIX path of (choose folder)", NULL};
      ok = posix_run_capture(osa, argv, &out);
      TKMEM_FREE(osa);
    }
  }
#else
  {
    char* zen = platform_find_in_path("zenity");
    if (zen != NULL) {
      char* fn_arg = NULL;
      char* argv[8];
      int k = 0;
      argv[k++] = zen;
      argv[k++] = (char*)"--file-selection";
      argv[k++] = (char*)"--directory";
      argv[k++] = (char*)"--title";
      argv[k++] = (char*)"Choose a folder";
      if (init_dir_utf8 != NULL && init_dir_utf8[0] != '\0') {
        size_t len = strlen(init_dir_utf8);
        fn_arg = pstrdupf("--filename=%s%s", init_dir_utf8,
                          (len > 0 && init_dir_utf8[len - 1] == '/') ? "" : "/");
        if (fn_arg != NULL) argv[k++] = fn_arg;
      }
      argv[k] = NULL;
      ok = posix_run_capture(zen, argv, &out);
      TKMEM_FREE(fn_arg);
      TKMEM_FREE(zen);
    } else {
      char* kd = platform_find_in_path("kdialog");
      if (kd != NULL) {
        char* start = (init_dir_utf8 != NULL && init_dir_utf8[0] != '\0') ? tk_strdup(init_dir_utf8)
                                                                          : platform_get_home_dir();
        char* argv[] = {kd, (char*)"--getexistingdirectory",
                        start != NULL ? start : (char*)".", NULL};
        ok = posix_run_capture(kd, argv, &out);
        TKMEM_FREE(start);
        TKMEM_FREE(kd);
      } else {
        log_warn("piGui: 未找到 zenity 或 kdialog，无法弹出选文件夹框（可安装 zenity，或在命令行直接传入项目路径）\n");
      }
    }
  }
#endif
  if (ok && out.size > 0) {
    size_t len = out.size;
    const char* s = out.str;
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) len--;
    while (len > 1 && s[len - 1] == '/') len--;
    if (len > 0) res = tk_strndup(s, len);
  }
  str_reset(&out);
  return res;
}

bool_t platform_set_dpi_aware(void) {
  /* X11 服务端不会把窗口位图拉伸（“高分屏缩放”在 X11 上是工具链自己按 DPI 换算的），
   * 本程序自己按 platform_get_window_dpi() 换算字号，所以没什么要申报的，但结果算“成功”。 */
  return TRUE;
}

void platform_hide_console(void) {
}

float platform_get_window_dpi(void) {
  /* 真 DPI：查 X11（优先级见 x11_dpi_value）。查不到才退回 96（= 系统 100%），
     并且把“为什么退”写日志 —— 以前这里是直接写死 96，高分屏上字就特别小。 */
#ifdef AWTK_PLATFORM_HAVE_X11
  {
    static char s_src[48] = {0};
    static bool_t s_logged = FALSE;
    const char* src = NULL;
    float dpi = x11_dpi_value(&src);
    if (dpi > 0.0f) {
      if (!s_logged || src == NULL || strcmp(s_src, src) != 0) {
        snprintf(s_src, sizeof(s_src), "%s", src == NULL ? "?" : src);
        if (!s_logged) {
          log_info("piGui: 屏幕 DPI=%.1f（来路：%s）\n", (double)dpi, src == NULL ? "?" : src);
          s_logged = TRUE;
        }
      }
      return dpi;
    }
    if (!s_logged) {
      log_warn("piGui: 屏幕上查不到 DPI（没设 Xft.dpi、没 XSETTINGS、X 也没报物理尺寸），"
               "当 96 用\n");
      s_logged = TRUE;
    }
  }
#else  /*AWTK_PLATFORM_HAVE_X11*/
  static bool_t s_warned = FALSE;
  if (!s_warned) {
    log_warn("piGui: 这份二进制没编进 X11 支持（AWTK_PLATFORM_HAVE_X11 未定义）：DPI 当 96 用\n");
    s_warned = TRUE;
  }
#endif /*AWTK_PLATFORM_HAVE_X11*/
  return 96.0f;
}

float platform_get_window_dpi_scale(void) {
  float dpi = platform_get_window_dpi();
  return dpi > 0.0f ? (dpi / 96.0f) : 1.0f;
}

float platform_get_dpi_scale(void) {
  /* 布局缩放比例：跟 Windows 同口径（= 屏幕 DPI / 96，不足 1 当 1）。 */
  float dpi = platform_get_window_dpi();
  float s = (dpi > 0.0f) ? (dpi / 96.0f) : 1.0f;
  if (s < 1.0f) s = 1.0f;
  return s;
}

#endif /*_WIN32*/

/* ---------------------------------------------------------------- 剪贴板/文件选择框（文件） */

#ifdef _WIN32
int32_t platform_pick_files_windows(const char* init_dir, char*** out);

int32_t platform_pick_files_windows(const char* init_dir, char*** out) {
  return 0;
}
#endif

/* ---------------------------------------------------------------- 终止信号 / 内存 / 系统信息 / argv */

#ifndef _WIN32
static volatile sig_atomic_t s_platform_terminated = 0;

static void platform_on_term_signal(int sig) {
  s_platform_terminated = 1;
  log_warn("piGui: 收到信号 %d（终止信号）\n", sig);
}

bool_t platform_is_terminated(void) {
  return s_platform_terminated != 0 ? TRUE : FALSE;
}

void platform_install_term_handler(void) {
  signal(SIGTERM, platform_on_term_signal);
  signal(SIGINT, platform_on_term_signal);
}
#else
bool_t platform_is_terminated(void) {
  return FALSE;
}

void platform_install_term_handler(void) {
}
#endif

void platform_mem_probe(const char* tag) {
#ifdef _WIN32
  typedef struct {
    DWORD cb;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivateUsage;
  } pmc_t;
  typedef BOOL(WINAPI* mem_fn_t)(HANDLE, void*, DWORD);
  static mem_fn_t fn = NULL;
  static int probed = 0;
  pmc_t pmc;
  if (!platform_env_get_bool("PIGUI_MEM")) return;
  if (fn == NULL && !probed) {
    probed = 1;
    fn = (mem_fn_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
  }
  if (fn == NULL) return;
  memset(&pmc, 0, sizeof(pmc));
  pmc.cb = sizeof(pmc);
  if (fn(GetCurrentProcess(), &pmc, (DWORD)sizeof(pmc))) {
    log_warn("piGui: 内存[%s] 工作集=%lluMB 私有页=%lluMB\n", tag == NULL ? "?" : tag,
             (unsigned long long)(pmc.WorkingSetSize >> 20),
             (unsigned long long)(pmc.PrivateUsage >> 20));
  }
#else
  struct rusage ru;
  if (tag == NULL) tag = "?";
  if (!platform_env_get_bool("PIGUI_MEM")) return;
  if (getrusage(RUSAGE_SELF, &ru) == 0) {
    log_warn("piGui: 内存[%s] 峰值常驻=%ldMB\n", tag, (long)(ru.ru_maxrss >> 10));
  }
#endif
}

char** platform_get_utf8_argv(int* argc, char** argv) {
#ifdef _WIN32
  int n = 0;
  int i;
  wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &n);
  char** out;
  if (wargv == NULL || n <= 0) return argv;
  out = (char**)malloc(sizeof(char*) * (size_t)(n + 1));
  if (out == NULL) {
    LocalFree(wargv);
    return argv;
  }
  for (i = 0; i < n; i++) out[i] = plat_w_to_u8(wargv[i]);
  out[n] = NULL;
  LocalFree(wargv);
  if (argc != NULL) *argc = n;
  return out;
#else
  (void)argc;
  return argv;
#endif
}

char* platform_get_lib_file_name(const char* base) {
  if (base == NULL) return NULL;
#if defined(_WIN32)
  return pstrdupf("%s.dll", base);
#elif defined(__APPLE__)
  return pstrdupf("lib%s.dylib", base);
#else
  return pstrdupf("lib%s.so", base);
#endif
}

bool_t platform_get_time_parts(int64_t epoch_sec, bool_t local, int32_t* year, int32_t* month,
                               int32_t* day, int32_t* hour, int32_t* minute, int32_t* second) {
  time_t t = (time_t)epoch_sec;
  struct tm tm_val;
  bool_t ok = FALSE;
#if defined(_WIN32)
  memset(&tm_val, 0, sizeof(tm_val));
  if (local) {
    ok = localtime_s(&tm_val, &t) == 0 ? TRUE : FALSE;
  } else {
    ok = gmtime_s(&tm_val, &t) == 0 ? TRUE : FALSE;
  }
#else
  memset(&tm_val, 0, sizeof(tm_val));
  if (local) {
    ok = localtime_r(&t, &tm_val) != NULL ? TRUE : FALSE;
  } else {
    ok = gmtime_r(&t, &tm_val) != NULL ? TRUE : FALSE;
  }
#endif
  if (!ok) return FALSE;
  if (year != NULL) *year = 1900 + tm_val.tm_year;
  if (month != NULL) *month = tm_val.tm_mon + 1;
  if (day != NULL) *day = tm_val.tm_mday;
  if (hour != NULL) *hour = tm_val.tm_hour;
  if (minute != NULL) *minute = tm_val.tm_min;
  if (second != NULL) *second = tm_val.tm_sec;
  return TRUE;
}

uint64_t platform_get_epoch_ms(void) {
#ifdef _WIN32
  FILETIME ft;
  ULARGE_INTEGER ull;
  GetSystemTimeAsFileTime(&ft);
  ull.QuadPart = (((ULONGLONG)ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
  return (uint64_t)(ull.QuadPart / 10000ULL) - 11644473600000ULL;
#else
  struct timeval tv;
  if (gettimeofday(&tv, NULL) != 0) return 0;
  return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)tv.tv_usec / 1000ULL;
#endif
}

#if defined(_WIN32)
char** platform_pick_files(const char* init_dir_utf8, int32_t* count) {
  static wchar_t buf[16384];
  OPENFILENAMEW ofn;
  wchar_t dir[MAX_PATH * 2] = L"";
  wchar_t* w;
  const wchar_t* p;
  const wchar_t* first_end;
  char** list = NULL;
  int32_t n = 0;
  int32_t cap = 0;
  if (count != NULL) *count = 0;
  buf[0] = L'\0';
  if (init_dir_utf8 != NULL) {
    w = (wchar_t*)plat_u8_to_w(init_dir_utf8);
    if (w != NULL) {
      wcsncpy(dir, w, MAX_PATH * 2 - 1);
      dir[MAX_PATH * 2 - 1] = L'\0';
      TKMEM_FREE(w);
    }
  }
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = L"All Files\0*.*\0";
  ofn.lpstrFile = buf;
  ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
  ofn.lpstrInitialDir = dir[0] != L'\0' ? dir : NULL;
  ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
  if (!GetOpenFileNameW(&ofn)) return NULL;

  first_end = buf + wcslen(buf);
  if (first_end + 1 >= buf + (sizeof(buf) / sizeof(buf[0])) || first_end[1] == L'\0') {
    char* item = tk_utf8_dup_utf16(buf, -1);
    if (item != NULL) {
      list = (char**)TKMEM_REALLOC(list, sizeof(char*) * (size_t)(n + 1));
      if (list != NULL) list[n++] = item;
      else TKMEM_FREE(item);
    }
  } else {
    p = first_end + 1;
    while (*p != L'\0') {
      size_t dn = wcslen(buf);
      size_t fn = wcslen(p);
      size_t sep = (dn > 0 && buf[dn - 1] == L'\\') ? 0 : 1;
      wchar_t* full = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (dn + fn + sep + 2));
      if (full != NULL) {
        char* item;
        memcpy(full, buf, sizeof(wchar_t) * dn);
        if (sep) full[dn] = L'\\';
        memcpy(full + dn + sep, p, sizeof(wchar_t) * (fn + 1));
        item = tk_utf8_dup_utf16(full, -1);
        TKMEM_FREE(full);
        if (item != NULL) {
          char** nl = (char**)TKMEM_REALLOC(list, sizeof(char*) * (size_t)(n + 1));
          if (nl != NULL) {
            list = nl;
            list[n++] = item;
          } else {
            TKMEM_FREE(item);
          }
        }
      }
      p += fn + 1;
    }
  }
  if (count != NULL) *count = n;
  return list;
}
#else
static char** platform_split_lines(const char* text, int32_t* count) {
  char** list = NULL;
  int32_t n = 0;
  const char* p = text;
  if (count != NULL) *count = 0;
  if (text == NULL) return NULL;
  while (*p != '\0') {
    const char* nl = strchr(p, '\n');
    size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
    while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n')) len--;
    if (len > 0) {
      char* item = (char*)TKMEM_ALLOC(len + 1);
      if (item != NULL) {
        char** nl_arr;
        memcpy(item, p, len);
        item[len] = '\0';
        nl_arr = (char**)TKMEM_REALLOC(list, sizeof(char*) * (size_t)(n + 1));
        if (nl_arr != NULL) {
          list = nl_arr;
          list[n++] = item;
        } else {
          TKMEM_FREE(item);
        }
      }
    }
    if (nl == NULL) break;
    p = nl + 1;
  }
  if (count != NULL) *count = n;
  return list;
}

char** platform_pick_files(const char* init_dir_utf8, int32_t* count) {
  str_t out;
  bool_t ok = FALSE;
  int32_t code = -1;
  char** list = NULL;
  if (count != NULL) *count = 0;
  str_init(&out, 1024);
#if defined(__APPLE__)
  {
    char* osa = platform_find_in_path("osascript");
    if (osa != NULL) {
      char* argv[] = {osa, (char*)"-e", (char*)"POSIX path of (choose file)", NULL};
      ok = tk_process_run(NULL, argv, NULL, 0, &out, -1, &code) == RET_OK && code == 0;
      TKMEM_FREE(osa);
    }
  }
#else
  {
    char* zen = platform_find_in_path("zenity");
    if (zen != NULL) {
      char* fn_arg = NULL;
      char* argv[9];
      int k = 0;
      argv[k++] = zen;
      argv[k++] = (char*)"--file-selection";
      argv[k++] = (char*)"--multiple";
      argv[k++] = (char*)"--separator=\n";
      if (init_dir_utf8 != NULL && init_dir_utf8[0] != '\0') {
        size_t len = strlen(init_dir_utf8);
        fn_arg = (char*)TKMEM_ALLOC(len + 32);
        if (fn_arg != NULL) {
          tk_snprintf(fn_arg, len + 32, "--filename=%s%s", init_dir_utf8,
                      (len > 0 && init_dir_utf8[len - 1] == '/') ? "" : "/");
          argv[k++] = fn_arg;
        }
      }
      argv[k] = NULL;
      ok = tk_process_run(NULL, argv, NULL, 0, &out, -1, &code) == RET_OK && code == 0;
      TKMEM_FREE(fn_arg);
      TKMEM_FREE(zen);
    } else {
      char* kd = platform_find_in_path("kdialog");
      if (kd != NULL) {
        char* start = (init_dir_utf8 != NULL && init_dir_utf8[0] != '\0')
                          ? tk_strdup(init_dir_utf8)
                          : platform_get_home_dir();
        char* argv[] = {kd, (char*)"--getopenfilename", start != NULL ? start : (char*)".",
                        (char*)"--multiple", (char*)"--separate-output", NULL};
        ok = tk_process_run(NULL, argv, NULL, 0, &out, -1, &code) == RET_OK && code == 0;
        TKMEM_FREE(start);
        TKMEM_FREE(kd);
      } else {
        log_warn("platform: 未找到 zenity 或 kdialog，无法弹出选文件框（可安装 zenity）\n");
      }
    }
  }
#endif
  if (ok && out.size > 0) {
    list = platform_split_lines(out.str, count);
  }
  str_reset(&out);
  return list;
}
#endif

char** platform_create_child_env(const char* path_prefix) {
  char** out = NULL;
  int32_t n = 0;
  int32_t cap = 0;
  bool_t has_path = FALSE;
#if defined(_WIN32)
  wchar_t* raw = GetEnvironmentStringsW();
  const wchar_t* p = raw;
  if (raw == NULL) return NULL;
  while (*p != L'\0') {
    const wchar_t* entry = p;
    size_t entry_len = wcslen(entry);
    p += entry_len + 1;
    if (entry_len == 0) continue;
    if (entry[0] == L'=') continue;
    if (entry_len >= 3 && entry[0] == L'P' && entry[1] == L'I' && entry[2] == L'_') continue;
    if (entry_len >= 5 && entry[4] == L'=' &&
        (entry[0] == L'P' || entry[0] == L'p') && (entry[1] == L'A' || entry[1] == L'a') &&
        (entry[2] == L'T' || entry[2] == L't') && (entry[3] == L'H' || entry[3] == L'h')) {
      char* val = plat_w_to_u8(entry + 5);
      char* item = NULL;
      has_path = TRUE;
      if (path_prefix != NULL && path_prefix[0] != '\0') {
        item = pstrdupf("PATH=%s;%s", path_prefix, val == NULL ? "" : val);
      } else {
        item = pstrdupf("PATH=%s", val == NULL ? "" : val);
      }
      TKMEM_FREE(val);
      if (item != NULL) {
        if (n + 1 >= cap) {
          int32_t ncap = cap == 0 ? 64 : cap * 2;
          char** nl = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)ncap);
          if (nl != NULL) { out = nl; cap = ncap; }
        }
        if (n + 1 < cap) out[n++] = item; else TKMEM_FREE(item);
      }
      continue;
    }
    {
      char* item = plat_w_to_u8(entry);
      if (item != NULL) {
        if (n + 1 >= cap) {
          int32_t ncap = cap == 0 ? 64 : cap * 2;
          char** nl = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)ncap);
          if (nl != NULL) { out = nl; cap = ncap; }
        }
        if (n + 1 < cap) out[n++] = item; else TKMEM_FREE(item);
      }
    }
  }
  FreeEnvironmentStringsW(raw);
  if (!has_path) {
    char* item = (path_prefix != NULL && path_prefix[0] != '\0')
                     ? pstrdupf("PATH=%s;", path_prefix)
                     : pstrdupf("PATH=");
    if (item != NULL) {
      if (n + 1 >= cap) {
        int32_t ncap = cap == 0 ? 64 : cap * 2;
        char** nl = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)ncap);
        if (nl != NULL) { out = nl; cap = ncap; }
      }
      if (n + 1 < cap) out[n++] = item; else TKMEM_FREE(item);
    }
  }
#else
  extern char** environ;
  char** p;
  for (p = environ; p != NULL && *p != NULL; p++) {
    const char* e = *p;
    char* item = NULL;
    if (e[0] == '\0') continue;
    if (e[0] == 'P' && e[1] == 'I' && e[2] == '_') continue;
    if (strncmp(e, "PATH=", 5) == 0) {
      has_path = TRUE;
      if (path_prefix != NULL && path_prefix[0] != '\0') {
        item = pstrdupf("PATH=%s:%s", path_prefix, e + 5);
      } else {
        item = pstrdupf("PATH=%s", e + 5);
      }
    } else {
      item = pstrdupf("%s", e);
    }
    if (item != NULL) {
      if (n + 1 >= cap) {
        int32_t ncap = cap == 0 ? 64 : cap * 2;
        char** nl = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)ncap);
        if (nl != NULL) { out = nl; cap = ncap; }
      }
      if (n + 1 < cap) out[n++] = item; else TKMEM_FREE(item);
    }
  }
  if (!has_path) {
    char* item = (path_prefix != NULL && path_prefix[0] != '\0')
                     ? pstrdupf("PATH=%s:/usr/local/bin:/usr/bin:/bin", path_prefix)
                     : pstrdupf("PATH=/usr/local/bin:/usr/bin:/bin");
    if (item != NULL) {
      if (n + 1 >= cap) {
        int32_t ncap = cap == 0 ? 64 : cap * 2;
        char** nl = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)ncap);
        if (nl != NULL) { out = nl; cap = ncap; }
      }
      if (n + 1 < cap) out[n++] = item; else TKMEM_FREE(item);
    }
  }
#endif
  if (out == NULL) return NULL;
  {
    char** final_env = (char**)TKMEM_REALLOC(out, sizeof(char*) * (size_t)(n + 1));
    if (final_env != NULL) out = final_env;
    out[n] = NULL;
  }
  return out;
}

void platform_free_env(char** env) {
  int32_t i;
  if (env == NULL) return;
  for (i = 0; env[i] != NULL; i++) TKMEM_FREE(env[i]);
  TKMEM_FREE(env);
}

char* platform_get_program_files_dir(void) {
#if defined(_WIN32)
  char* pf = platform_get_env("ProgramFiles");
  if (pf != NULL && pf[0] != '\0') return pf;
  TKMEM_FREE(pf);
  return tk_strdup("C:\\Program Files");
#else
  return NULL;
#endif
}

int32_t platform_get_fixed_drives(char* letters, int32_t cap) {
#if defined(_WIN32)
  DWORD mask = GetLogicalDrives();
  int32_t n = 0;
  int i;
  if (letters == NULL || cap <= 0) return 0;
  for (i = 0; i < 26 && n < cap; i++) {
    char root[4];
    if ((mask & (1u << i)) == 0) continue;
    root[0] = (char)('A' + i);
    root[1] = ':';
    root[2] = '\\';
    root[3] = '\0';
    if (GetDriveTypeA(root) != DRIVE_FIXED) continue;
    letters[n++] = root[0];
  }
  return n;
#else
  (void)letters;
  (void)cap;
  return 0;
#endif
}

uint64_t platform_get_free_space(const char* path) {
#if defined(_WIN32)
  ULARGE_INTEGER free_bytes;
  wchar_t* w;
  BOOL ok;
  free_bytes.QuadPart = 0;
  if (path == NULL || path[0] == '\0') return 0;
  w = (wchar_t*)plat_u8_to_w(path);
  if (w == NULL) return 0;
  ok = GetDiskFreeSpaceExW(w, &free_bytes, NULL, NULL);
  TKMEM_FREE(w);
  return ok ? (uint64_t)free_bytes.QuadPart : 0;
#else
  struct statvfs st;
  if (path == NULL || path[0] == '\0') return 0;
  if (statvfs(path, &st) != 0) return 0;
  return (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
#endif
}

bool_t platform_open_terminal(const char* cwd, char* const* argv, char* const* env) {
  if (argv == NULL || argv[0] == NULL) return FALSE;
#if defined(_WIN32)
  char* ps = platform_find_in_path("pwsh");
  if (ps == NULL) ps = platform_find_in_path("powershell");
  {
    char* wt = platform_find_in_path("wt");
    char* cmd = NULL;
    wchar_t* w_exe = NULL;
    wchar_t* w_cmd = NULL;
    wchar_t* w_cwd = NULL;
    wchar_t* w_env = NULL;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi_info;
    DWORD flags = 0;
    bool_t ok = FALSE;
    int32_t i;
    str_t body;
    str_init(&body, 256);
    if (ps != NULL) {
      /* 在 PowerShell 里执行 argv[0]，argv[1..] 作为参数；ps 只是承载窗口的 shell。 */
      str_append(&body, "& '");
      {
        const char* p = argv[0];
        while (*p != '\0') {
          if (*p == '\'') str_append(&body, "''");
          else str_append_char(&body, *p);
          p++;
        }
      }
      str_append_char(&body, '\'');
      for (i = 1; argv[i] != NULL; i++) {
        str_append(&body, " '");
        /* 单引号在 PowerShell 里用两个单引号转义 */
        {
          const char* p = argv[i];
          while (*p != '\0') {
            if (*p == '\'') str_append(&body, "''");
            else str_append_char(&body, *p);
            p++;
          }
        }
        str_append_char(&body, '\'');
      }
      if (wt != NULL) {
        if (cwd != NULL && cwd[0] != '\0') {
          cmd = pstrdupf("\"%s\" -d \"%s\" \"%s\" -NoExit -Command \"%s\"", wt, cwd, ps,
                         body.str);
        } else {
          cmd = pstrdupf("\"%s\" \"%s\" -NoExit -Command \"%s\"", wt, ps, body.str);
        }
        w_exe = (wchar_t*)plat_u8_to_w(wt);
        flags = 0;
      } else {
        cmd = pstrdupf("\"%s\" -NoExit -Command \"%s\"", ps, body.str);
        w_exe = (wchar_t*)plat_u8_to_w(ps);
        flags = CREATE_NEW_CONSOLE;
      }
      TKMEM_FREE(wt);
      TKMEM_FREE(ps);
    } else {
      char* comspec = platform_get_env("ComSpec");
      const char* ce = (comspec != NULL && comspec[0] != '\0') ? comspec
                                                              : "C:\\Windows\\System32\\cmd.exe";
      str_t inner;
      str_init(&inner, 256);
      for (i = 0; argv[i] != NULL; i++) {
        if (i > 0) str_append_char(&inner, ' ');
        str_append_char(&inner, '"');
        str_append(&inner, argv[i]);
        str_append_char(&inner, '"');
      }
      cmd = pstrdupf("\"%s\" /s /k \"%s\"", ce, inner.str);
      str_reset(&inner);
      w_exe = (wchar_t*)plat_u8_to_w(ce);
      flags = CREATE_NEW_CONSOLE;
      TKMEM_FREE(comspec);
      TKMEM_FREE(wt);
    }
    str_reset(&body);
    if (w_exe != NULL && cmd != NULL) {
      w_cmd = (wchar_t*)plat_u8_to_w(cmd);
      if (cwd != NULL && cwd[0] != '\0') w_cwd = (wchar_t*)plat_u8_to_w(cwd);
      if (env != NULL) {
        w_env = platform_build_env_block_w(env);
        if (w_env != NULL) flags |= CREATE_UNICODE_ENVIRONMENT;
      }
      memset(&si, 0, sizeof(si));
      si.cb = sizeof(si);
      memset(&pi_info, 0, sizeof(pi_info));
      if (w_cmd != NULL &&
          CreateProcessW(w_exe, w_cmd, NULL, NULL, FALSE, flags, w_env, w_cwd, &si, &pi_info)) {
        CloseHandle(pi_info.hThread);
        CloseHandle(pi_info.hProcess);
        ok = TRUE;
      }
      TKMEM_FREE(w_env);
      TKMEM_FREE(w_cwd);
      TKMEM_FREE(w_cmd);
    }
    TKMEM_FREE(w_exe);
    TKMEM_FREE(cmd);
    return ok;
  }
#elif defined(__APPLE__)
  {
    /* osascript 打开 Terminal 并运行命令 */
    str_t shcmd;
    str_t osa;
    char** envp = NULL;
    int32_t i;
    int32_t code = -1;
    str_init(&shcmd, 256);
    for (i = 0; argv[i] != NULL; i++) {
      if (i > 0) str_append_char(&shcmd, ' ');
      str_append_char(&shcmd, '\'');
      {
        const char* p = argv[i];
        while (*p != '\0') {
          if (*p == '\'') str_append(&shcmd, "'\\''");
          else str_append_char(&shcmd, *p);
          p++;
        }
      }
      str_append_char(&shcmd, '\'');
    }
    if (cwd != NULL && cwd[0] != '\0') {
      str_t tmp;
      str_init(&tmp, 256);
      str_append(&tmp, "cd '");
      str_append(&tmp, cwd);
      str_append(&tmp, "' && ");
      str_append(&tmp, shcmd.str);
      str_reset(&shcmd);
      str_init(&shcmd, 256);
      str_append(&shcmd, tmp.str);
      str_reset(&tmp);
    }
    str_init(&osa, 256);
    str_append(&osa, "tell application \"Terminal\" to do script \"");
    {
      const char* p = shcmd.str;
      while (p != NULL && *p != '\0') {
        if (*p == '"' || *p == '\\') str_append_char(&osa, '\\');
        str_append_char(&osa, *p);
        p++;
      }
    }
    str_append(&osa, "\"\ntell application \"Terminal\" to activate");
    envp = (char**)env;
    if (envp == NULL) envp = platform_create_child_env(NULL);
    {
      char* osa_args[] = {(char*)"osascript", (char*)"-e", osa.str, NULL};
      bool_t ok = tk_process_run(NULL, osa_args, NULL, 0, NULL, -1, &code) == RET_OK && code == 0;
      if (env == NULL) platform_free_env(envp);
      str_reset(&osa);
      str_reset(&shcmd);
      return ok;
    }
  }
#else
  {
    static const char* const terms[] = {"x-terminal-emulator", "gnome-terminal", "konsole",
                                        "xterm", NULL};
    int32_t t;
    char** envp = (char**)env;
    bool_t owns_env = FALSE;
    if (envp == NULL) {
      envp = platform_create_child_env(NULL);
      owns_env = TRUE;
    }
    for (t = 0; terms[t] != NULL; t++) {
      char* exe = platform_find_in_path(terms[t]);
      char* launch[24];
      int32_t n = 0;
      int32_t i;
      bool_t ok = FALSE;
      pid_t pid;
      if (exe == NULL) continue;
      launch[n++] = exe;
      launch[n++] = tk_str_eq(terms[t], "gnome-terminal") ? (char*)"--" : (char*)"-e";
      for (i = 0; argv[i] != NULL && n < 23; i++) launch[n++] = argv[i];
      launch[n] = NULL;
      pid = fork();
      if (pid == 0) {
        pid_t pid2;
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
          dup2(fd, STDIN_FILENO);
          dup2(fd, STDOUT_FILENO);
          dup2(fd, STDERR_FILENO);
          if (fd > 2) close(fd);
        }
        setsid();
        pid2 = fork();
        if (pid2 != 0) _exit(0);
        if (cwd != NULL && cwd[0] != '\0' && chdir(cwd) != 0) _exit(127);
        if (envp != NULL) environ = envp;
        execvp(launch[0], launch);
        _exit(127);
      } else if (pid > 0) {
        int st = 0;
        waitpid(pid, &st, 0);
        ok = TRUE;
      }
      TKMEM_FREE(exe);
      if (ok) break;
    }
    if (owns_env) platform_free_env(envp);
    return t < 4 ? TRUE : FALSE;
  }
#endif
}

const char* platform_get_system_lang(void) {
#if defined(_WIN32)
  const WORD prim = PRIMARYLANGID(GetUserDefaultUILanguage());
  switch (prim) {
    case LANG_CHINESE:
      return "zh";
    case LANG_JAPANESE:
      return "ja";
    case LANG_KOREAN:
      return "ko";
    case LANG_GERMAN:
      return "de";
    case LANG_FRENCH:
      return "fr";
    case LANG_SPANISH:
      return "es";
    case LANG_RUSSIAN:
      return "ru";
    case 0x2a /* LANG_VIETNAMESE */:
      return "vi";
    default:
      break;
  }
#else
  {
    const char* v = getenv("LC_ALL");
    char code[8];
    int32_t i = 0;
    if (v == NULL || v[0] == '\0') v = getenv("LC_MESSAGES");
    if (v == NULL || v[0] == '\0') v = getenv("LANG");
    if (v != NULL && v[0] != '\0') {
      while (v[i] != '\0' && i < (int32_t)sizeof(code) - 1 && v[i] != '.' && v[i] != '_' &&
             v[i] != '@' && v[i] != '-') {
        code[i] = v[i];
        i++;
      }
      code[i] = '\0';
      if (i == 2) {
        if (tk_str_eq(code, "zh")) return "zh";
        if (tk_str_eq(code, "ja")) return "ja";
        if (tk_str_eq(code, "ko")) return "ko";
        if (tk_str_eq(code, "de")) return "de";
        if (tk_str_eq(code, "fr")) return "fr";
        if (tk_str_eq(code, "es")) return "es";
        if (tk_str_eq(code, "ru")) return "ru";
        if (tk_str_eq(code, "vi")) return "vi";
      }
    }
  }
#endif
  return "en";
}

uint32_t platform_wchar_next_cp(const wchar_t* str, uint32_t len, uint32_t i, uint32_t* used) {
  *used = 1;
#if defined(_WIN32)
  {
    uint32_t c = (uint32_t)(uint16_t)str[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
      uint32_t d = (uint32_t)(uint16_t)str[i + 1];
      if (d >= 0xDC00 && d <= 0xDFFF) {
        c = 0x10000 + (((c - 0xD800) << 10) | (d - 0xDC00));
        *used = 2;
      }
    }
    return c;
  }
#else
  (void)len;
  return (uint32_t)str[i];
#endif
}

char** platform_get_font_dirs(int32_t* count) {
  const char* dirs[8];
  char* local[2] = {NULL, NULL};
  char** out = NULL;
  int32_t n = 0;
  int32_t i = 0;
  if (count != NULL) *count = 0;
#if defined(_WIN32)
  dirs[n++] = "C:/Windows/Fonts";
  {
    char* env = platform_get_env("LOCALAPPDATA");
    if (env != NULL && env[0] != '\0') {
      char buf[1024];
      tk_snprintf(buf, sizeof(buf), "%s/Microsoft/Windows/Fonts", env);
      local[0] = tk_strdup(buf);
      if (local[0] != NULL) dirs[n++] = local[0];
    }
    TKMEM_FREE(env);
  }
#elif defined(__APPLE__)
  {
    char* home = platform_get_env("HOME");
    dirs[n++] = "/System/Library/Fonts";
    dirs[n++] = "/System/Library/Fonts/Supplemental";
    dirs[n++] = "/Library/Fonts";
    if (home != NULL && home[0] != '\0') {
      char buf[1024];
      tk_snprintf(buf, sizeof(buf), "%s/Library/Fonts", home);
      local[0] = tk_strdup(buf);
      if (local[0] != NULL) dirs[n++] = local[0];
    }
    TKMEM_FREE(home);
  }
#else
  {
    char* home = platform_get_env("HOME");
    dirs[n++] = "/usr/share/fonts";
    dirs[n++] = "/usr/local/share/fonts";
    if (home != NULL && home[0] != '\0') {
      char buf[1024];
      tk_snprintf(buf, sizeof(buf), "%s/.local/share/fonts", home);
      local[0] = tk_strdup(buf);
      if (local[0] != NULL) dirs[n++] = local[0];
    }
    TKMEM_FREE(home);
  }
#endif
  if (n > 0) {
    out = (char**)TKMEM_ZALLOCN(char*, n);
    if (out != NULL) {
      for (i = 0; i < n; i++) out[i] = tk_strdup(dirs[i]);
      if (count != NULL) *count = n;
    }
  }
  TKMEM_FREE(local[0]);
  TKMEM_FREE(local[1]);
  return out;
}

char* platform_get_system_info(void) {
#ifdef _WIN32
  HMODULE nt = GetModuleHandleA("ntdll.dll");
  typedef LONG(WINAPI* fn_rtl)(OSVERSIONINFOEXW*);
  fn_rtl p = nt == NULL ? NULL : (fn_rtl)GetProcAddress(nt, "RtlGetVersion");
  OSVERSIONINFOEXW v;
  SYSTEM_INFO si;
  memset(&v, 0, sizeof(v));
  v.dwOSVersionInfoSize = sizeof(v);
  memset(&si, 0, sizeof(si));
  GetSystemInfo(&si);
  if (p != NULL && p(&v) == 0) {
    return pstrdupf("系统 Windows %lu.%lu 构建 %lu（%d 位程序），CPU %d 个逻辑处理器",
                    (unsigned long)v.dwMajorVersion, (unsigned long)v.dwMinorVersion,
                    (unsigned long)v.dwBuildNumber, (int)(sizeof(void*) * 8),
                    (int)si.dwNumberOfProcessors);
  }
  return pstrdupf("系统版本读不出来，CPU %d 个逻辑处理器", (int)si.dwNumberOfProcessors);
#else
  return NULL;
#endif
}


/* ---------------------------------------------------------------- 安装计划（Node.js / pi） */

platform_install_result_t platform_nodejs_install_plan(char* out_dir, int32_t cap,
                                                       bool_t* out_drive_low, double* out_free_gb,
                                                       char** out_tool, char** out_meta,
                                                       char** out_command) {
  if (out_dir != NULL && cap > 0) out_dir[0] = '\0';
  if (out_drive_low != NULL) *out_drive_low = FALSE;
  if (out_free_gb != NULL) *out_free_gb = 0.0;
  if (out_tool != NULL) *out_tool = NULL;
  if (out_meta != NULL) *out_meta = NULL;
  if (out_command != NULL) *out_command = NULL;

#if defined(_WIN32)
  {
    const uint64_t kMinC = (uint64_t)4096 * 1024 * 1024;
    const uint64_t kMinAlt = (uint64_t)512 * 1024 * 1024;
    char* pf = platform_get_program_files_dir();
    char* winget = platform_find_in_path("winget");
    uint64_t c_free = platform_get_free_space("C:\\");
    double c_gb = (double)c_free / (1024.0 * 1024.0 * 1024.0);
    char dir[256] = "";
    bool_t drive_low = FALSE;

    if (out_free_gb != NULL) *out_free_gb = c_gb;
    if (c_free < kMinC) {
      char letters[32];
      int32_t n = platform_get_fixed_drives(letters, sizeof(letters));
      int32_t i;
      char best = 0;
      uint64_t best_free = 0;
      for (i = 0; i < n; i++) {
        char root[4];
        uint64_t fb;
        if (letters[i] >= 'A' && letters[i] <= 'C') continue;
        root[0] = letters[i];
        root[1] = ':';
        root[2] = '\\';
        root[3] = '\0';
        fb = platform_get_free_space(root);
        if (fb >= kMinAlt && fb > best_free) {
          best_free = fb;
          best = letters[i];
        }
      }
      if (best != 0) {
        tk_snprintf(dir, sizeof(dir), "%c:\\nodejs", best);
        drive_low = TRUE;
      }
    }
    if (dir[0] == '\0') {
      if (pf != NULL) {
        tk_snprintf(dir, sizeof(dir), "%s\\nodejs", pf);
      } else {
        tk_snprintf(dir, sizeof(dir), "C:\\Program Files\\nodejs");
      }
    }
    if (out_dir != NULL && cap > 0) tk_snprintf(out_dir, cap, "%s", dir);
    if (out_drive_low != NULL) *out_drive_low = drive_low;
    TKMEM_FREE(pf);

    if (winget == NULL) {
      platform_open_url("https://nodejs.org/");
      return PLATFORM_INSTALL_NO_WINGET;
    }
    if (out_tool != NULL) *out_tool = tk_strdup("winget");
    if (out_meta != NULL) {
      *out_meta = drive_low ? pstrdupf("install -e --id OpenJS.NodeJS.LTS --location \"%s\"", dir)
                            : tk_strdup("install -e --id OpenJS.NodeJS.LTS");
    }
    if (out_command != NULL) {
      *out_command =
          drive_low
              ? pstrdupf("\"%s\" install -e --id OpenJS.NodeJS.LTS --location \"%s\" "
                         "--accept-source-agreements --accept-package-agreements",
                         winget, dir)
              : pstrdupf("\"%s\" install -e --id OpenJS.NodeJS.LTS --accept-source-agreements "
                         "--accept-package-agreements",
                         winget);
    }
    TKMEM_FREE(winget);
    return PLATFORM_INSTALL_OK;
  }
#elif defined(__APPLE__)
  {
    char* brew = platform_find_in_path("brew");
    if (brew == NULL) {
      platform_open_url("https://nodejs.org/");
      return PLATFORM_INSTALL_NO_BREW;
    }
    if (out_tool != NULL) *out_tool = tk_strdup("brew");
    if (out_meta != NULL) *out_meta = tk_strdup("install node");
    if (out_command != NULL) *out_command = pstrdupf("\"%s\" install node", brew);
    TKMEM_FREE(brew);
    return PLATFORM_INSTALL_OK;
  }
#else
  return PLATFORM_INSTALL_UNSUPPORTED;
#endif
}

char* platform_build_pi_install_command(void) {
#if defined(_WIN32)
  char* ps = platform_find_in_path("pwsh");
  char* cmd = NULL;
  if (ps == NULL) ps = platform_find_in_path("powershell");
  if (ps == NULL) ps = tk_strdup("powershell");
  cmd = pstrdupf("\"%s\" -NoProfile -ExecutionPolicy Bypass -Command "
                 "\"irm https://pi.dev/install.ps1 | iex\"",
                 ps);
  TKMEM_FREE(ps);
  return cmd;
#else
  return tk_strdup("curl -fsSL https://pi.dev/install.sh | sh");
#endif
}
