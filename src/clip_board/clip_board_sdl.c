/**
 * File:   clip_board_sdl.c
 * Author: AWTK Develop Team
 * Brief:  clip_board on SDL (text + native files/images)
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
 * 2018-11-21 Li XianJing <xianjimli@hotmail.com> created
 * 2026-12-15 从 piGui 的 clip.c 迁入：文件列表与图片读取（Windows DIB / Linux wl-paste,xclip）。
 * ================================================================
 */

#include "tkc/mem.h"
#include "tkc/str.h"
#include "tkc/log.h"
#include "tkc/utf8.h"
#include "tkc/platform.h"
#include "tkc/utils.h"
#include "tkc/process.h"
#include "base/bitmap.h"
#include "base/image_loader.h"
#include "tkc/asset_info.h"

#ifdef WITH_SDL
#include "platforms/pc/sdl_api.h"
#include "clip_board/clip_board_sdl.h"

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>
#ifndef CF_DIBV5
#define CF_DIBV5 17
#endif
#endif

typedef struct _clip_board_sdl_t {
  clip_board_t clip_board;
  str_t str;
} clip_board_sdl_t;

static ret_t clip_board_sdl_clear(clip_board_t* cl) {
  SDL_SetClipboardText("");
  (void)cl;

  return RET_OK;
}

static ret_t clip_board_sdl_set_data(clip_board_t* cl, clip_board_data_type_t type,
                                     const void* data, uint32_t size) {
  const char* str = (const char*)data;
  (void)size;
  return_value_if_fail(type == CLIP_BOARD_DATA_TYPE_TEXT, RET_NOT_IMPL);

  SDL_SetClipboardText(str);
  (void)cl;

  return RET_OK;
}

static ret_t clip_board_sdl_get_data(clip_board_t* cl, clip_board_data_type_t* type,
                                     const void** data, uint32_t* size) {
  clip_board_sdl_t* clip_board = (clip_board_sdl_t*)cl;

  if (SDL_HasClipboardText()) {
    char* str = SDL_GetClipboardText();
    return_value_if_fail(str != NULL, RET_FAIL);

    return_value_if_fail(str_set(&(clip_board->str), str) == RET_OK, RET_OOM);

    if (type != NULL) {
      *type = CLIP_BOARD_DATA_TYPE_TEXT;
    }

    if (data != NULL) {
      *data = clip_board->str.str;
    }

    if (size != NULL) {
      *size = clip_board->str.size;
    }

    SDL_free(str);

    return RET_OK;
  }

  return RET_FAIL;
}

#if defined(_WIN32)
static uint32_t bits_of(uint32_t mask) {
  uint32_t c = 0;
  while (mask != 0) {
    c += (mask & 1);
    mask >>= 1;
  }
  return c;
}

static int32_t shift_of(uint32_t mask) {
  int32_t s = 0;
  if (mask == 0) return 0;
  while ((mask & 1) == 0) {
    mask >>= 1;
    s++;
  }
  return s;
}

static uint8_t scale_bits(uint32_t v, uint32_t bits) {
  if (bits >= 8) return (uint8_t)v;
  if (bits == 6) return (uint8_t)((v << 2) | (v >> 4));
  if (bits == 5) return (uint8_t)((v << 3) | (v >> 2));
  if (bits == 4) return (uint8_t)(v * 17);
  if (bits == 3) return (uint8_t)(v * 36);
  if (bits == 2) return (uint8_t)(v * 85);
  if (bits == 1) return (uint8_t)(v ? 255 : 0);
  return (uint8_t)v;
}

static uint8_t palette_at(const uint8_t* colors, uint32_t idx, int32_t which) {
  const uint8_t* e = colors + (size_t)idx * 4; /* RGBQUAD：b,g,r,reserved */
  return which == 0 ? e[2] : (which == 1 ? e[1] : e[0]);
}

