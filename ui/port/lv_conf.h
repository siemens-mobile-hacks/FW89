/* SPDX-License-Identifier: MIT */
/*
 * LVGL's configuration for FW89, the same on the phones and in the host tests except where
 * FW89_HOST says otherwise. Everything not set here takes LVGL's default
 * (third_party/lvgl/include/lvgl/config/lv_conf_internal.h).
 *
 * - RGB565, partial rendering into two SRAM buffers (ui/port), software drawing only.
 * - No floating point: LV_USE_FLOAT 0 makes lv_value_precise_t an integer, and the features that
 *   need floats (matrices, vector graphics, complex gradients, ThorVG, Lottie) are off. The
 *   ARM926 has no FPU; check.sh's build tier reports any soft-float call the image still has.
 * - LVGL's own heap (TLSF) over a static pool of LV_MEM_SIZE: the UI's budget, with a
 *   high-water mark (lv_mem_monitor).
 * - No LVGL theme, image decoder, file system or bundled font: FW89's theme, fonts and icons
 *   are generated from doc/ui/tokens.json (tools/ui, tools/fonts). FreeType (FTL/GPL) and the
 *   MPL-2.0 component stay off (THIRD_PARTY.md).
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* Memory */
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_BUILTIN
#define LV_MEM_SIZE           (384 * 1024)
#define LV_SPRINTF_USE_FLOAT  0

/* The UI thread owns LVGL; nothing else calls it */
#define LV_USE_OS LV_OS_NONE

/* Display and drawing */
#define LV_COLOR_DEPTH            16
#define LV_COLOR_FORMAT_DEFAULT   LV_COLOR_FORMAT_RGB565
#define LV_DEF_REFR_PERIOD        33
#define LV_DPI_DEF                130
#define LV_DRAW_BUF_STRIDE_ALIGN  1
#define LV_DRAW_BUF_ALIGN         4
#define LV_USE_MATRIX             0
#define LV_USE_FLOAT              0
#define LV_USE_VECTOR_GRAPHIC     0
#define LV_USE_THORVG             0
#define LV_USE_SNAPSHOT           1
#define LV_DRAW_LAYER_SIMPLE_BUF_SIZE (8 * 1024)
#define LV_USE_DRAW_SW            1
#define LV_DRAW_SW_SUPPORT_RGB565 1
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED 0
#define LV_DRAW_SW_SUPPORT_RGB565A8 1
#define LV_DRAW_SW_SUPPORT_RGB888 0
/* The MIDlet frame (D88): XRGB8888 images drawn into the RGB565 buffer. */
#define LV_DRAW_SW_SUPPORT_XRGB8888 1
#define LV_DRAW_SW_SUPPORT_ARGB8888 0
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8     0
#define LV_DRAW_SW_SUPPORT_AL88   0
#define LV_DRAW_SW_SUPPORT_A8     1
#define LV_DRAW_SW_SUPPORT_I1     0
#define LV_DRAW_SW_DRAW_UNIT_CNT  1
#define LV_DRAW_SW_COMPLEX        1
#define LV_USE_DRAW_SW_COMPLEX_GRADIENTS 0
#define LV_DRAW_SW_SHADOW_CACHE_SIZE 0
#define LV_DRAW_SW_CIRCLE_CACHE_SIZE 4
/* The phones' blend hooks (fw89_blend.h): timed opaque RGB565 copies, by DMA in the spike's
   "dma2d" prototype. The host renders with LVGL's own. */
#if defined(FW89_HOST) || defined(FW89_SGOLD_SHELL)
#define LV_USE_DRAW_SW_ASM        LV_DRAW_SW_ASM_NONE
#else
#define LV_USE_DRAW_SW_ASM            LV_DRAW_SW_ASM_CUSTOM
#define LV_DRAW_SW_ASM_CUSTOM_INCLUDE "fw89_blend.h"
#endif

/* Objects and features */
#define LV_OBJ_STYLE_CACHE        1
#define LV_USE_OBJ_ID             0
#define LV_USE_OBJ_NAME           0
#define LV_USE_OBSERVER           0
#define LV_USE_TRANSLATION        0
#define LV_USE_GRIDNAV            0
#define LV_USE_GESTURE_RECOGNITION 0
#define LV_USE_IME_PINYIN         0
#define LV_USE_FILE_EXPLORER      0
#define LV_USE_FONT_MANAGER       0
#define LV_USE_SYSMON             0
#define LV_USE_PROFILER           0
#define LV_USE_MONKEY             0
#define LV_USE_TEST               0
#define LV_USE_XML                0
#define LV_USE_FRAGMENT           0
#define LV_USE_IMGFONT            0
#define LV_USE_FLEX               1
#define LV_USE_GRID               0
#define LV_CACHE_DEF_SIZE         0
#define LV_IMAGE_HEADER_CACHE_DEF_CNT 0

