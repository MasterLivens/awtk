# Cache options aligned with scripts/compile_config.py (awtk_config_define / SCons sopt).

option(AWTK_DEBUG "Debug build (-g / no optimizations on GCC-like)" ON)
option(AWTK_PDB "MSVC: emit PDB" ON)
option(AWTK_BUILD_TOOLS "Build resource / developer tools (SCons BUILD_TOOLS)" ON)
option(AWTK_BUILD_DEMOS "Build demos" ON)
option(AWTK_BUILD_TESTS "Build tests" ON)
option(AWTK_BUILD_SHARED "Build libawtk as SHARED" ON)

# Demos always link libawtk as a shared library on all platforms (static libawtk does not propagate
# whole-archive deps to executables reliably).
if(AWTK_BUILD_DEMOS AND NOT AWTK_BUILD_SHARED)
  message(STATUS "AWTK_BUILD_DEMOS is ON: forcing AWTK_BUILD_SHARED=ON (demos require shared libawtk).")
  set(AWTK_BUILD_SHARED ON CACHE BOOL "Build libawtk as SHARED" FORCE)
endif()

set(AWTK_OUTPUT_DIR "" CACHE PATH "Install / output prefix override (maps OUTPUT_DIR)")
set(AWTK_TOOLS_NAME "" CACHE STRING "Windows: empty for MSVC, 'mingw' for MinGW (maps TOOLS_NAME)")
set(AWTK_INPUT_ENGINE "pinyin" CACHE STRING "null|spinyin|t9|t9ext|pinyin")
set(AWTK_VGCANVAS "NANOVG_PLUS" CACHE STRING "NANOVG|NANOVG_PLUS|CAIRO")
set(AWTK_NANOVG_BACKEND "GL3" CACHE STRING "GLES2|GLES3|GL3|AGGE (valid combos depend on VGCANVAS)")
set_property(CACHE AWTK_NANOVG_BACKEND PROPERTY STRINGS GLES2 GLES3 GL3 AGGE)

# AGGE = 软件渲染（CPU 光栅化，完全不碰 OpenGL）；GL3/GLES2/GLES3 = GPU 渲染。
if(AWTK_NANOVG_BACKEND STREQUAL "AGGE")
  set(AWTK_SOFT_RENDER ON)
else()
  set(AWTK_SOFT_RENDER OFF)
endif()

# 两份 AWTK 并排放（比如同一个包里 pigui.exe 配 awtk.dll、pigui-soft.exe 配 awtk_soft.dll）时，
# 用这个改名，免得两个 awtk.dll 抢同一个名字。
# 渲染后端插件化：核心 awtk.dll 里一个渲染器也不放，运行时加载
# awtk_be_gl3.dll（GPU）或 awtk_be_soft.dll（软件），于是只有一个 exe + 一份 awtk.dll。
set(AWTK_BACKEND_PLUGINS OFF CACHE BOOL "Split render backends into awtk_be_*.dll plugins (core contains no GL/rasterizer)")
set(AWTK_BACKEND_LIST "gl3;soft" CACHE STRING "Which backend dlls to build when AWTK_BACKEND_PLUGINS=ON")
if(AWTK_BACKEND_PLUGINS)
  set(AWTK_SOFT_RENDER OFF)
  # 后端 dll 需要、但 awtk.def 里没有的核心内部函数（渲染器代码会调它们）
  set(AWTK_BACKEND_PLUGIN_EXPORTS
    awtk_backend_load
    awtk_backend_current
    awtk_backend_error
    awtk_backend_gl_probe
    lcd_orientation_point_rotate_by_clockwise
    lcd_orientation_pointf_rotate_by_clockwise
    lcd_orientation_point_rotate_by_anticlockwise
    lcd_orientation_pointf_rotate_by_anticlockwise
    lcd_orientation_rect_init_by_point
    lcd_orientation_rectf_init_by_point
    lcd_orientation_rect_rotate_by_anticlockwise
    lcd_orientation_rectf_rotate_by_anticlockwise
    lcd_fb_dirty_rects_get_dirty_rects_by_fb
    lcd_fb_dirty_rects_reset_dirty_rects_by_fb
    lcd_fb_dirty_rects_update_all_fb_dirty_rects
    lcd_fb_dirty_rects_update_all_fb_dirty_rect
    lcd_fb_dirty_rects_add_fb_info
    lcd_fb_dirty_rects_deinit
    lcd_fb_dirty_rects_init
    lcd_fb_dirty_rects_reinit
  )
endif()

set(AWTK_OUTPUT_NAME "awtk" CACHE STRING "Output name of libawtk (e.g. awtk_soft for the software-render build)")
set(AWTK_OPENGL_ANTIALIAS "SW" CACHE STRING "HW|SW|NONE")
set(AWTK_LCD_COLOR_FORMAT "" CACHE STRING "bgr565|bgra8888|mono or empty for defaults")
set(AWTK_WIN32_RES "" CACHE FILEPATH "Optional Windows .res path (WIN32_RES)")

option(AWTK_SDL_UBUNTU_USE_IME "SDL Ubuntu IME" OFF)
option(AWTK_NATIVE_WINDOW_BORDERLESS "Borderless native window" OFF)
option(AWTK_NATIVE_WINDOW_NOT_RESIZABLE "Non-resizable native window" OFF)
option(AWTK_WITH_NFD "Build nativefiledialog (off if SDL_VIDEODRIVER set in env)" ON)

set(AWTK_BIDI_BACKEND "sheenbidi" CACHE STRING "Unicode bidi backend: sheenbidi (default) or fribidi")
set_property(CACHE AWTK_BIDI_BACKEND PROPERTY STRINGS sheenbidi fribidi)

# 字体引擎与文字排版（对应 awtk_config.py 里的 FONT_LOADER / TEXT_SHAPING）。
# SCons 那条路支持这两个开关，CMake 这条路以前写死了 stb，这里补上开关。
set(AWTK_FONT_LOADER "stb" CACHE STRING "Font loader: stb (default), freetype or bitmap")
set_property(CACHE AWTK_FONT_LOADER PROPERTY STRINGS stb freetype bitmap)

# 用外部（新版）FreeType 取代 3rd/freetype_single_header 里的 2.4.11 amalgamation。
# SHIM 目录里要有 freetype_single_header/freetype.h（转接头文件），它必须排在 3rd 之前。
set(AWTK_FREETYPE_SHIM "" CACHE PATH "Dir containing freetype_single_header/freetype.h for an external FreeType")
set(AWTK_FREETYPE_INC "" CACHE PATH "External FreeType public include dir (contains ft2build.h)")
set(AWTK_FREETYPE_LIB "" CACHE FILEPATH "External FreeType static lib (libfreetype.a / freetype.lib)")

set(AWTK_TEXT_SHAPING "no_text_shaping" CACHE STRING "Text shaping: no_text_shaping (default), harfbuzz or harfbuzz_data")
set_property(CACHE AWTK_TEXT_SHAPING PROPERTY STRINGS no_text_shaping harfbuzz harfbuzz_data)

set(AWTK_SDL_VIDEODRIVER "" CACHE STRING "Linux: x11|wayland (empty uses x11; matches SDL_VIDEODRIVER env in SCons)")

set(AWTK_SDL_VERSION "2" CACHE STRING "SDL backend: 2 (bundled 3rd/SDL) or 3 (find_package SDL3)")
set_property(CACHE AWTK_SDL_VERSION PROPERTY STRINGS 2 3)

option(AWTK_RUN_IDL_CODEGEN "Run Node idl/def generators at build time (requires node; OFF skips)" OFF)
