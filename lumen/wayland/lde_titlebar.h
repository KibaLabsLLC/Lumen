// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_TITLEBAR_H_
#define LUMEN_WAYLAND_LDE_TITLEBAR_H_

#include <cstdint>
#include <string>

namespace kibaos {

// Server-side window decorations for LDE's software compositor.
//
// LDE draws these title bars itself above every managed toplevel window in
// DRM mode, so a window can be moved, maximized, restored and closed with the
// mouse alone. The drawing is plain CPU code on XRGB8888 pixels (bytes B, G,
// R, X on a little-endian machine, top-down, row stride in bytes), so it works
// without Skia or any font library. A small built-in 5x7 bitmap font covers
// printable ASCII; other code points are shown as '?'.
namespace titlebar {

// Height of a server-drawn title bar in output pixels.
inline constexpr int kTitleBarHeight = 28;

enum class Button {
  kNone,      // Outside the title bar rectangle.
  kTitleBar,  // On the bar, but not on a button (drag to move).
  kClose,     // The close button.
  kMaximize,  // The maximize / restore button.
};

// Draws a title bar at (x, y) with (width, height) in the XRGB output buffer.
// The rectangle is clipped to [0, buffer_width) x [0, buffer_height), so a
// partly off-screen or huge rectangle never writes outside the buffer. The
// title is clipped to the space left of the buttons and ellipsized when it
// does not fit; an empty or blank title shows "Window". |focused| selects the
// active or inactive colors; |maximized| selects the restore glyph instead of
// the maximize glyph.
void DrawTitleBar(uint8_t* pixels,
                  int buffer_width,
                  int buffer_height,
                  int stride,
                  int x,
                  int y,
                  int width,
                  int height,
                  const std::string& title,
                  bool maximized,
                  bool focused);

// Hit-tests a point against a title bar rectangle: returns kClose or kMaximize
// when the point is inside a button, kTitleBar for the rest of the bar and
// kNone outside. The hit targets span the full height of the bar and include
// the gap and margin around the drawn buttons, so they are larger than the
// rectangles DrawTitleBar paints.
Button HitTest(int px, int py, int x, int y, int width, int height);

// The painted close and maximize button rectangles inside a title bar at
// (x, y) with (width, height). Any out pointer may be null.
void CloseButtonRect(int x,
                     int y,
                     int width,
                     int height,
                     int* out_x,
                     int* out_y,
                     int* out_w,
                     int* out_h);
void MaximizeButtonRect(int x,
                        int y,
                        int width,
                        int height,
                        int* out_x,
                        int* out_y,
                        int* out_w,
                        int* out_h);

}  // namespace titlebar

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_TITLEBAR_H_
