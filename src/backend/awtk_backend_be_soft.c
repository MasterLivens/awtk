/**
 * @file awtk_backend_be_soft.c
 * @brief 软件渲染后端（nanovg + AGGE 光栅化 + lcd_sdl2 + lcd_mem），编成 awtk_be_soft.dll。
 *
 * 这台机器没有可用 OpenGL 时就选它：不需要 GL，帧在内存里画好，
 * 再用 SDL 的软渲染器贴到窗口上。文字走 lcd_mem 的逐字模路径（彩色 emoji 也在那儿画）。
 */
#include "base/awtk_backend.h"
#include "base/lcd.h"
#include "base/native_window.h"
#include "base/vgcanvas.h"
#include "lcd/lcd_sdl2.h"
#include "platforms/pc/sdl_api.h"

/* 日志里带上编译时间：核心和后端不是同一次编译出来的时候，一眼能看出来 */
#define BE_BUILD_STAMP ("built " __DATE__ " " __TIME__)

static uint32_t be_soft_window_flags(void) {
  /* 软件渲染不要 SDL_WINDOW_OPENGL —— 没显卡驱动的机器上这个 flag 会让建窗口失败 */
  return 0;
}

static ret_t be_soft_setup_window(void* window, void** out_gl_context, void** out_renderer) {
  SDL_Window* win = (SDL_Window*)window;

  return_value_if_fail(win != NULL && out_renderer != NULL, RET_BAD_PARAMS);
  if (out_gl_context != NULL) {
    *out_gl_context = NULL;
  }

#ifdef AWTK_SDL3
  *out_renderer = SDL_CreateRenderer(win, NULL);
  if (*out_renderer != NULL) {
    SDL_SetRenderVSync(*out_renderer, 1);
  }
  if (*out_renderer == NULL) {
    *out_renderer = SDL_CreateRenderer(win, "software");
  }
#else
  *out_renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_ACCELERATED);
  if (*out_renderer == NULL) {
    *out_renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
  }
#endif /*AWTK_SDL3*/

  if (*out_renderer == NULL) {
    log_error("awtk: 建 SDL 渲染器失败：%s\n", SDL_GetError());
    return RET_FAIL;
  }

  return RET_OK;
}

static lcd_t* be_soft_create_lcd(native_window_t* win, void* renderer) {
  (void)win;

  /* lcd_sdl2 -> lcd_mem（只填 draw_glyph，逐字模往帧缓存里贴） */
  return lcd_sdl2_init((SDL_Renderer*)renderer);
}

/* 不能是 const：入口里要往里写指纹（写只读页会当场访问违规）。 */
static awtk_backend_t s_be_soft = {
  AWTK_BACKEND_ABI_MAGIC,
  0,
  BE_BUILD_STAMP,
  "soft",
  100,
  NULL,
  NULL, /* probe：软件渲染哪儿都能用 */
  NULL, /* pre_window */
  be_soft_window_flags,
  be_soft_setup_window,
  be_soft_create_lcd,
  vgcanvas_create, /* 内存 LCD 要往帧缓存上画：nanovg + AGGE 那套 */
  NULL, /* make_current */
  NULL, /* swap：帧交换在 lcd_sdl2 自己的 sync_screen 里 */
  NULL,
};

AWTK_BACKEND_ENTRY_DECLSPEC const awtk_backend_t* awtk_backend_entry(void) {
  s_be_soft.fingerprint = awtk_backend_abi_fingerprint();

  return &s_be_soft;
}
