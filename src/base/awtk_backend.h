/**
 * @file awtk_backend.h
 * @brief 渲染后端插件化：核心（awtk.dll）在运行时挑一个后端 DLL。
 *
 * 为什么要这个：以前 GPU / 软件渲染是编译期决定的（WITH_NANOVG_SOFT / WITH_NANOVG_GPU），
 * 于是同一个程序要出两个 exe、两份 awtk.dll（awtk.dll + awtk_soft.dll），
 * 换机器时靠"父进程探到 OpenGL 不够就转交给另一个 exe"。现在改成：
 *
 *   pigui.exe -> awtk.dll（核心：控件、字体、图片、canvas、事件……）
 *                   |-- awtk_be_gl3.dll   GPU（nanovg_plus + GL3 + lcd_nanovg）
 *                   `-- awtk_be_soft.dll  软件（nanovg + AGGE + lcd_sdl2 + lcd_mem）
 *
 * 核心在建窗口之前 LoadLibrary 挑后端：先按环境变量 AWTK_BACKEND 指定的名字，
 * 没指定就按顺序试（gl3 -> soft），GL 后端自己探一次 OpenGL，探不过就不选它。
 *
 * 跨 DLL 的规矩（很重要）：
 * 1) 后端 DLL 必须链接核心的导入库，所有 tkc/base 的函数（含 TKMEM 分配器）都来自核心那一份，
 *     不然两边各一份堆、各一份字体缓存，早晚炸。
 * 2) 关键结构体（vgcanvas_t / lcd_t / glyph_t / font_t / canvas_t …）必须两边一致，
 *     用 awtk_backend_abi_fingerprint() 做指纹，对不上直接拒绝加载（别等崩了再查）。
 * 3) 编译期宏 WITH_GPU / WITH_VGCANVAS 会改变核心里 font.c 的字号约定
 *     （WITH_GPU 时 font_get_glyph 的 font_size 会乘 device_pixel_ratio），
 *     所以这个指纹里也带上这些宏 —— 后端和核心的这套宏必须一样。
 *
 * AWTK 里 lcd_t 是一张函数指针表，而且文字有两个互斥入口：
 * - lcd_vgcanvas（GPU）填 draw_text_by_glyphs（整段交给 vgcanvas），draw_glyph 留 NULL；
 * - lcd_mem（软件）只填 draw_glyph（逐字模贴进帧缓存），draw_text* 留 NULL。
 * 所以核心不假设文字怎么画，只调 lcd 上填了的那个。
 */
#ifndef AWTK_BACKEND_H
#define AWTK_BACKEND_H

#include "tkc/platform.h"
#include "tkc/types_def.h"

/* 指纹要算这几个结构的 sizeof，所以必须拿到完整定义（不是前向声明）。
   它们也正是跨 DLL 传递的东西：任何一边改字段，指纹就对不上。 */
#include "base/canvas.h"
#include "base/lcd.h"
#include "base/vgcanvas.h"
#include "base/native_window.h"

BEGIN_C_DECLS

/** @brief 插件 ABI 的魔数。改了这个文件里的结构布局就把它和指纹一起升上去。 */
#define AWTK_BACKEND_ABI_MAGIC (0x41424B01u)

/** @brief 后端 DLL 必须导出的符号名（返回 const awtk_backend_t*）。 */
#define AWTK_BACKEND_ENTRY_NAME "awtk_backend_entry"

/** @brief 后端 DLL 的名字前缀（完整名如 awtk_be_gl3.dll）。 */
#define AWTK_BACKEND_DLL_PREFIX "awtk_be_"