/* 把一行像素转成 RGBA8888（行序由调用方决定上下） */
static void dib_row(const uint8_t* row, int32_t w, uint16_t bpp, uint32_t comp,
                    const uint8_t* colors, uint32_t ncolors, uint32_t rm, uint32_t gm, uint32_t bm,
                    uint32_t am, uint8_t* dst) {
  int32_t x;
  for (x = 0; x < w; x++) {
    uint8_t* p = dst + (size_t)x * 4; /* AWTK 的 RGBA8888 内存里就是 R,G,B,A */
    if (bpp == 32) {
      uint32_t v = *(const uint32_t*)(row + (size_t)x * 4);
      if (comp == BI_BITFIELDS && (rm | gm | bm) != 0) {
        p[0] = scale_bits((v & rm) >> shift_of(rm), bits_of(rm));
        p[1] = scale_bits((v & gm) >> shift_of(gm), bits_of(gm));
        p[2] = scale_bits((v & bm) >> shift_of(bm), bits_of(bm));
      } else {
        p[2] = row[(size_t)x * 4 + 0]; /* GDI 是 B,G,R[,A] */
        p[1] = row[(size_t)x * 4 + 1];
        p[0] = row[(size_t)x * 4 + 2];
      }
      p[3] = am != 0 ? scale_bits((v & am) >> shift_of(am), bits_of(am)) : row[(size_t)x * 4 + 3];
    } else if (bpp == 24) {
      p[2] = row[(size_t)x * 3 + 0];
      p[1] = row[(size_t)x * 3 + 1];
      p[0] = row[(size_t)x * 3 + 2];
      p[3] = 0xff;
    } else if (bpp == 16) {
      uint16_t v = *(const uint16_t*)(row + (size_t)x * 2);
      p[0] = scale_bits((v & rm) >> shift_of(rm), bits_of(rm));
      p[1] = scale_bits((v & gm) >> shift_of(gm), bits_of(gm));
      p[2] = scale_bits((v & bm) >> shift_of(bm), bits_of(bm));
      p[3] = 0xff;
    } else {
      uint32_t idx;
      if (bpp == 8) {
        idx = row[x];
      } else if (bpp == 4) {
        idx = (x & 1) ? (row[x >> 1] & 0x0f) : (row[x >> 1] >> 4);
      } else {
        idx = (row[x >> 3] >> (7 - (x & 7))) & 1;
      }
      if (idx >= ncolors) idx = ncolors - 1; /* 调色板没这么多项：不夹就读到表外 */
      p[0] = palette_at(colors, idx, 0);
      p[1] = palette_at(colors, idx, 1);
      p[2] = palette_at(colors, idx, 2);
      p[3] = 0xff;
    }
  }
}

