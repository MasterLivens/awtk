/**
 * File:   font_loader_hb_ft.c
 * Author: AWTK Develop Team
 * Brief:  freetype font loader
 *
 * Copyright (c) 2018 - 2025  Guangzhou ZHIYUAN Electronics Co.,Ltd.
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
 * 2025-03-10 Zhao Yingjian <zhaoyingjian@zlg.cn> created
 *
 */

#include "tkc/mem.h"
#include "base/bidi.h"
#include "tkc/utils.h"
#include "base/types_def.h"
#include "base/glyph_cache.h"
#include "harfbuzz/harfbuzz_tools.h"
#include "font_loader/font_loader_unicode.h"

#if defined(WITH_FT_FONT) && \
    (defined(WITH_HARFBUZZ_DATA_TEXT_SHAPING) || defined(WITH_HARFBUZZ_TEXT_SHAPING))
#include "font_loader/font_loader_harfbuzz_freetype.h"
#include "3rd/harfbuzz/hb.h"

#ifdef WITH_HARFBUZZ_TEXT_SHAPING
#include "harfbuzz/harfbuzz_loader.h"
#elif defined(WITH_HARFBUZZ_DATA_TEXT_SHAPING)
#include "harfbuzz/harfbuzz_data_loader.h"
#endif /* WITH_HARFBUZZ_DATA_TEXT_SHAPING */

#ifdef USE_SYSTEM_FREETYPE
#include <ft2build.h>
#include <freetype/freetype.h>
#include <freetype/ftglyph.h>
#include <freetype/ftpfr.h>
#include <freetype/ftadvanc.h>
#else
#ifdef WIN32
#undef interface
#endif /*WIN32*/
/*3rd/freetype_single_header/freetype.h*/
#include "freetype_single_header/freetype.h"
#endif /*USE_SYSTEM_FREETYPE*/

typedef struct _hb_str_t {
  uint32_t cur_gid;
  uint32_t cur_index;
  hb_info_t* hb_info;
} hb_str_t;

typedef struct {
  FT_Face face;
  FT_Library library;
} ft_fontinfo;

typedef struct _font_ft_t {
  font_t base;
  ft_fontinfo ft_font;
  glyph_cache_t* cache;
  bool_t mono;
#ifdef WITH_HARFBUZZ_TEXT_SHAPING
  hb_blob_t* blob;
  hb_face_t* face;
  hb_font_t* font;
#endif /*WITH_HARFBUZZ_TEXT_SHAPING*/
} font_ft_t;

typedef struct _glyph_ft_t {
  glyph_t glyph;
  void* handle;
} glyph_ft_t;

static glyph_ft_t* glyph_ft_create(void) {
  return TKMEM_ZALLOC(glyph_ft_t);
}

static ret_t glyph_ft_destory(glyph_ft_t* g) {
  return_value_if_fail(g != NULL, RET_BAD_PARAMS);

  if (g->handle != NULL) {
    FT_Done_Glyph((FT_Glyph)g->handle);
  }

  TKMEM_FREE(g);

  return RET_OK;
}

static ret_t font_hb_ft_destroy_glyph_data(void* data);

static ret_t font_hb_ft_copy_glyph_data(const FT_Bitmap* bitmap, glyph_t* g) {
  int pitch = 0;
  int rows = 0;
  uint32_t size = 0;
  const uint8_t* src = NULL;

  return_value_if_fail(bitmap != NULL && g != NULL && bitmap->buffer != NULL, RET_BAD_PARAMS);
  return_value_if_fail(bitmap->rows > 0, RET_BAD_PARAMS);

  rows = (int)bitmap->rows;
  pitch = bitmap->pitch;
  src = bitmap->buffer;
  if (pitch < 0) {
    src += (rows - 1) * pitch;
    pitch = -pitch;
  }

  size = (uint32_t)pitch * bitmap->rows;
  return_value_if_fail(size > 0, RET_BAD_PARAMS);

  g->pitch = (uint8_t)pitch;
  g->data = TKMEM_ALLOC(size);
  return_value_if_fail(g->data != NULL, RET_OOM);
  memcpy((void*)g->data, src, size);

  return RET_OK;
}