/**
 * @class awtk_backend_t
 * @brief 一个渲染后端提供的东西。核心只在启动/建窗口时调这几个，之后全走 lcd/vgcanvas 的函数表。
 *
 * 方法：
 * @method probe
 *   这台机器能不能用这个后端（GL 后端在这儿真探一次 OpenGL；软件后端总返回 TRUE）。
 * @method window_flags
 *   建 SDL 窗口之前要额外加的 flags（GL 后端要 SDL_WINDOW_OPENGL | ALLOW_HIGHDPI）。
 *   返回值直接是 SDL 的 flags（核心不 include SDL，所以只做透传）。
 * @method setup_window
 *   窗口建好之后：GL 后端建 GL 上下文并加载 GL 函数指针；软件后端建 SDL_Renderer。
 *   出来的句柄通过 out 参数交给核心存着（核心负责销毁）。
 * @method pre_window
 *   建 SDL 窗口之前调一次（GL 后端在这里 SDL_GL_SetAttribute：属性必须在 CreateWindow 前定）。
 * @method window_flags
 *   建这个后端的 LCD（内部自己建 vgcanvas）。
 */
typedef struct _awtk_backend_t {
  /** @brief 必须等于 AWTK_BACKEND_ABI_MAGIC */
  uint32_t abi;
  /** @brief 必须等于核心的 awtk_backend_abi_fingerprint() */
  uint32_t fingerprint;
  /** @brief 版本 / 编译时间串（后端填），日志用：核心和后端不是同一次编的能看出来 */
  const char* awtk_version;
  /** @brief 后端名（"gl3" / "soft"），日志和 AWTK_BACKEND 用它 */
  const char* name;
  /** @brief 优先级：小的先试（gl3=0，soft=100） */
  int32_t priority;
  /** @brief 一次性初始化（可选，可 NULL） */
  ret_t (*init)(void);
  /** @brief 这台机器能不能用（NULL 当作能用） */
  bool_t (*probe)(void);
  /** @brief 建 SDL 窗口之前调（设 GL 属性之类；没有则 NULL） */
  ret_t (*pre_window)(void);
  /** @brief 建 SDL 窗口前要加的 flags */
  uint32_t (*window_flags)(void);
  /**
   * @brief 窗口建好之后要做的准备。
   * @param window SDL_Window*（透传，核心不 include SDL）
   * @param out_gl_context 出参：GL 上下文句柄（没有就留 NULL）
   * @param out_renderer 出参：SDL_Renderer*（没有就留 NULL）
   */
  ret_t (*setup_window)(void* window, void** out_gl_context, void** out_renderer);
  /**
   * @brief 建 LCD（内部自己建 vgcanvas）。
   * @param win 核心已经建好的 native window（LCD 要用它的句柄/尺寸）
   * @param renderer 可能为 NULL（GL 后端不需要 SDL_Renderer）
   */
  struct _lcd_t* (*create_lcd)(struct _native_window_t* win, void* renderer);
  /**
   * @brief 给"内存 LCD"（lcd_mem）建一个画在帧缓存上的 vgcanvas。
   *
   * 核心里还编着 lcd_mem_*.c（.def 导出它们），它要往帧缓存上画，所以要一个
   * 位图型的 vgcanvas。GPU 后端没有这种东西 -> NULL。
   */
  vgcanvas_t* (*create_vgcanvas)(uint32_t w, uint32_t h, uint32_t stride, bitmap_format_t format,
                                 void* fbdata);
  /**
   * @brief 绘制前准备（GL 后端：MakeCurrent + glViewport + 清屏；软件后端 NULL）。
   */
  ret_t (*make_current)(void* window, void* gl_context);
  /** @brief 一帧结束（GL 后端：SDL_GL_SwapWindow；软件后端 NULL，帧交换在 LCD 自己的 end_frame 里） */
  ret_t (*swap)(void* window, void* gl_context);
  /** @brief 收尾（可选，可 NULL） */
  ret_t (*deinit)(void);
} awtk_backend_t;