static bitmap_t* bitmap_from_dib(const uint8_t* mem, size_t n) {
  const BITMAPINFOHEADER* h;
  uint32_t hdr;
  int32_t w, hh, y;
  bool_t topdown;
  uint16_t bpp;
  uint32_t comp;
  size_t stride;
  const uint8_t* colors;
  const uint8_t* pixels;
  uint32_t rm = 0, gm = 0, bm = 0, am = 0;
  bitmap_t* b;
  uint8_t* dst;
  uint32_t ncolors = 0;
  size_t pixel_extra = 0;

  if (mem == NULL || n < sizeof(BITMAPINFOHEADER)) return NULL;
  h = (const BITMAPINFOHEADER*)mem;
  hdr = h->biSize;
  if (hdr < sizeof(BITMAPINFOHEADER) || hdr > n) return NULL;
  w = h->biWidth;
  hh = h->biHeight;
  topdown = hh < 0;
  if (hh < 0) hh = -hh;
  bpp = h->biBitCount;
  comp = h->biCompression;
  if (w <= 0 || hh <= 0 || w > 16384 || hh > 16384) return NULL;
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
    log_debug("piGui: 剪贴板图片位深 %u 不支持\n", bpp);
    return NULL;
  }
  if (comp != BI_RGB && comp != BI_BITFIELDS) {
    log_debug("piGui: 剪贴板图片压缩方式 %u 不支持\n", comp);
    return NULL;
  }

  stride = ((size_t)w * bpp + 31) / 32 * 4;
  colors = mem + hdr;
  ncolors = (bpp <= 8) ? (h->biClrUsed != 0 ? h->biClrUsed : (1u << bpp)) : 0;
  pixel_extra = 0;
  if (comp == BI_BITFIELDS && (bpp == 16 || bpp == 32)) {
    if (hdr >= 108 /* BITMAPV4/V5：RGBA 掩码就在头里偏移 40 处，不是头后面 */) {
      rm = *(const uint32_t*)(mem + 40);
      gm = *(const uint32_t*)(mem + 44);
      bm = *(const uint32_t*)(mem + 48);
      am = *(const uint32_t*)(mem + 52);
      /* 有些 Windows 剪贴板来源（实测 .NET Clipboard.SetImage 的 CF_DIBV5）在
         V4/V5 头后面又重复跟了 12 字节 RGB 掩码，然后才是像素；总长度比
         hdr + stride*h 多 12。以前这里 pixel_extra 一直为 0，像素指针少跳
         12 字节 → 每行整体右移 3 像素、行首还会卷到上一行内容，保存出来的
         粘贴截图颜色/位置都错。按内容核对确实是那三个掩码才跳，避免误伤
         带尾部对齐填充的正常 DIB。 */
      if ((size_t)hdr + 12 + stride * (size_t)hh <= n &&
          *(const uint32_t*)(mem + hdr) == rm &&
          *(const uint32_t*)(mem + hdr + 4) == gm &&
          *(const uint32_t*)(mem + hdr + 8) == bm) {
        pixel_extra = 12;
      }
    } else {
      if ((size_t)hdr + 12 > n) return NULL;
      rm = *(const uint32_t*)(mem + hdr + 0);
      gm = *(const uint32_t*)(mem + hdr + 4);
      bm = *(const uint32_t*)(mem + hdr + 8);
      if (bpp == 32) am = 0xff000000u;
      /* BI_BITFIELDS（旧式 40 字节头）：掩码占头后 12 字节，像素得跳过它们 */
      pixel_extra = 12;
    }
  } else if (bpp == 16) {
    rm = 0x7C00u;
    gm = 0x03E0u; /* 以前写成 0x003E：绿色通道全毁 */
    bm = 0x001Fu;
  }
  pixels = colors + (bpp <= 8 ? (size_t)ncolors * 4 : 0) + pixel_extra;
  if ((size_t)(pixels - mem) + stride * (size_t)hh > n) {
    log_debug("piGui: 剪贴板图片数据不完整：要 %u 只有 %u\n", (uint32_t)(stride * (size_t)hh),
              (uint32_t)n);
    return NULL;
  }

  b = bitmap_create_ex(w, hh, 0, BITMAP_FMT_RGBA8888);
  return_value_if_fail(b != NULL, NULL);
  dst = bitmap_lock_buffer_for_write(b);
  if (dst == NULL) {
    bitmap_destroy(b);
    return NULL;
  }
  for (y = 0; y < hh; y++) {
    const uint8_t* row = pixels + (size_t)(topdown ? y : (hh - 1 - y)) * stride;
    dib_row(row, w, bpp, comp, colors, ncolors, rm, gm, bm, am, dst + (size_t)y * b->line_length);
  }

  /* GDI 位图的 alpha 全是 0（不是真透明）。全 0 就当不透明，否则截图存出来一片空白。
     真带透明的（CF_DIBV5）里面有非 0 alpha，走原值。 */
  if (bpp == 32) {
    bool_t any = FALSE;
    int32_t i, y2;
    for (y2 = 0; y2 < hh && !any; y2++) {
      const uint8_t* p = dst + (size_t)y2 * b->line_length;
      for (i = 0; i < w; i++) {
        if (p[i * 4 + 3] != 0) {
          any = TRUE;
          break;
        }
      }
    }
    if (!any) {
      for (y2 = 0; y2 < hh; y2++) {
        uint8_t* p = dst + (size_t)y2 * b->line_length;
        for (i = 0; i < w; i++) p[i * 4 + 3] = 0xff;
      }
    }
  }
  bitmap_unlock_buffer(b); /* 得排在上面改完 dst 之后：提前解锁后再写就是野指针 */
  return b;
}