/* Logging and asserts */
#ifdef FW89_HOST
#define LV_USE_LOG       1
#define LV_LOG_LEVEL     LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF    1
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_USE_ASSERT_STYLE 0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ 0
#else
#define LV_USE_LOG       0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_USE_ASSERT_STYLE 0
#define LV_USE_ASSERT_OBJ 0
#endif
#define LV_ASSERT_USE_CUSTOM_INCLUDE 1
#define LV_ASSERT_CUSTOM_INCLUDE "ui_assert.h"
#define LV_ASSERT_HANDLER ui_assert_failed();

/* Themes: FW89 styles its own objects (ui/theme) */
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_SIMPLE  0
#define LV_USE_THEME_MONO    0

/* Text and fonts */
#define LV_TXT_ENC              LV_TXT_ENC_UTF8
#define LV_TXT_BREAK_CHARS      " ,;:-_" /* no '.' or ')': "note (3).txt" stays whole */
#define LV_TXT_LINE_BREAK_LONG_LEN 0 /* only a word wider than a line is cut */
#define LV_USE_BIDI             1
#define LV_BIDI_BASE_DIR_DEF    LV_BASE_DIR_AUTO
#define LV_USE_ARABIC_PERSIAN_CHARS 1
#define LV_FONT_MONTSERRAT_14   0
#define LV_FONT_FMT_TXT_LARGE   1
#define LV_USE_FONT_COMPRESSED  1
#define LV_USE_FONT_PLACEHOLDER 1
#define LV_FONT_CUSTOM_DECLARE  extern const lv_font_t ui_font_body;
#define LV_FONT_DEFAULT         &ui_font_body
#define LV_USE_FREETYPE         0
#define LV_USE_TINY_TTF         0

/* Widgets: FW89 builds its own from objects, labels and images */
#define LV_WIDGETS_HAS_DEFAULT_VALUE 0
#define LV_USE_ANIMIMG     0
#define LV_USE_ARC         0
#define LV_USE_ARCLABEL    0
#define LV_USE_BAR         0
#define LV_USE_BUTTON      0
#define LV_USE_BUTTONMATRIX 0
#define LV_USE_CALENDAR    0
#define LV_USE_CANVAS      0
#define LV_USE_CHART       0
#define LV_USE_CHECKBOX    0
#define LV_USE_DROPDOWN    0
#define LV_USE_IMAGE       1
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_KEYBOARD    0
#define LV_USE_LABEL       1
#define LV_LABEL_TEXT_SELECTION 1
#define LV_LABEL_LONG_TXT_HINT 1
#define LV_USE_LED         0
#define LV_USE_LINE        1
#define LV_USE_LIST        0
#define LV_USE_LOTTIE      0
#define LV_USE_MENU        0
#define LV_USE_MSGBOX      0
#define LV_USE_ROLLER      0
#define LV_USE_SCALE       0
#define LV_USE_SLIDER      0
#define LV_USE_SPAN        0
#define LV_USE_SPINBOX     0
#define LV_USE_SPINNER     0
#define LV_USE_SWITCH      0
#define LV_USE_TEXTAREA    0
#define LV_USE_TABLE       0
#define LV_USE_TABVIEW     0
#define LV_USE_TILEVIEW    0
#define LV_USE_WIN         0
#define LV_USE_3DTEXTURE   0

/* Image decoders and file systems: none (cover art is decoded by mediad) */
#define LV_USE_LODEPNG  0
#define LV_USE_LIBPNG   0
#define LV_USE_BMP      0
#define LV_USE_TJPGD    0
#define LV_USE_GIF      0
#define LV_USE_SVG      0
#define LV_USE_RLE      0
#define LV_USE_LZ4      0
#define LV_USE_QRCODE   0
#define LV_USE_BARCODE  0
#define LV_USE_FS_STDIO 0
#define LV_USE_FS_POSIX 0

/* Drivers: FW89's port (ui/port) */
#define LV_USE_NUTTX    0
#define LV_USE_SDL      0
#define LV_USE_LINUX_FBDEV 0

#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS    0

#endif