/**
 * @fn  ret_t awtk_backend_load(const char* wanted);
 * @interface awtk_backend
 *
 * 挑并加载一个后端。已经加载过就直接返回成功。
 * @param wanted 后端名（"gl3"/"soft"）或完整 dll 路径；NULL 时按优先级试一遍，
 *               探不过的跳过（GL 后端探不到 OpenGL 就不会被选）。
 * @return RET_OK / RET_NOT_FOUND / RET_BAD_PARAMS（指纹不对）
 *
 * 环境变量：AWTK_BACKEND=soft|gl3|<完整路径>，AWTK_BACKEND_DIR=<插件目录>。
 */
ret_t awtk_backend_load(const char* wanted);

/**
 * @fn  const awtk_backend_t* awtk_backend_current(void);
 * @interface awtk_backend
 *
 * 当前选中的后端；没挑出来返回 NULL。
 */
const awtk_backend_t* awtk_backend_current(void);

/**
 * @fn  const char* awtk_backend_error(void);
 * @interface awtk_backend
 *
 * 挑后端失败的原因（给人看的中文，写日志/弹窗用）。
 */
const char* awtk_backend_error(void);

/**
 * @fn  bool_t awtk_backend_gl_probe(int32_t* major, int32_t* minor, char* out, int32_t cap);
 * @interface awtk_backend
 *
 * 不建窗口探一次 OpenGL（WGL 临时上下文）。GL 后端的 probe 用它。
 * @return TRUE=能建起 GL 上下文（版本写进 major/minor/out）
 */
bool_t awtk_backend_gl_probe(int32_t* major, int32_t* minor, char* out, int32_t cap);

/**
 * @method awtk_backend_abi_fingerprint
 * @annotation ["static"]
 * 跨 DLL 的结构/宏指纹。核心和后端都编这一份内联代码，对不上就不加载。
 */
static inline uint32_t awtk_backend_abi_fingerprint(void) {
  uint32_t h = 0;
  h = h * 131u + (uint32_t)sizeof(awtk_backend_t);
  h = h * 131u + (uint32_t)sizeof(struct _lcd_t);
  h = h * 131u + (uint32_t)sizeof(struct _native_window_t);
  h = h * 131u + (uint32_t)sizeof(canvas_t);
  /* 后端和核心之间真正递的就是这些东西，少算一个就可能“指纹过了但布局不同”。 */
  h = h * 131u + (uint32_t)sizeof(vgcanvas_t);
  h = h * 131u + (uint32_t)sizeof(vgcanvas_vtable_t);
  h = h * 131u + (uint32_t)sizeof(bitmap_t);
  h = h * 131u + (uint32_t)sizeof(glyph_t);
  h = h * 131u + (uint32_t)sizeof(glyphs_t);
  h = h * 131u + (uint32_t)sizeof(font_t);
  h = h * 131u + (uint32_t)sizeof(font_vmetrics_t);
#if defined(WITH_GPU)
  h = h * 131u + 1u;
#endif
#if defined(WITH_VGCANVAS)
  h = h * 131u + 2u;
#endif
#if defined(WITH_BITMAP_BGRA)
  h = h * 131u + 4u;
#endif
#if defined(WITH_FS_RES)
  h = h * 131u + 8u;
#endif
#if defined(WITH_FAST_LCD_PORTRAIT)
  h = h * 131u + 16u;
#endif
#if defined(WITH_LCD_CLEAR_ALPHA)
  h = h * 131u + 32u;
#endif
#if defined(AWTK_SDL3)
  h = h * 131u + 64u;
#endif
  return h;
}

/** @brief 后端 dll 导出入口用（GCC/MinGW 和 MSVC 都能用）。
 *         非 Windows 上没有 dllexport，用可见性属性（配合 -fvisibility=hidden）。 */
#if defined(_MSC_VER)
#define AWTK_BACKEND_ENTRY_DECLSPEC __declspec(dllexport)
#elif defined(WIN32)
#define AWTK_BACKEND_ENTRY_DECLSPEC __attribute__((dllexport))
#else
#define AWTK_BACKEND_ENTRY_DECLSPEC __attribute__((visibility("default")))
#endif /*_MSC_VER*/

END_C_DECLS

#endif /*AWTK_BACKEND_H*/