static bool_t font_hb_ft_match(font_t* f, const char* name, font_size_t font_size) {
  (void)font_size;
  return (name == NULL || strcmp(name, f->name) == 0);
}

static FT_F26Dot6 font_hb_ft_get_char_size(FT_Face face, font_size_t font_size) {
  float_t pixel_size = font_size;
  long font_height = face != NULL ? face->ascender - face->descender : 0;

  return_value_if_fail(face != NULL && face->units_per_EM > 0 && font_height > 0,
                       (FT_F26Dot6)font_size * 64);

  // stb 将 font_size 视为 ascent-descent 的像素高度，这里换算成等价的 EM 像素。
  pixel_size = ((float_t)font_size * face->units_per_EM) / font_height;

  return (FT_F26Dot6)tk_roundi(pixel_size * 64);
}

static void font_hb_ft_apply_hb_info(glyph_t* g, const hb_info_t* info, float_t scale) {
  return_if_fail(g != NULL);

  if (info != NULL) {
    g->x += (int16_t)(info->x_offset * scale);
    g->y -= (int16_t)(info->y_offset * scale);
    g->bidi_type = info->bidi_type;
    g->advance = (int16_t)tk_roundi(info->x_advance * scale);
  }
  return;
}

static ret_t font_hb_ft_get_glyph_impl(font_t* f, uint32_t c, font_size_t font_size,
                                       hb_str_t* hb_str, glyph_t* g,
                                       bool_t add_glyph_cache) {
  FT_Glyph glyph;
  FT_GlyphSlot glyf;
  FT_Error ft_ret = FT_Err_Ok;
  font_ft_t* font = (font_ft_t*)f;
  ft_fontinfo* sf = &(font->ft_font);
  /* FT_LOAD_NO_BITMAP：字体里带内嵌点阵时（比如 simsun 在 16px）FT 会返回 1bit 位图，
   * 而 glyph_t 的位图按 8bit alpha 交给渲染层（nanovg/fontstash 只认 8bit），会糊成噪点。
   * 统一按轮廓 8bit 反锯齿光栅化，避免这条路径。
   * 但纯点阵字体（没有轮廓）和单色模式靠的就是这份内嵌位图，不能加。 */
  uint32_t flags = FT_LOAD_DEFAULT | FT_LOAD_RENDER | FT_LOAD_NO_AUTOHINT;

  /* glyph_t 是调用方栈上的：加载失败时不能把未初始化的 data 指针留回去。 */
  g->data = NULL;

  if (!font->mono && FT_IS_SCALABLE(sf->face)) {
    flags |= FT_LOAD_NO_BITMAP;
  }

  if (font->mono) {
    flags |= FT_LOAD_TARGET_MONO;
  }

  FT_Set_Char_Size(sf->face, 0, font_hb_ft_get_char_size(sf->face, font_size), 0, 72);
  if (hb_str != NULL && hb_str->hb_info != NULL) {
    ft_ret = FT_Load_Glyph(sf->face, hb_str->cur_gid, flags);
  } else {
    ft_ret = FT_Load_Char(sf->face, c, flags);
  }

  if (!ft_ret) {
    FT_Error glyph_ret;
    glyf = sf->face->glyph;
    glyph_ret = FT_Get_Glyph(glyf, &glyph);
    if (glyph_ret == FT_Err_Ok && glyph->format == FT_GLYPH_FORMAT_BITMAP) {
      /* 位图要从 FT_Glyph 自己的 FT_BitmapGlyph 里取：FT_Get_Glyph 有时是所有权转移
         （普通轮廓，地址和 slot 相同），有时是拷贝（纯点阵字体，没有 FT_GLYPH_OWN_BITMAP），
         后者 slot 里的 buffer 下一次 FT_Load_Glyph 就会被覆盖，不能缓存它。 */
      FT_BitmapGlyph bglyph = (FT_BitmapGlyph)glyph;
      const FT_Bitmap* bmp = &bglyph->bitmap;

      g->format = GLYPH_FMT_ALPHA;
      g->h = bmp->rows;
      g->w = bmp->width;
      g->pitch = bmp->pitch;
      g->x = bglyph->left;
      g->y = -bglyph->top;
      g->data = bmp->buffer;
      g->advance = glyf->metrics.horiAdvance / 64;

      if (hb_str != NULL) {
        g->glyph_index = hb_str->cur_gid;
      } else {
        g->glyph_index = FT_Get_Char_Index(sf->face, c);
      }

      if (g->data != NULL) {
        if (bmp->pixel_mode == FT_PIXEL_MODE_MONO) {
          g->format = GLYPH_FMT_MONO;
        }

        if (add_glyph_cache) {
          glyph_ft_t* g_ft = glyph_ft_create();
          if (g_ft != NULL) {
            g_ft->glyph = *g;
            g_ft->handle = glyph;
            if (glyph_cache_add(font->cache, c, font_size, (glyph_t*)(g_ft)) != RET_OK) {
              TKMEM_FREE(g_ft);
              g_ft = NULL;
            }
          }

          if (g_ft == NULL) {
            FT_Done_Glyph(glyph);
            log_warn("out of memory\n");
            g->data = NULL;
          }
        } else {
          ret_t copy_ret = font_hb_ft_copy_glyph_data(bmp, g);
          FT_Done_Glyph(glyph);
          if (copy_ret != RET_OK) {
            g->data = NULL;
          }
        }
      } else {
        FT_Done_Glyph(glyph);
      }
    } else {
      if (glyph_ret == FT_Err_Ok) FT_Done_Glyph(glyph);
      /* 空格这类没有位图的字形 buffer == NULL，但 advance 仍然有效，不能丢 */
      g->advance = glyf->metrics.horiAdvance / 64;
      if (hb_str != NULL) {
        g->glyph_index = hb_str->cur_gid;
      } else {
        g->glyph_index = FT_Get_Char_Index(sf->face, c);
      }
    }
  }

  return g->data != NULL ? RET_OK : RET_NOT_FOUND;
}

