/**
 * @file awtk_backend_be_gl3.c
 * @brief GPU 渲染后端（OpenGL 3.3 + nanovg_plus + lcd_nanovg），编成 awtk_be_gl3.dll。
 *
 * 这个文件以前不存在：GL 的窗口属性、GL 上下文、LCD、vgcanvas 都是编译期塞进 awtk.dll 的。
 * 现在它们挪到插件里，核心（awtk.dll）里一个 GL 符号都没有。
 *
 * 注意：不定义 WITH_GPU（字号乘 device_pixel_ratio 那套），核心也没定义，两边一致；
 * piGui 自己按 DPI/缩放改字号，AWTK 这边 device_pixel_ratio 恒为 1。
 */
#include "base/awtk_backend.h"
#include "base/lcd.h"
#include "base/native_window.h"
#include "base/opengl.h"
#include "base/system_info.h"
#include "lcd/lcd_nanovg.h"
#include "platforms/pc/sdl_api.h"

#include <stdio.h>
#include <stdlib.h>

/* 日志里带上编译时间：核心和后端不是同一次编译出来的时候，一眼能看出来 */
#define BE_BUILD_STAMP ("built " __DATE__ " " __TIME__)

static bool_t be_gl3_probe(void) {
  int32_t major = 0;
  int32_t minor = 0;
  char info[256] = { 0 };

  if (!awtk_backend_gl_probe(&major, &minor, info, (int32_t)sizeof(info))) {
    log_warn("awtk: 这台机器连 OpenGL 上下文都建不起来（没显卡驱动 / 远程桌面 / 虚拟机？）\n");
    return FALSE;
  }
  log_info("awtk: 这台机器的 OpenGL = %d.%d（%s）\n", major, minor, info);
  {
    /* nanovg_plus 要 GL3。be_gl3_pre_window 请求的是 3.2 Core，这里就得同一门槛：
       否则 3.0/3.1 的机器探过了，建上下文却建不出来。AWTK_GL_MIN=x.y 能改这个门槛。 */
    int32_t need_maj = 3;
    int32_t need_min = 2;
    const char* s = getenv("AWTK_GL_MIN");
    if (s != NULL && s[0] != '\0') sscanf(s, "%d.%d", &need_maj, &need_min);
    if (major < need_maj || (major == need_maj && minor < need_min)) {
      log_warn("awtk: OpenGL %d.%d 不够（要 %d.%d），跳过 GPU 后端\n", major, minor, need_maj,
               need_min);
      return FALSE;
    }
  }

  return TRUE;
}

static ret_t be_gl3_pre_window(void) {
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);

  return RET_OK;
}

static uint32_t be_gl3_window_flags(void) {
  uint32_t flags = SDL_WINDOW_OPENGL;
#if defined(MACOS) && !defined(AWTK_SDL3)
  /* 仅 macOS Retina 需要 SDL_WINDOW_ALLOW_HIGHDPI；
   * Windows/Linux 下 piGui 已通过 platform_get_window_dpi_scale() + SC()/font_scale 自行缩放，
   * 若在 Windows 再开 ALLOW_HIGHDPI 会被 SDL 按 dpi_ratio 双重缩放，且与软件后端行为不一致。 */
  flags |= SDL_WINDOW_ALLOW_HIGHDPI;
#endif /*MACOS && !AWTK_SDL3*/

  return flags;
}

static ret_t be_gl3_setup_window(void* window, void** out_gl_context, void** out_renderer) {
  SDL_Window* win = (SDL_Window*)window;

  return_value_if_fail(win != NULL && out_gl_context != NULL, RET_BAD_PARAMS);
  if (out_renderer != NULL) {
    *out_renderer = NULL;
  }

  *out_gl_context = SDL_GL_CreateContext(win);
  if (*out_gl_context == NULL) {
    log_error("awtk: SDL_GL_CreateContext 失败：%s\n", SDL_GetError());
    return RET_FAIL;
  }
  SDL_GL_MakeCurrent(win, (SDL_GLContext)(*out_gl_context));
  /* VSync：没这句 GPU 后端会空转刷帧（风扇狂转、撕帧）。 */
  SDL_GL_SetSwapInterval(1);

  /* 首帧清屏放在这里（每个上下文一次），不要放到 make_current 里去“猜第一帧”：
     放那儿要么得用全局标志（窗口重建后还是 TRUE -> 旧内容残影），
     要么按上下文比（多窗口交替渲染时每切一次上下文都白白清一次白）。
     上下文刚建起来、此时它就是当前上下文，清一次最干净。 */
  {
    int fw = 0;
    int fh = 0;
    /* 得先加载 GL 函数：glad 的函数指针是本 dll 自己一份（后端静态链了 awtk_glad），
       而 opengl_init() 在 vgcanvas 初始化里才跑（= create_lcd 之后，晚于这里）。
       不加载就 glViewport/glClear 就是调 NULL（实打实崩过：异常 0xC0000005，目标地址 0）。
       重复加载没关系，vgcanvas 那边稍后会再跑一遍 opengl_init()。 */
    opengl_loadGL();
#ifdef AWTK_SDL3
    SDL_GetWindowSizeInPixels(win, &fw, &fh);
#else
    SDL_GL_GetDrawableSize(win, &fw, &fh);
#endif /*AWTK_SDL3*/
    glViewport(0, 0, fw, fh);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  }

  return RET_OK;
}

static ret_t be_gl3_make_current(void* window, void* gl_context) {
  SDL_Window* win = (SDL_Window*)window;
  int fw = 0;
  int fh = 0;

  return_value_if_fail(win != NULL, RET_BAD_PARAMS);
  SDL_GL_MakeCurrent(win, (SDL_GLContext)gl_context);
#ifdef AWTK_SDL3
  SDL_GetWindowSizeInPixels(win, &fw, &fh);
#else
  SDL_GL_GetDrawableSize(win, &fw, &fh);
#endif /*AWTK_SDL3*/
  glViewport(0, 0, fw, fh);

  /* 每帧只清 stencil（颜色由 LCD/贴图整屏盖上去）；首帧的清屏在 setup_window 里做过了。 */
  glClear(GL_STENCIL_BUFFER_BIT);

  return RET_OK;
}

static ret_t be_gl3_swap(void* window, void* gl_context) {
  (void)gl_context;
  return_value_if_fail(window != NULL, RET_BAD_PARAMS);
  SDL_GL_SwapWindow((SDL_Window*)window);

  return RET_OK;
}

static lcd_t* be_gl3_create_lcd(native_window_t* win, void* renderer) {
  (void)renderer;

  /* lcd_nanovg -> lcd_vgcanvas（整段文字走 vgcanvas）-> vgcanvas_nanovg_plus */
  return lcd_nanovg_init(win);
}

/* 不能是 const：入口里要往里写指纹（写只读页会当场访问违规）。 */
static awtk_backend_t s_be_gl3 = {
  AWTK_BACKEND_ABI_MAGIC,
  0,
  BE_BUILD_STAMP,
  "gl3",
  0,
  NULL,
  be_gl3_probe,
  be_gl3_pre_window,
  be_gl3_window_flags,
  be_gl3_setup_window,
  be_gl3_create_lcd,
  NULL, /* create_vgcanvas：GPU 后端没有"画在帧缓存上"的 vgcanvas */
  be_gl3_make_current,
  be_gl3_swap,
  NULL,
};

AWTK_BACKEND_ENTRY_DECLSPEC const awtk_backend_t* awtk_backend_entry(void) {
  s_be_gl3.fingerprint = awtk_backend_abi_fingerprint();

  return &s_be_gl3;
}
