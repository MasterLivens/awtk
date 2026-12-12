/**
 * @file awtk_backend.c
 * @brief 渲染后端插件的加载：挑一个后端 DLL，校验 ABI，交给 native window 用。
 *
 * 见 awtk_backend.h 的设计说明。这里只负责"挑 + 加载 + 校验"，
 * 加载成功后不卸载（LCD / vgcanvas 的实例都在那个模块里）。
 */
#include "base/awtk_backend.h"
#include "base/lcd.h"
#include "base/native_window.h"
#include "base/vgcanvas.h"
#include "tkc/fs.h"
#include "tkc/log.h"
#include "tkc/mem.h"
#include "tkc/path.h"
#include "tkc/platform.h"
#include "tkc/utils.h"

#ifdef WIN32
#include <windows.h>
#endif /*WIN32*/

#include <stdarg.h>

#define AWTK_BE_NAME_MAX 128
#define AWTK_BE_ERR_MAX 320

#define GL_PROBE_VENDOR 0x1F00
#define GL_PROBE_RENDERER 0x1F01
#define GL_PROBE_VERSION 0x1F02

#ifdef WIN32
/* 这六个是 Win32 API 的函数指针：少了 WINAPI(__stdcall) 在 32 位下调用约定不对，
   参数压栈方和被调方不一致，栈直接错位（64 位只有一种调用约定所以看不出来）。 */
typedef int(WINAPI* fn_choosePixelFormat_t)(void* dc, void* pfd);
typedef bool_t(WINAPI* fn_setPixelFormat_t)(void* dc, int fmt, void* pfd);
typedef const char*(WINAPI* fn_glGetString_t)(uint32_t name);
typedef void*(WINAPI* fn_wglCreateContext_t)(void* dc);
typedef bool_t(WINAPI* fn_wglMakeCurrent_t)(void* dc, void* rc);
typedef bool_t(WINAPI* fn_wglDeleteContext_t)(void* rc);

/* tkc 没有对外用的 utf8 -> utf16 口子，自己写一个够用的。 */
static bool_t be_u8_to_w(const char* s, wchar_t* w, int32_t cap) {
  int32_t n = 0;
  if (s == NULL || w == NULL || cap <= 0) {
    return FALSE;
  }
  w[0] = L'\0';
  n = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap);
  return n > 0;
}

/* 宽字符 -> utf8：只为报错/日志用，不参与路径。 */
static void be_w_to_u8(const wchar_t* w, char* s, int32_t cap) {
  if (s == NULL || cap <= 0) {
    return;
  }
  s[0] = '\0';
  if (w == NULL) {
    return;
  }
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s, cap, NULL, NULL);
  s[cap - 1] = '\0';
}

/* 只有绝对路径才能用 LOAD_WITH_ALTERED_SEARCH_PATH：像 sub\gl3.dll 这种带反斜杠
   但是相对的路径，传那个标志会被当绝对路径处理。 */
static bool_t be_is_abs_path(const wchar_t* p) {
  if (p == NULL || p[0] == L'\0') {
    return FALSE;
  }
  if (p[0] == L'\\' || p[0] == L'/') {
    return TRUE;
  }
  return (p[1] == L':' && (p[2] == L'\\' || p[2] == L'/'));
}
#endif /*WIN32*/


static const awtk_backend_t* s_backend = NULL;

#ifdef AWTK_WITH_BACKEND_PLUGINS
/* 核心里编着 lcd_mem_*.c（.def 导出了它们），它要往帧缓存上画，所以要调 vgcanvas_create；
   但真正的 vgcanvas_create 在后端 dll 里，这里转交一下。GPU 后端没有这种东西 -> NULL。 */
