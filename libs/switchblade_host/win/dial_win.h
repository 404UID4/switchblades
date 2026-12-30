#pragma once

#include <windows.h>
#include "../dial_core.h"

float switchblade_win_panel_monitor_scale(HMONITOR monitor, float fallback);
void switchblade_win_dial_ui_scale(uint64_t host, float scale);
void switchblade_win_dial_cancel(uint64_t host);
void switchblade_win_dial_finish(uint64_t host);
bool switchblade_win_dial_frame_at(POINT point, float dpi_fallback, float ui_scale,
                                  SbDialFrame *frame, float *dpi_scale);

typedef enum {
    SB_WIN_DIAL_NO_PRESS,
    SB_WIN_DIAL_PRESS_READY,
    SB_WIN_DIAL_PRESS_CANCELLED,
} SbWinDialPressStatus;

SbWinDialPressStatus switchblade_win_dial_press_frame(uint64_t host, SbDialFrame *frame,
                                                      float *dpi_scale, HWND *foreground);
