//********************************************************************
//* SGL Configuration - 460x460 player demo (PC / SDL2)               *
//********************************************************************

#ifndef  __SGL_CONFIG_H__
#define  __SGL_CONFIG_H__

#define  CONFIG_SGL_FBDEV_PIXEL_DEPTH                      16
#define  CONFIG_SGL_FBDEV_ROTATION                         0
#define  CONFIG_SGL_USE_FBDEV_VRAM                         0
#define  CONFIG_SGL_SYSTICK_MS                             10
#define  CONFIG_SGL_EVENT_QUEUE_SIZE                       16
#define  CONFIG_SGL_DIRTY_AREA_NUM_MAX                     24
#define  CONFIG_SGL_DIRTY_AREA_TRACE                       0
#define  CONFIG_SGL_COLOR16_SWAP                           0
#define  CONFIG_SGL_DEBUG                                  0
#define  CONFIG_SGL_LOG_COLOR                              0
#define  CONFIG_SGL_LOG_LEVEL                              0
#define  CONFIG_SGL_OBJ_USE_NAME                           0
#define  CONFIG_SGL_FONT_COMPRESSED                        0
/* 32-bit font table indices: the CJK subsets push a single bitmap past 64 KB */
#define  CONFIG_SGL_FONT_SMALL_TABLE                       0
#define  CONFIG_SGL_BOOT_LOGO                              0
#define  CONFIG_SGL_THEME_DARK                             0
#define  CONFIG_SGL_HEAP_ALGO                              lwmem
#define  CONFIG_SGL_HEAP_MEMORY_SIZE                       65536
#define  CONFIG_SGL_FONT_SONG23                            0
#define  CONFIG_SGL_FONT_CONSOLAS14                        0
#define  CONFIG_SGL_FONT_CONSOLAS23                        0
#define  CONFIG_SGL_FONT_CONSOLAS24                        0
#define  CONFIG_SGL_FONT_CONSOLAS32                        0
#define  CONFIG_SGL_FONT_CONSOLAS24_COMPRESS               0
#define  CONFIG_SGL_FONT_SGL_ICON_PLAYER32                 0
#define  CONFIG_SGL_FOCUSED_WIDTH                          2
#define  CONFIG_SGL_PIXMAP_BILINEAR_INTERP                 0
#define  CONFIG_SGL_MONITOR_TRACE                          0

#endif  //!__SGL_CONFIG_H__