vgcanvas_t* vgcanvas_create(uint32_t w, uint32_t h, uint32_t stride, bitmap_format_t format,
                            void* fbdata) {
  const awtk_backend_t* be = s_backend;

  if (be != NULL && be->create_vgcanvas != NULL) {
    return be->create_vgcanvas(w, h, stride, format, fbdata);
  }
  log_warn("awtk: 当前渲染后端不提供画在帧缓存上的 vgcanvas\n");
  return NULL;
}
#endif /*AWTK_WITH_BACKEND_PLUGINS*/
static void* s_backend_module = NULL;
static char s_backend_name[AWTK_BE_NAME_MAX] = { 0 };
static char s_error[AWTK_BE_ERR_MAX] = { 0 };

const awtk_backend_t* awtk_backend_current(void) {
  return s_backend;
}

const char* awtk_backend_error(void) {
  return s_error;
}

static void be_set_error(const char* fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(s_error, sizeof(s_error), fmt, ap);
  va_end(ap);
  log_warn("awtk: %s\n", s_error);
}

#ifdef WIN32
/* 本核心 DLL 所在目录（后端 DLL 默认放这儿）。 */
static bool_t be_own_dir(wchar_t* out, int32_t cap) {
  HMODULE mod = NULL;
  wchar_t buf[MAX_PATH * 2];
  wchar_t* slash = NULL;

  if (out == NULL || cap <= 0) {
    return FALSE;
  }
  out[0] = L'\0';
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)&s_backend, &mod) ||
      mod == NULL) {
    return FALSE;
  }
  {
    DWORD len = GetModuleFileNameW(mod, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    /* 0 = 失败；等于缓冲长 = 被截断（截断的目录拼出来的后端路径是错的）。 */
    if (len == 0 || len >= (DWORD)(sizeof(buf) / sizeof(buf[0]))) {
      return FALSE;
    }
  }
  slash = wcsrchr(buf, L'\\');
  if (slash == NULL) {
    return FALSE;
  }
  *slash = L'\0';
  wcsncpy(out, buf, (size_t)(cap - 1));
  out[cap - 1] = L'\0';
  return TRUE;
}

static void* be_load_module(const wchar_t* path) {
  /* 绝对路径时让被加载 dll 的依赖先从它自己那个目录找（插件旁边放什么都行），
     同目录的 awtk.dll 已经加载过了，拿到的是同一个模块（字体/堆只有一份）。
     相对路径不能带 LOAD_WITH_ALTERED_SEARCH_PATH（那个标志要求绝对路径）。 */
  DWORD flag = be_is_abs_path(path) ? LOAD_WITH_ALTERED_SEARCH_PATH : 0;
  return (void*)LoadLibraryExW(path, NULL, flag);
}

static const void* be_get_symbol(void* mod, const char* name) {
  return (const void*)GetProcAddress((HMODULE)mod, name);
}

/* 不建 AWTK 窗口探一次 OpenGL：没有可用 OpenGL 时（没显卡驱动 / 远程桌面 / 虚拟机），
   GL 后端就不该被选中 —— 否则 AWTK 会在自己的渲染器里调一个 NULL 的 GL3 函数指针崩掉。 */
