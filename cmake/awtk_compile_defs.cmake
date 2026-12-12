# Common compile definitions (mirrors awtk_config.py COMMON_CCFLAGS + branches).

function(awtk_apply_common_compile_definitions _target)
  if(AWTK_SDL_VERSION STREQUAL "3")
    target_compile_definitions(${_target} PRIVATE AWTK_SDL3=1)
  endif()

  # 字体引擎（对应 awtk_config.py 的 FONT_LOADER）
  if(AWTK_FONT_LOADER STREQUAL "freetype")
    set(_awtk_font_def WITH_FT_FONT=1)
  elseif(AWTK_FONT_LOADER STREQUAL "bitmap")
    set(_awtk_font_def WITH_BITMAP_FONT=1)
  else()
    set(_awtk_font_def WITH_STB_FONT=1)
  endif()

  # 文字排版（对应 awtk_config.py 的 TEXT_SHAPING）
  if(AWTK_TEXT_SHAPING STREQUAL "harfbuzz")
    set(_awtk_shaping_def WITH_HARFBUZZ_TEXT_SHAPING=1)
  elseif(AWTK_TEXT_SHAPING STREQUAL "harfbuzz_data")
    set(_awtk_shaping_def WITH_HARFBUZZ_DATA_TEXT_SHAPING=1)
  else()
    set(_awtk_shaping_def WITH_NO_TEXT_SHAPING=1)
  endif()

  # Match awtk_config.py: -DTK_ROOT as a C string literal for the repo root.
  cmake_path(NATIVE_PATH CMAKE_SOURCE_DIR NORMALIZE _tkr)
  string(REPLACE "\\" "\\\\" _tkr "${_tkr}")
  target_compile_options(${_target} PRIVATE "SHELL:-DTK_ROOT=\\\"${_tkr}\\\"")
  if(AWTK_BIDI_BACKEND STREQUAL "fribidi")
    set(_awtk_bidi_compile_def WITH_BIDI_FRIBIDI=1)
  else()
    set(_awtk_bidi_compile_def WITH_BIDI_SHEEN=1)
  endif()
  target_compile_definitions(${_target} PRIVATE
    WITH_MBEDTLS=1
    ENABLE_CURSOR=1
    WITH_TEXT_BIDI=1
    ${_awtk_bidi_compile_def}
    WITH_DATA_READER_WRITER=1
    WITH_EVENT_RECORDER_PLAYER=1
    WITH_ASSET_LOADER
    WITH_FS_RES
    WITH_ASSET_LOADER_ZIP
    STBTT_STATIC
    STB_IMAGE_STATIC
    WITH_STB_IMAGE
    WITH_VGCANVAS
    WITH_UNICODE_BREAK
    WITH_DESKTOP_STYLE
    WITH_SDL
    HAS_STDIO
    HAVE_STDIO_H
    HAS_GET_TIME_US64
    HAS_STD_MALLOC
    TK_MAX_MEM_BLOCK_NR=3
    WITH_RES_TOOLS
    WITH_MAIN_LOOP_CONSOLE=1
    ${_awtk_font_def}
    ${_awtk_shaping_def}
  )
  if(NOT AWTK_BIDI_BACKEND STREQUAL "fribidi")
    target_compile_definitions(${_target} PRIVATE SB_CONFIG_EXPERIMENTAL_TEXT_API=1)
  endif()

  if(AWTK_OPENGL_ANTIALIAS STREQUAL "HW")
    target_compile_definitions(${_target} PRIVATE WITH_ANTIALIAS WITH_OPENGL_HW_ANTIALIAS)
  elseif(AWTK_OPENGL_ANTIALIAS STREQUAL "SW")
    target_compile_definitions(${_target} PRIVATE WITH_ANTIALIAS)
  endif()

  if(AWTK_NATIVE_WINDOW_BORDERLESS)
    target_compile_definitions(${_target} PRIVATE NATIVE_WINDOW_BORDERLESS=1)
  endif()
  if(AWTK_NATIVE_WINDOW_NOT_RESIZABLE)
    target_compile_definitions(${_target} PRIVATE NATIVE_WINDOW_NOT_RESIZABLE=1)
  endif()

  if(AWTK_INPUT_ENGINE STREQUAL "t9")
    target_compile_definitions(${_target} PRIVATE WITH_IME_T9)
  elseif(AWTK_INPUT_ENGINE STREQUAL "t9ext")
    target_compile_definitions(${_target} PRIVATE WITH_IME_T9EXT)
  elseif(AWTK_INPUT_ENGINE STREQUAL "pinyin")
    target_compile_definitions(${_target} PRIVATE WITH_IME_PINYIN)
  elseif(AWTK_INPUT_ENGINE STREQUAL "spinyin")
    target_compile_definitions(${_target} PRIVATE WITH_IME_SPINYIN)
  elseif(AWTK_INPUT_ENGINE STREQUAL "null")
    target_compile_definitions(${_target} PRIVATE WITH_IME_NULL)
  endif()

  if(AWTK_VGCANVAS STREQUAL "CAIRO")
    message(FATAL_ERROR "AWTK_VGCANVAS=CAIRO is not wired in CMake yet")
  elseif(AWTK_BACKEND_PLUGINS)
    # 核心里没有渲染后端：WITH_GPU / WITH_NANOVG_* / WITH_GPU_GL 都只在后端 dll 里定义。
    # 但 WITH_BITMAP_BGRA 两边都要有（帧缓存的像素格式，也进 ABI 指纹）。
    target_compile_definitions(${_target} PRIVATE AWTK_WITH_BACKEND_PLUGINS)
  elseif(AWTK_SOFT_RENDER)
    # 软件渲染：nanovg + AGGE（CPU 光栅化），不需要 OpenGL，没显卡驱动的机器也能跑
    target_compile_definitions(${_target} PRIVATE WITH_NANOVG_SOFT WITH_NANOVG_AGGE)
  elseif(AWTK_VGCANVAS STREQUAL "NANOVG_PLUS")
    target_compile_definitions(${_target} PRIVATE
      WITH_NANOVG_PLUS_GPU
      WITH_NANOVG_GPU
      WITH_GPU_GL
    )
    if(AWTK_NANOVG_BACKEND STREQUAL "GLES2")
      target_compile_definitions(${_target} PRIVATE WITH_GPU_GLES2 NVGP_GLES2)
    elseif(AWTK_NANOVG_BACKEND STREQUAL "GLES3")
      target_compile_definitions(${_target} PRIVATE WITH_GPU_GLES3 NVGP_GLES3)
    else()
      target_compile_definitions(${_target} PRIVATE WITH_GPU_GL3 NVGP_GL3)
    endif()
  else()
    message(FATAL_ERROR "AWTK_VGCANVAS=${AWTK_VGCANVAS} not wired in CMake yet (use NANOVG_PLUS)")
  endif()

  # LCD path defaults for NANOVG_PLUS + desktop GL3 (matches awtk_config.py)
  set(_lcd "SDL_GPU")
  if(AWTK_SOFT_RENDER)
    set(_lcd "SDL_FB")
  endif()
  if(AWTK_BACKEND_PLUGINS)
    # WITH_FB_BGRA8888：lcd_sdl2.c 没这个宏就退回 16 位 RGB565 纹理（色带、
    # 彩色 emoji 发黑）。后端插件模式下软件渲染也要 32 位 BGRA。
    target_compile_definitions(${_target} PRIVATE WITH_BITMAP_BGRA WITH_FB_BGRA8888 ${_awtk_font_def})
  elseif(_lcd STREQUAL "SDL_GPU")
    target_compile_definitions(${_target} PRIVATE WITH_GPU WITH_VGCANVAS_LCD ${_awtk_font_def})
  else()
    # 32 位 BGRA 帧缓存（SDL2 那边用 ARGB8888 纹理）；要 16 位才需要 WITH_FB_BGR565
    target_compile_definitions(${_target} PRIVATE ${_awtk_font_def} WITH_BITMAP_BGRA WITH_FB_BGRA8888 WITH_NANOVG_SOFT)
  endif()
endfunction()