static bitmap_t* bitmap_from_hbitmap(HBITMAP hbmp) {
  BITMAP bm;
  BITMAPINFO bi;
  HDC dc;
  size_t stride;
  size_t pix;
  uint8_t* buf = NULL;
  bitmap_t* out = NULL;
  if (hbmp == NULL) return NULL;
  if (GetObjectW(hbmp, sizeof(bm), &bm) == 0) return NULL;
  if (bm.bmWidth <= 0 || bm.bmHeight <= 0) return NULL;
  if (bm.bmWidth > 16384 || bm.bmHeight > 16384) {
    log_debug("piGui: 剪贴板图片太大 %dx%d，不接\n", bm.bmWidth, bm.bmHeight);
    return NULL;
  }
  /* GetDIBits 按 biBitCount=32 写：每像素 4 字节，行 4 字节对齐。以前按 1 字节/像素
     算只分了约 1/4，GetDIBits 必堆溢出。 */
  stride = ((size_t)bm.bmWidth * 4 + 3) / 4 * 4;
  pix = stride * (size_t)bm.bmHeight;
  buf = (uint8_t*)TKMEM_ALLOC(sizeof(BITMAPINFOHEADER) + pix);
  if (buf == NULL) return NULL;
  memset(&bi, 0, sizeof(bi)); /* 不零初始化：biSizeImage/biClrUsed 留着栈上垃圾 */
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = bm.bmWidth;
  bi.bmiHeader.biHeight = -bm.bmHeight; /* top-down */
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  bi.bmiHeader.biSizeImage = (DWORD)pix;
  /* bitmap_from_dib 读的是 buf 里的头：不拷进去 biSize=0 必失败 */
  memcpy(buf, &bi.bmiHeader, sizeof(BITMAPINFOHEADER));
  dc = GetDC(NULL);
  if (dc == NULL) {
    TKMEM_FREE(buf);
    log_debug("piGui: 剪贴板 HBITMAP 转 DIB：拿不到 DC\n");
    return NULL;
  }
  if (GetDIBits(dc, hbmp, 0, (UINT)bm.bmHeight, buf + sizeof(BITMAPINFOHEADER), &bi,
                DIB_RGB_COLORS) == 0) {
    ReleaseDC(NULL, dc);
    TKMEM_FREE(buf);
    log_debug("piGui: 剪贴板 HBITMAP 转 DIB 失败\n");
    return NULL;
  }
  ReleaseDC(NULL, dc);
  out = bitmap_from_dib(buf, sizeof(BITMAPINFOHEADER) + pix);
  TKMEM_FREE(buf);
  return out;
}


static bool_t fmt_available(UINT fmt) {
  return IsClipboardFormatAvailable(fmt) ? TRUE : FALSE;
}

static ret_t clip_board_sdl_get_files(clip_board_t* cl, darray_t* files) {
  HDROP hd = NULL;
  UINT i, total;
  (void)cl;
  if (!fmt_available(CF_HDROP)) return RET_NOT_FOUND;
  if (!OpenClipboard(NULL)) return RET_FAIL;
  hd = (HDROP)GetClipboardData(CF_HDROP);
  if (hd == NULL) {
    CloseClipboard();
    return RET_NOT_FOUND;
  }
  total = DragQueryFileW(hd, 0xFFFFFFFF, NULL, 0);
  for (i = 0; i < total; i++) {
    UINT len = DragQueryFileW(hd, i, NULL, 0);
    wchar_t* buf;
    if (len == 0) continue;
    buf = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (size_t)(len + 1));
    if (buf == NULL) continue;
    if (DragQueryFileW(hd, i, buf, len + 1) != 0) {
      char* path = tk_utf8_dup_utf16(buf, -1);
      if (path != NULL) {
        if (darray_push(files, path) != RET_OK) TKMEM_FREE(path);
      }
    }
    TKMEM_FREE(buf);
  }
  CloseClipboard();
  return files->size > 0 ? RET_OK : RET_NOT_FOUND;
}

static bitmap_t* clip_board_sdl_get_image(clip_board_t* cl) {
  HANDLE h;
  bitmap_t* b = NULL;
  (void)cl;
  if (!fmt_available(CF_DIBV5) && !fmt_available(CF_DIB) && !fmt_available(CF_BITMAP)) {
    return NULL;
  }
  if (!OpenClipboard(NULL)) return NULL;
  h = GetClipboardData(CF_DIBV5);
  if (h != NULL) {
    uint8_t* mem = (uint8_t*)GlobalLock(h);
    if (mem != NULL) {
      b = bitmap_from_dib(mem, (size_t)GlobalSize(h));
      GlobalUnlock(h);
    }
  }
  if (b == NULL) {
    h = GetClipboardData(CF_DIB);
    if (h != NULL) {
      uint8_t* mem = (uint8_t*)GlobalLock(h);
      if (mem != NULL) {
        b = bitmap_from_dib(mem, (size_t)GlobalSize(h));
        GlobalUnlock(h);
      }
    }
  }
  if (b == NULL && fmt_available(CF_BITMAP)) {
    b = bitmap_from_hbitmap((HBITMAP)GetClipboardData(CF_BITMAP));
  }
  CloseClipboard();
  return b;
}

