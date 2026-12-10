/**
 * @file vgcanvas_nanovg_gl_stub.c
 * @brief 软件渲染版（AWTK_NANOVG_BACKEND=AGGE）里的占位实现。
 *
 * dllexports/awtk.def 是从头文件扫出来的，里面列了 vgcanvas_create_gl2 / vgcanvas_create_gl3；
 * 软件渲染版不编 GL 后端，链接器会报 "cannot export ... symbol not defined"。
 * 这里给两个返回 NULL 的占位实现，调用方拿到 NULL 就知道这条路走不通。
 */

#include "base/vgcanvas.h"
#include "vgcanvas/vgcanvas_nanovg_gl.h"

vgcanvas_t* vgcanvas_create_gl2(uint32_t w, uint32_t h, uint32_t stride, bitmap_format_t format,
                                void* win) {
  (void)w;
  (void)h;
  (void)stride;
  (void)format;
  (void)win;
  return NULL;
}

vgcanvas_t* vgcanvas_create_gl3(uint32_t w, uint32_t h, uint32_t stride, bitmap_format_t format,
                                void* win) {
  (void)w;
  (void)h;
  (void)stride;
  (void)format;
  (void)win;
  return NULL;
}