bool_t awtk_backend_gl_probe(int32_t* major, int32_t* minor, char* out, int32_t cap) {
  HMODULE gl = NULL;
  HMODULE gdi = NULL;
  WNDCLASSEXA wc;
  ATOM atom = 0;
  HWND hwnd = NULL;
  HDC dc = NULL;
  HGLRC rc = NULL;
  PIXELFORMATDESCRIPTOR pfd;
  /* glGetString 返回的串属于那个上下文：上下文一删、DLL 一卸载就成野指针，
     必须在上下文还是 current 的时候就拷出来。 */
  char ver[128];
  char rend[128];
  char vend[128];
  int32_t vmaj = 0;
  int32_t vmin = 0;

  ver[0] = '\0';
  rend[0] = '\0';
  vend[0] = '\0';
  if (major != NULL) *major = 0;
  if (minor != NULL) *minor = 0;
  if (out != NULL && cap > 0) out[0] = '\0';

  /* 先让系统去 System32 找 opengl32.dll，免得当前目录 / PATH 上的假 dll 被劫持。 */
  gl = LoadLibraryExW(L"opengl32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (gl == NULL) {
    gl = LoadLibraryW(L"opengl32.dll");
  }
  gdi = LoadLibraryW(L"gdi32.dll");
  if (gl == NULL || gdi == NULL) {
    if (gl != NULL) FreeLibrary(gl);
    if (gdi != NULL) FreeLibrary(gdi);
    return FALSE;
  }

  memset(&wc, 0, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.style = CS_OWNDC;
  wc.lpfnWndProc = DefWindowProcA;
  wc.hInstance = GetModuleHandleA(NULL);
  wc.lpszClassName = "awtkBackendGlProbe";
  atom = RegisterClassExA(&wc);
  hwnd = CreateWindowExA(0, wc.lpszClassName, "awtk gl probe", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                         NULL, NULL, wc.hInstance, NULL);
  if (hwnd != NULL) {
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
      fn_choosePixelFormat_t p_choose =
          (fn_choosePixelFormat_t)GetProcAddress(gdi, "ChoosePixelFormat");
      fn_setPixelFormat_t p_set = (fn_setPixelFormat_t)GetProcAddress(gdi, "SetPixelFormat");
      fn_wglCreateContext_t p_create = (fn_wglCreateContext_t)GetProcAddress(gl, "wglCreateContext");
      fn_wglMakeCurrent_t p_current =
          (fn_wglMakeCurrent_t)GetProcAddress(gl, "wglMakeCurrent");
      fn_wglDeleteContext_t p_del = (fn_wglDeleteContext_t)GetProcAddress(gl, "wglDeleteContext");
      fn_glGetString_t p_str = (fn_glGetString_t)GetProcAddress(gl, "glGetString");
      int fmt = p_choose == NULL ? 0 : p_choose(dc, &pfd);
      if (fmt != 0 && p_set != NULL && p_set(dc, fmt, &pfd) && p_create != NULL) {
        rc = (HGLRC)p_create(dc);
        if (rc != NULL && p_current != NULL && p_current(dc, rc) && p_str != NULL) {
          const char* sver = p_str(GL_PROBE_VERSION);
          const char* srend = p_str(GL_PROBE_RENDERER);
          const char* svend = p_str(GL_PROBE_VENDOR);
          if (sver != NULL) {
            tk_strncpy_s(ver, sizeof(ver), sver, strlen(sver));
            sscanf(ver, "%d.%d", &vmaj, &vmin);
          }
          if (srend != NULL) {
            tk_strncpy_s(rend, sizeof(rend), srend, strlen(srend));
          }
          if (svend != NULL) {
            tk_strncpy_s(vend, sizeof(vend), svend, strlen(svend));
          }
        }
      }
      if (rc != NULL) {
        if (p_current != NULL) p_current(NULL, NULL);
        if (p_del != NULL) p_del((void*)rc);
      }
      ReleaseDC(hwnd, dc);
    }
    DestroyWindow(hwnd);
  }
  if (atom != 0) UnregisterClassA(wc.lpszClassName, wc.hInstance);
  FreeLibrary(gl);
  FreeLibrary(gdi);

  if (ver[0] == '\0') {
    return FALSE;
  }
  /* major / minor 各自独立：只传其中一个也要拿到版本号（原来要求两个都非空）。 */
  if (major != NULL) *major = vmaj;
  if (minor != NULL) *minor = vmin;
  if (out != NULL && cap > 0) {
    snprintf(out, (size_t)cap, "%s / %s（版本串 %s）", rend[0] == '\0' ? "?" : rend,
             vend[0] == '\0' ? "?" : vend, ver);
  }
  return TRUE;
}
#else /*WIN32*/
bool_t awtk_backend_gl_probe(int32_t* major, int32_t* minor, char* out, int32_t cap) {
  if (major != NULL) major[0] = 0;
  if (minor != NULL) minor[0] = 0;
  if (out != NULL && cap > 0) out[0] = '\0';
  return TRUE;
}
#endif /*WIN32*/