#elif defined(__linux__)

static bool_t clip_buf_has(const str_t* out, const char* tok) {
  size_t tl;
  size_t i;
  if (out == NULL || out->str == NULL || out->size == 0 || tok == NULL) return FALSE;
  tl = strlen(tok);
  if (tl == 0 || out->size < tl) return FALSE;
  for (i = 0; i + tl <= out->size; i++) {
    if (memcmp(out->str + i, tok, tl) == 0) return TRUE;
  }
  return FALSE;
}

static bool_t clip_linux_cmd(const char* name, char* const* args, str_t* out, int32_t timeout_ms) {
  char* exe = platform_find_in_path(name);
  char* argv[12];
  int k = 0;
  int i = 0;
  int32_t code = -1;
  bool_t ok = FALSE;
  if (exe == NULL) return FALSE;
  argv[k++] = exe;
  while (args != NULL && args[i] != NULL && k < 11) argv[k++] = (char*)args[i++];
  argv[k] = NULL;
  if (tk_process_run(NULL, argv, NULL, 0, out, timeout_ms, &code) == RET_OK && code == 0) {
    ok = TRUE;
  }
  TKMEM_FREE(exe);
  return ok;
}

static bool_t clip_linux_types(str_t* out) {
  bool_t ok = FALSE;
  char* wl = platform_get_env("WAYLAND_DISPLAY");
  if (wl != NULL && wl[0] != '\0') {
    char* args[] = {(char*)"--list-types", NULL};
    ok = clip_linux_cmd("wl-paste", args, out, 2000) && out->size > 0;
  }
  TKMEM_FREE(wl);
  if (!ok) {
    char* args[] = {(char*)"-selection", (char*)"clipboard", (char*)"-t", (char*)"TARGETS",
                    (char*)"-o", NULL};
    ok = clip_linux_cmd("xclip", args, out, 2000) && out->size > 0;
  }
  return ok;
}

static bool_t clip_linux_get(const char* mime, str_t* out) {
  str_t types;
  bool_t ok = FALSE;
  str_init(&types, 128);
  if (!clip_linux_types(&types)) {
    str_reset(&types);
    return FALSE;
  }
  if (!clip_buf_has(&types, mime)) {
    str_reset(&types);
    return FALSE;
  }
  str_reset(&types);
  {
    char* wl = platform_get_env("WAYLAND_DISPLAY");
    if (wl != NULL && wl[0] != '\0') {
      char* args[] = {(char*)"--type", (char*)mime, (char*)"--no-newline", NULL};
      ok = clip_linux_cmd("wl-paste", args, out, 5000) && out->size > 0;
    }
    TKMEM_FREE(wl);
  }
  if (!ok) {
    char* args[] = {(char*)"-selection", (char*)"clipboard", (char*)"-t", (char*)mime,
                    (char*)"-o", NULL};
    ok = clip_linux_cmd("xclip", args, out, 5000) && out->size > 0;
  }
  return ok;
}