static ret_t font_hb_ft_get_glyph(font_t* f, wchar_t c, font_size_t font_size, glyph_t* g) {
  font_ft_t* font = (font_ft_t*)f;
  if (glyph_cache_lookup(font->cache, c, font_size, g) == RET_OK) {
    return RET_OK;
  }
  return font_hb_ft_get_glyph_impl(f, c, font_size, NULL, g, TRUE);
}

/* 从 font->cache 里拿到的 glyph_t 的 data 指针归缓存所有（由 FT_Glyph 句柄持有），
   而 glyphs_deinit 会逐个 free glyphs->glyphs[i].data，所以命中缓存后必须拷贝一份位图。 */
static ret_t font_hb_ft_clone_glyph(const glyph_t* src, glyph_t* dst) {
  size_t size = 0;
  uint32_t pitch = 0;
  return_value_if_fail(src != NULL && dst != NULL, RET_BAD_PARAMS);
  *dst = *src;
  dst->data = NULL;
  if (src->data != NULL && src->h > 0) {
    pitch = src->pitch != 0 ? src->pitch : src->w;
    size = (size_t)pitch * src->h;
    if (size > 0) {
      dst->data = TKMEM_ALLOC(size);
      return_value_if_fail(dst->data != NULL, RET_OOM);
      memcpy((void*)dst->data, src->data, size);
    }
  }
  return RET_OK;
}