#ifdef WIN32
/* 试着加载一个后端：先拼插件目录，再退回让系统自己找。
   名字走宽字符串：AWTK_BACKEND / AWTK_BACKEND_DIR 里放中文路径才不会碎。 */
static const awtk_backend_t* be_try(const wchar_t* dir, const wchar_t* name) {
  wchar_t wpath[MAX_PATH * 2 + 2];
  wchar_t wname[MAX_PATH * 2 + 2];
  char dll_utf8[MAX_PATH * 4 + 32];
  char name_utf8_buf[MAX_PATH * 4];
  void* mod = NULL;
  const awtk_backend_t* (*entry)(void) = NULL;
  const awtk_backend_t* be = NULL;
  bool_t is_path = FALSE;
  const wchar_t* dot = NULL;

  wpath[0] = L'\0';
  wname[0] = L'\0';
  name_utf8_buf[0] = '\0';
  dll_utf8[0] = '\0';
  if (name == NULL || name[0] == L'\0') {
    return NULL;
  }
  /* 只为报错/拼前缀用，utf8 再转回来是无损的。 */
  be_w_to_u8(name, name_utf8_buf, (int32_t)sizeof(name_utf8_buf));
  dot = wcsstr(name, L".dll");
  is_path = (wcschr(name, L'/') != NULL) || (wcschr(name, L'\\') != NULL) ||
            (dot != NULL && dot[4] == L'\0');
  if (is_path) {
    snprintf(dll_utf8, sizeof(dll_utf8), "%s", name_utf8_buf);
  } else {
    snprintf(dll_utf8, sizeof(dll_utf8), AWTK_BACKEND_DLL_PREFIX "%s.dll", name_utf8_buf);
  }
  if (!be_u8_to_w(dll_utf8, wname, (int32_t)(sizeof(wname) / sizeof(wname[0])))) {
    return NULL;
  }

  if (dir != NULL && dir[0] != L'\0' && !be_is_abs_path(wname)) {
    /* 原来是 wcsncpy + wcsncat，第二参传的是 sizeof(wpath)（字节数 = 元素数的两倍），
       名字长一点就写到缓冲外。改成一次 _snwprintf 拼好，并检查有没有被截。 */
    int32_t n = (int32_t)_snwprintf(wpath, ARRAY_SIZE(wpath), L"%ls\\%ls", dir, wname);
    if (n > 0 && (size_t)n < ARRAY_SIZE(wpath)) {
      mod = be_load_module(wpath);
    }
  }
  if (mod == NULL) {
    mod = be_load_module(wname);
  }
  if (mod == NULL) {
    char tried[MAX_PATH * 4 + 64];
    tried[0] = '\0';
    be_w_to_u8(wpath[0] != L'\0' ? wpath : wname, tried, (int32_t)sizeof(tried));
    be_set_error("加载渲染后端 dll 失败：%s（err=%u）", tried, (unsigned)GetLastError());
    return NULL;
  }
  if (mod == NULL) {
    return NULL;
  }
  entry = (const awtk_backend_t* (*)(void))be_get_symbol(mod, AWTK_BACKEND_ENTRY_NAME);
  if (entry == NULL) {
    be_set_error("后端 %s 里没有导出 %s（不是渲染后端 dll？）", name_utf8_buf,
                 AWTK_BACKEND_ENTRY_NAME);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  be = entry();
  if (be == NULL) {
    be_set_error("后端 %s 的 %s 返回空", name_utf8_buf, AWTK_BACKEND_ENTRY_NAME);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  if (be->abi != AWTK_BACKEND_ABI_MAGIC) {
    be_set_error("后端 %s 的 ABI 魔数不对（0x%X，核心要 0x%X）：两份不是同一套 AWTK 编的",
                 name_utf8_buf, be->abi, AWTK_BACKEND_ABI_MAGIC);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  if (be->fingerprint != awtk_backend_abi_fingerprint()) {
    be_set_error(
        "后端 %s 的结构/宏指纹不对（0x%X，核心是 0x%X）：核心和后端必须用同一份 AWTK、"
        "同一组编译宏（尤其 WITH_GPU / WITH_VGCANVAS / WITH_BITMAP_BGRA）",
        name_utf8_buf, be->fingerprint, awtk_backend_abi_fingerprint());
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  if (be->create_lcd == NULL || be->setup_window == NULL) {
    be_set_error("后端 %s 缺必要的函数（create_lcd / setup_window）", name_utf8_buf);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  if (be->probe != NULL && !be->probe()) {
    be_set_error("后端 %s 在这台机器上用不了（自检没过）", name_utf8_buf);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }
  if (be->init != NULL && be->init() != RET_OK) {
    be_set_error("后端 %s 初始化失败", name_utf8_buf);
    FreeLibrary((HMODULE)mod);
    return NULL;
  }

  tk_strncpy_s(s_backend_name, sizeof(s_backend_name), name_utf8_buf, strlen(name_utf8_buf));
  s_backend_module = mod;
  log_info("awtk: 渲染后端 = %s（模块 %s）\n", be->name == NULL ? name_utf8_buf : be->name,
           dll_utf8);
  return be;
}
#endif /*WIN32*/

static const char* s_be_defaults[] = { "gl3", "soft" };

ret_t awtk_backend_load(const char* wanted) {
  const char* name = wanted;

  if (s_backend != NULL) {
    return RET_OK;
  }
  s_error[0] = '\0';

#ifdef WIN32
  {
    wchar_t dir[MAX_PATH * 2 + 2];
    wchar_t env[MAX_PATH * 2 + 2];
    wchar_t wname[MAX_PATH * 2 + 2];
    const wchar_t* pdir = NULL;
    const wchar_t* pname = NULL;
    int32_t i = 0;

    dir[0] = L'\0';
    env[0] = L'\0';
    wname[0] = L'\0';

    if (name != NULL && name[0] != '\0') {
      be_u8_to_w(name, wname, (int32_t)ARRAY_SIZE(wname));
    } else {
      /* 环境变量直接拿宽字符串：getenv 在 GBK 代码页下中文路径会碎。 */
      DWORD n = GetEnvironmentVariableW(L"AWTK_BACKEND", wname, (DWORD)ARRAY_SIZE(wname));
      if (n == 0 || n >= (DWORD)ARRAY_SIZE(wname)) {
        wname[0] = L'\0';
      }
    }
    if (wname[0] != L'\0') {
      pname = wname;
    }

    {
      DWORD n = GetEnvironmentVariableW(L"AWTK_BACKEND_DIR", env, (DWORD)ARRAY_SIZE(env));
      if (n != 0 && n < (DWORD)ARRAY_SIZE(env)) {
        pdir = env;
      } else if (be_own_dir(dir, (int32_t)ARRAY_SIZE(dir))) {
        pdir = dir;
      }
    }

    if (pname != NULL) {
      s_backend = be_try(pdir, pname);
      return s_backend == NULL ? RET_NOT_FOUND : RET_OK;
    }

    for (i = 0; i < (int32_t)ARRAY_SIZE(s_be_defaults); i++) {
      wchar_t wdef[64];
      wdef[0] = L'\0';
      if (!be_u8_to_w(s_be_defaults[i], wdef, (int32_t)ARRAY_SIZE(wdef))) {
        continue;
      }
      s_backend = be_try(pdir, wdef);
      if (s_backend != NULL) {
        return RET_OK;
      }
    }
    if (s_error[0] == '\0') {
      be_set_error("没找到任何渲染后端 dll（%sgl3.dll / %ssoft.dll），也没找到能用的 OpenGL",
                   AWTK_BACKEND_DLL_PREFIX, AWTK_BACKEND_DLL_PREFIX);
    }
    return RET_NOT_FOUND;
  }
#else
  (void)name;
  be_set_error("渲染后端插件目前只在 Windows 上做了（AWTK_BACKEND）");
  return RET_NOT_FOUND;
#endif /*WIN32*/
}