static int clip_hex_val(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* file:///home/a%20b.png -> /home/a b.png */
static char* clip_uri_to_path(const char* uri) {
  const char* p;
  str_t out;
  if (uri == NULL || strncmp(uri, "file://", 7) != 0) return NULL;
  p = uri + 7;
  if (strncmp(p, "localhost/", 10) == 0) {
    p += 9;
  } else if (*p != '/') {
    const char* slash = strchr(p, '/');
    if (slash == NULL) return NULL;
    p = slash;
  }
  str_init(&out, 64);
  while (*p != '\0') {
    int h1, h2;
    if (*p == '%' && (h1 = clip_hex_val((unsigned char)p[1])) >= 0 &&
        (h2 = clip_hex_val((unsigned char)p[2])) >= 0) {
      str_append_char(&out, (char)((h1 << 4) | h2));
      p += 3;
    } else {
      str_append_char(&out, *p);
      p++;
    }
  }
  {
    char* path = out.str == NULL ? NULL : tk_strdup(out.str);
    str_reset(&out);
    return path;
  }
}

static ret_t clip_board_sdl_get_files(clip_board_t* cl, darray_t* files) {
  str_t buf;
  bool_t ok = FALSE;
  (void)cl;
  str_init(&buf, 256);
  ok = clip_linux_get("text/uri-list", &buf);
  if (ok) {
    const char* p = buf.str;
    const size_t len = buf.size;
    size_t i = 0;
    while (i < len) {
      size_t start = i;
      while (i < len && p[i] != '\n' && p[i] != '\r' && p[i] != '\0') i++;
      if (i > start) {
        char* uri = (char*)TKMEM_ALLOC(i - start + 1);
        if (uri != NULL) {
          char* path;
          memcpy(uri, p + start, i - start);
          uri[i - start] = '\0';
          path = clip_uri_to_path(uri);
          TKMEM_FREE(uri);
          if (path != NULL) {
            if (darray_push(files, path) != RET_OK) TKMEM_FREE(path);
          }
        }
      }
      while (i < len && (p[i] == '\n' || p[i] == '\r' || p[i] == '\0')) i++;
    }
  }
  str_reset(&buf);
  return files->size > 0 ? RET_OK : RET_NOT_FOUND;
}

static bitmap_t* bitmap_from_image_bytes(uint16_t subtype, const char* data, uint32_t size) {
  asset_info_t* info = NULL;
  bitmap_t* bmp = NULL;
  if (data == NULL || size == 0) return NULL;
  info = asset_info_create(ASSET_TYPE_IMAGE, subtype, "clipboard", (int32_t)size);
  if (info == NULL) return NULL;
  memcpy((void*)info->data, data, size);
  bmp = bitmap_create();
  if (bmp != NULL) {
    if (image_loader_load_image(info, bmp) != RET_OK) {
      bitmap_destroy(bmp);
      bmp = NULL;
    }
  }
  asset_info_unref(info);
  return bmp;
}

static bitmap_t* clip_board_sdl_get_image(clip_board_t* cl) {
  static const struct {
    const char* mime;
    uint16_t subtype;
  } imgs[] = {{"image/png", ASSET_TYPE_IMAGE_PNG},
              {"image/jpeg", ASSET_TYPE_IMAGE_JPG},
              {"image/bmp", ASSET_TYPE_IMAGE_BMP},
              {"image/gif", ASSET_TYPE_IMAGE_GIF},
              {NULL, 0}};
  int32_t k;
  (void)cl;
  for (k = 0; imgs[k].mime != NULL; k++) {
    str_t buf;
    bitmap_t* bmp = NULL;
    str_init(&buf, 1024);
    if (clip_linux_get(imgs[k].mime, &buf) && buf.size > 0) {
      bmp = bitmap_from_image_bytes(imgs[k].subtype, buf.str, buf.size);
    }
    str_reset(&buf);
    if (bmp != NULL) return bmp;
  }
  return NULL;
}

#else

static ret_t clip_board_sdl_get_files(clip_board_t* cl, darray_t* files) {
  (void)cl;
  (void)files;
  return RET_NOT_FOUND;
}

static bitmap_t* clip_board_sdl_get_image(clip_board_t* cl) {
  (void)cl;
  return NULL;
}

#endif

static ret_t clip_board_sdl_destroy(clip_board_t* cl) {
  clip_board_sdl_t* clip_board = (clip_board_sdl_t*)cl;

  str_reset(&(clip_board->str));
  TKMEM_FREE(clip_board);

  return RET_OK;
}

static const clip_board_vtable_t s_clip_board_sdl_vtable = {.clear = clip_board_sdl_clear,
                                                            .set_data = clip_board_sdl_set_data,
                                                            .get_data = clip_board_sdl_get_data,
                                                            .destroy = clip_board_sdl_destroy,
                                                            .get_files = clip_board_sdl_get_files,
                                                            .get_image = clip_board_sdl_get_image};

clip_board_t* clip_board_sdl_create(void) {
  clip_board_sdl_t* cl = TKMEM_ZALLOC(clip_board_sdl_t);
  return_value_if_fail(cl != NULL, NULL);

  str_init(&cl->str, 0);
  cl->clip_board.vt = &s_clip_board_sdl_vtable;

  return (clip_board_t*)cl;
}

#endif /*WITH_SDL*/