/* 整形路径的缓存键：用 glyph index（高 bit 标记），和非整形路径按码点的键区分开，
   避免同一个字的两种键撞在一起。 */
#define FONT_HB_FT_GID_KEY(gid) (0x80000000u | ((uint32_t)(gid) & 0x7fffffffu))

static ret_t font_hb_ft_init_glyphs(font_t* f, glyphs_t* glyphs, const wchar_t* str,
                                    uint32_t len, font_size_t font_size,
                                    font_raster_params_t* params) {
  bidi_t b;
  ret_t ret = RET_FAIL;
  uint32_t c = 0;
  uint32_t i = 0;
  uint32_t visual_index = 0;
  uint32_t logical_index = 0;
  uint32_t code_unit_count = 0;
  uint32_t glyph_index = 0;
  hb_str_t hb_str = {0};
  uint32_t glyph_count = 0;
  hb_info_t* hb_info = NULL;
  font_ft_t* font = (font_ft_t*)f;
  font_vmetrics_t vmetrics = font_get_vmetrics(f, font_size);
  float_t scale =
      ((float_t)font_size / (font->ft_font.face->ascender - font->ft_font.face->descender));

  if (params->shaping) {
#ifdef WITH_HARFBUZZ_DATA_TEXT_SHAPING
    hb_str_info_t* str_info =
        harfbuzz_data_loader_find_info(harfbuzz_data_loader(), f->name, str, len);
    if (str_info != NULL) {
      ret = glyphs_init(glyphs, (wchar_t*)str_info->str, str_info->hb_info_size, len, TRUE,
                        font_size, &vmetrics);
      return_value_if_fail(ret == RET_OK, RET_FAIL);
      glyphs->font = f;
      glyphs->destroy_glyph = font_hb_ft_destroy_glyph_data;
      hb_info = str_info->hb_info;
      hb_str.hb_info = str_info->hb_info;
      glyph_count = str_info->hb_info_size;
#elif defined(WITH_HARFBUZZ_TEXT_SHAPING)
    hb_info = harfbuzz_shape_text(str, len, f->name, &glyph_count, font->font);
    // 构造glyphs_t对象
    if (hb_info != NULL && glyph_count > 0) {
      ret = glyphs_init(glyphs, (wchar_t*)str, glyph_count, len, TRUE, font_size, &vmetrics);
      if (ret != RET_OK) {
        harfbuzz_shape_text_destroy(hb_info);
        return RET_FAIL;
      }
      glyphs->font = f;
      glyphs->destroy_glyph = font_hb_ft_destroy_glyph_data;
      hb_str.hb_info = hb_info;
#endif /* WITH_HARFBUZZ_DATA_TEXT_SHAPING */
      for (i = 0; i < glyph_count; ++i) {
        uint32_t cluster = hb_info[i].cluster;
        wchar_t c = cluster < len ? str[cluster] : 0;
        uint32_t key = FONT_HB_FT_GID_KEY(hb_info[i].glyphid);
        glyph_t cached;
        glyph_t* g = &glyphs->glyphs[i];
        memset(&cached, 0, sizeof(cached));
        hb_str.cur_index = i;
        hb_str.cur_gid = hb_info[i].glyphid;
        /* 先查字体自带的字形缓存：以前这里直接调 get_glyph_impl(..., FALSE)，每次都走
           FreeType 重新光栅化+hinting（TT_RunIns），而 harfbuzz 这个构建下 label 每画一遍
           就要初始化整段文字的字形，长文本/流式刷新时主线程就满在 FreeType 里了。 */
        if (glyph_cache_lookup(font->cache, key, font_size, &cached) == RET_OK) {
          if (font_hb_ft_clone_glyph(&cached, g) != RET_OK) {
            g->w = 0;
            g->h = 0;
          }
        } else {
          /* 无位图字形（空格等）返回 RET_NOT_FOUND，但 cached.advance/x/y 已填好，
             仍要拷过去（失败只清位图尺寸，别把 advance 清零）。 */
          ret_t gr = font_hb_ft_get_glyph_impl(f, key, font_size, &hb_str, &cached, TRUE);
          if (font_hb_ft_clone_glyph(&cached, g) != RET_OK || gr != RET_OK) {
            g->w = 0;
            g->h = 0;
          }
        }
        // 同一个 glyph 在不同字符上的 offset/advance 可能不同，不能随位图一起缓存。
        font_hb_ft_apply_hb_info(&glyphs->glyphs[i], &hb_info[i], scale);
      }
      ret = RET_OK;
    }
  }
  if (!params->shaping || hb_info == NULL) {
    bidi_init(&b, FALSE, TRUE, params->bidi_type);
    if (bidi_log2vis(&b, str, len) == RET_OK) {
      ret = glyphs_init(glyphs, (wchar_t*)str, b.vis_str_size, len, TRUE, font_size, &vmetrics);
      goto_error_if_fail(ret == RET_OK);
      glyphs->font = f;
      glyphs->destroy_glyph = font_hb_ft_destroy_glyph_data;
      ret = RET_FAIL;

      for (visual_index = 0; visual_index < b.vis_str_size;
           visual_index += code_unit_count, glyph_index++) {
        glyph_t* g = NULL;
        logical_index =
            b.positions_V_to_L != NULL ? (uint32_t)b.positions_V_to_L[visual_index] : visual_index;
        c = font_loader_get_codepoint(str, len, &logical_index, &code_unit_count);
        goto_error_if_fail(logical_index < len && code_unit_count > 0 &&
                           visual_index + code_unit_count <= b.vis_str_size &&
                           glyph_index < glyphs->length);

        for (i = 0; i < code_unit_count; i++) {
          glyphs->l2v_maps[logical_index + i] = (int32_t)glyph_index;
        }
        glyphs->v2l_maps[glyph_index] = (int32_t)logical_index;

        g = &glyphs->glyphs[glyph_index];
        {
          glyph_t cached;
          memset(&cached, 0, sizeof(cached));
          if (glyph_cache_lookup(font->cache, c, font_size, &cached) == RET_OK) {
            if (font_hb_ft_clone_glyph(&cached, g) != RET_OK) {
              g->w = 0;
              g->h = 0;
            }
          } else {
            /* 同上：RET_NOT_FOUND（空格等无位图字形）时保留 cached.advance */
            ret_t gr = font_hb_ft_get_glyph_impl(f, c, font_size, NULL, &cached, TRUE);
            if (font_hb_ft_clone_glyph(&cached, g) != RET_OK || gr != RET_OK) {
              g->w = 0;
              g->h = 0;
            }
          }
        }
        // chr只有16位，非BMP字符保存高代理，避免光标映射取到低代理。
        g->chr = (uint16_t)str[logical_index];
        g->str_count = code_unit_count;
        g->glyph_count = 1;
      }
      glyphs->length = glyph_index;
      ret = RET_OK;
    }

    bidi_deinit(&b);
  }

  // 设置maps表和字模的chr
  if (params->shaping && hb_info != NULL) {
    hb_set_hb_glyphs_chr(glyphs, hb_info, glyph_count);
    hb_set_glyphs_maps(glyphs, hb_info, glyph_count);
#if defined(WITH_HARFBUZZ_TEXT_SHAPING)
    harfbuzz_shape_text_destroy(hb_info);
#endif
  }

  return ret;
error:
  bidi_deinit(&b);
  glyphs_deinit(glyphs);
  return RET_FAIL;
}

static font_vmetrics_t font_hb_ft_get_vmetrics(font_t* f, font_size_t font_size) {
  int32_t height = 0;
  font_vmetrics_t vmetrics;
  font_ft_t* font = (font_ft_t*)f;
  ft_fontinfo* sf = &(font->ft_font);

  FT_Set_Char_Size(sf->face, 0, font_hb_ft_get_char_size(sf->face, font_size), 0, 72);

  height = FT_MulFix(sf->face->height, sf->face->size->metrics.y_scale);
  vmetrics.ascent = FT_MulFix(sf->face->ascender, sf->face->size->metrics.y_scale);
  vmetrics.descent = FT_MulFix(sf->face->descender, sf->face->size->metrics.y_scale);
  vmetrics.line_gap = height - (vmetrics.ascent - vmetrics.descent);

  vmetrics.font_ascender = sf->face->ascender;
  vmetrics.font_descender = sf->face->descender;
  vmetrics.units_per_em = sf->face->units_per_EM;

  vmetrics.ascent = vmetrics.ascent >> 6;
  vmetrics.descent = vmetrics.descent >> 6;
  vmetrics.line_gap = vmetrics.line_gap >> 6;

  return vmetrics;
}

static ret_t font_hb_ft_shrink_cache(font_t* f, uint32_t cache_nr) {
  font_ft_t* font = (font_ft_t*)f;

  return glyph_cache_shrink(font->cache, cache_nr);
}

static ret_t font_hb_ft_destroy(font_t* f) {
  font_ft_t* font = (font_ft_t*)f;

#ifdef WITH_HARFBUZZ_DATA_TEXT_SHAPING
  harfbuzz_data_loader_t* hb_loader = NULL;
  hb_loader = harfbuzz_data_loader();
  if (hb_loader != NULL) {
    if (hb_loader->refcount > 1) {
      harfbuzz_data_loader_unref(hb_loader);
    } else if (hb_loader->refcount == 1) {
      harfbuzz_data_loader_unref(hb_loader);
      harfbuzz_data_loader_set(NULL);
      hb_loader = NULL;
    }
  }
  log_debug("harfbuzz loader unref\n");
#endif /* WITH_HARFBUZZ_DATA_TEXT_SHAPING */

  glyph_cache_destroy(font->cache);
#ifdef WITH_HARFBUZZ_TEXT_SHAPING
  hb_font_destroy(font->font);
  hb_face_destroy(font->face);
  hb_blob_destroy(font->blob);
#endif /*WITH_HARFBUZZ_TEXT_SHAPING*/
  FT_Done_FreeType(font->ft_font.library);

  TKMEM_FREE(f);

  return RET_OK;
}

static ret_t destroy_glyph(void* data) {
  return glyph_ft_destory((glyph_ft_t*)(data));
}

static ret_t font_hb_ft_destroy_glyph_data(void* data) {
  glyph_t* g = (glyph_t*)data;
  if (g != NULL) {
    TKMEM_FREE(g->data);
    memset(g, 0x00, sizeof(glyph_t));
  }

  return RET_OK;
}

static font_t* font_hb_ft_create_ex(const char* name, const uint8_t* buff, uint32_t size,
                                    bool_t mono) {
  font_ft_t* f = NULL;
#ifdef WITH_HARFBUZZ_TEXT_SHAPING
  hb_blob_t* hb_blob = NULL;
  hb_face_t* hb_face = NULL;
  hb_font_t* hb_font = NULL;
#endif /*WITH_HARFBUZZ_TEXT_SHAPING*/
  return_value_if_fail(buff != NULL && name != NULL, NULL);

  f = TKMEM_ZALLOC(font_ft_t);
  return_value_if_fail(f != NULL, NULL);

  f->mono = mono;
  if (FT_Init_FreeType(&f->ft_font.library)) {
    TKMEM_FREE(f);
    return NULL;
  }

  if (FT_New_Memory_Face(f->ft_font.library, buff, size, 0, &f->ft_font.face)) {
    FT_Done_FreeType(f->ft_font.library);
    TKMEM_FREE(f);
    return NULL;
  }

  if (FT_Select_Charmap(f->ft_font.face, FT_ENCODING_UNICODE)) {
    FT_Select_Charmap(f->ft_font.face, FT_ENCODING_ADOBE_LATIN_1);
  }

  f->cache = glyph_cache_create(TK_GLYPH_CACHE_NR, destroy_glyph);
  if (f->cache == NULL) {
    FT_Done_FreeType(f->ft_font.library);
    TKMEM_FREE(f);
    return NULL;
  }
  f->base.match = font_hb_ft_match;
  f->base.destroy = font_hb_ft_destroy;
  f->base.get_glyph = font_hb_ft_get_glyph;
  f->base.init_glyphs = font_hb_ft_init_glyphs;
  f->base.get_vmetrics = font_hb_ft_get_vmetrics;
  f->base.shrink_cache = font_hb_ft_shrink_cache;
  f->base.desc = mono ? "mono(freetype)" : "truetype(freetype)";
#ifdef WITH_HARFBUZZ_TEXT_SHAPING
  hb_blob = hb_blob_create((const char*)buff, size, HB_MEMORY_MODE_READONLY, NULL, NULL);
  hb_face = hb_face_create(hb_blob, 0);
  hb_font = hb_font_create(hb_face);
  f->blob = hb_blob;
  f->face = hb_face;
  f->font = hb_font;
#endif /*WITH_HARFBUZZ_TEXT_SHAPING*/

  tk_strncpy(f->base.name, name, MAX_PATH);

  return &(f->base);
}

font_t* font_hb_ft_mono_create(const char* name, const uint8_t* buff, uint32_t size) {
  return font_hb_ft_create_ex(name, buff, size, TRUE);
}

font_t* font_hb_ft_create(const char* name, const uint8_t* buff, uint32_t size) {
#ifdef WITH_LCD_MONO
  return font_hb_ft_create_ex(name, buff, size, TRUE);
#else
  return font_hb_ft_create_ex(name, buff, size, FALSE);
#endif
}

static font_t* font_hb_ft_load(font_loader_t* loader, const char* name, const uint8_t* buff,
                               uint32_t buff_size) {
  (void)loader;
#ifdef WITH_HARFBUZZ_DATA_TEXT_SHAPING
  harfbuzz_data_loader_t* hb_loader = NULL;
  hb_loader = harfbuzz_data_loader_ref(harfbuzz_data_loader(), NULL);
  if (hb_loader != NULL) {
    if (harfbuzz_data_loader() == NULL) {
      harfbuzz_data_loader_set(hb_loader);
      log_debug("harfbuzz loader first ref\n");
    }
    log_debug("harfbuzz loader ref\n");
  }
#endif /* WITH_HARFBUZZ_DATA_TEXT_SHAPING */

  return font_hb_ft_create(name, buff, buff_size);
}

font_loader_t* font_loader_hb_ft(void) {
  static font_loader_t loader;
  loader.type = ASSET_TYPE_FONT_TTF;
  loader.load = font_hb_ft_load;

  return &loader;
}

static font_t* font_hb_ft_load_mono(font_loader_t* loader, const char* name, const uint8_t* buff,
                                    uint32_t buff_size) {
  (void)loader;

  return font_hb_ft_create_ex(name, buff, buff_size, TRUE);
}

font_loader_t* font_loader_hb_ft_mono(void) {
  static font_loader_t loader;
  loader.type = ASSET_TYPE_FONT_TTF;
  loader.load = font_hb_ft_load_mono;

  return &loader;
}
#else
font_loader_t* font_loader_hb_ft(void) {
  return NULL;
}

font_t* font_hb_ft_mono_create(const char* name, const uint8_t* buff, uint32_t size) {
  return NULL;
}

font_t* font_hb_ft_create(const char* name, const uint8_t* buff, uint32_t size) {
  return NULL;
}
#endif /*WITH_FT_FONT && (WITH_HARFBUZZ_DATA_TEXT_SHAPING || WITH_HARFBUZZ_TEXT_SHAPING)*/
