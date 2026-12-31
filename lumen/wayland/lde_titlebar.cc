// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_titlebar.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace kibaos {
namespace titlebar {
namespace {

// XRGB8888 colors as 0xFFRRGGBB. The software compositor has no access to the
// Ash color provider or the light/dark setting, so the bar always uses the
// KibaOS dark surface tokens from ash/style/kibaos_theme.cc: surface 0x1E1F22,
// inactive surface 0x17181B, dark text 0xE6E6E6, muted text 0xA8ADB5, and the
// Material 3 error red 0xB3261E for Close.
constexpr uint32_t kFocusedBackground = 0xFF1E1F22u;
constexpr uint32_t kInactiveBackground = 0xFF17181Bu;
constexpr uint32_t kFocusedHighlight = 0xFF3A3D43u;
constexpr uint32_t kInactiveHighlight = 0xFF282A2Fu;
constexpr uint32_t kFocusedBorder = 0xFF15181Cu;
constexpr uint32_t kInactiveBorder = 0xFF111214u;
constexpr uint32_t kFocusedText = 0xFFE6E6E6u;
constexpr uint32_t kInactiveText = 0xFFA8ADB5u;
constexpr uint32_t kCloseBackground = 0xFFB3261Eu;
constexpr uint32_t kCloseInactiveBackground = 0xFF5E3335u;
constexpr uint32_t kCloseGlyph = 0xFFFFFFFFu;
constexpr uint32_t kInactiveCloseGlyph = 0xFFD7C7C8u;
constexpr uint32_t kMaximizeBackground = 0xFF2A2D33u;
constexpr uint32_t kMaximizeInactiveBackground = 0xFF222428u;
constexpr uint32_t kMaximizeGlyph = 0xFFE6E6E6u;
constexpr uint32_t kInactiveMaximizeGlyph = 0xFFA8ADB5u;

// Shown in the title bar when the app has not set a title (or only whitespace).
constexpr char kFallbackTitle[] = "Window";

// 5x7 bitmap font, printable ASCII 0x20..0x7E. Each glyph is five columns,
// top row in bit 0 of each byte.
constexpr uint8_t kFont[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00},  // ' '
    {0x00, 0x00, 0x5F, 0x00, 0x00},  // '!'
    {0x00, 0x07, 0x00, 0x07, 0x00},  // '"'
    {0x14, 0x7F, 0x14, 0x7F, 0x14},  // '#'
    {0x24, 0x2A, 0x7F, 0x2A, 0x12},  // '$'
    {0x23, 0x13, 0x08, 0x64, 0x62},  // '%'
    {0x36, 0x49, 0x55, 0x22, 0x50},  // '&'
    {0x00, 0x05, 0x03, 0x00, 0x00},  // '\''
    {0x00, 0x1C, 0x22, 0x41, 0x00},  // '('
    {0x00, 0x41, 0x22, 0x1C, 0x00},  // ')'
    {0x14, 0x08, 0x3E, 0x08, 0x14},  // '*'
    {0x08, 0x08, 0x3E, 0x08, 0x08},  // '+'
    {0x00, 0x50, 0x30, 0x00, 0x00},  // ','
    {0x08, 0x08, 0x08, 0x08, 0x08},  // '-'
    {0x00, 0x60, 0x60, 0x00, 0x00},  // '.'
    {0x20, 0x10, 0x08, 0x04, 0x02},  // '/'
    {0x3E, 0x51, 0x49, 0x45, 0x3E},  // '0'
    {0x00, 0x42, 0x7F, 0x40, 0x00},  // '1'
    {0x42, 0x61, 0x51, 0x49, 0x46},  // '2'
    {0x21, 0x41, 0x45, 0x4B, 0x31},  // '3'
    {0x18, 0x14, 0x12, 0x7F, 0x10},  // '4'
    {0x27, 0x45, 0x45, 0x45, 0x39},  // '5'
    {0x3C, 0x4A, 0x49, 0x49, 0x30},  // '6'
    {0x01, 0x71, 0x09, 0x05, 0x03},  // '7'
    {0x36, 0x49, 0x49, 0x49, 0x36},  // '8'
    {0x06, 0x49, 0x49, 0x29, 0x1E},  // '9'
    {0x00, 0x36, 0x36, 0x00, 0x00},  // ':'
    {0x00, 0x56, 0x36, 0x00, 0x00},  // ';'
    {0x08, 0x14, 0x22, 0x41, 0x00},  // '<'
    {0x14, 0x14, 0x14, 0x14, 0x14},  // '='
    {0x00, 0x41, 0x22, 0x14, 0x08},  // '>'
    {0x02, 0x01, 0x51, 0x09, 0x06},  // '?'
    {0x32, 0x49, 0x79, 0x41, 0x3E},  // '@'
    {0x7E, 0x11, 0x11, 0x11, 0x7E},  // 'A'
    {0x7F, 0x49, 0x49, 0x49, 0x36},  // 'B'
    {0x3E, 0x41, 0x41, 0x41, 0x22},  // 'C'
    {0x7F, 0x41, 0x41, 0x22, 0x1C},  // 'D'
    {0x7F, 0x49, 0x49, 0x49, 0x41},  // 'E'
    {0x7F, 0x09, 0x09, 0x09, 0x01},  // 'F'
    {0x3E, 0x41, 0x49, 0x49, 0x7A},  // 'G'
    {0x7F, 0x08, 0x08, 0x08, 0x7F},  // 'H'
    {0x00, 0x41, 0x7F, 0x41, 0x00},  // 'I'
    {0x20, 0x40, 0x41, 0x3F, 0x01},  // 'J'
    {0x7F, 0x08, 0x14, 0x22, 0x41},  // 'K'
    {0x7F, 0x40, 0x40, 0x40, 0x40},  // 'L'
    {0x7F, 0x02, 0x0C, 0x02, 0x7F},  // 'M'
    {0x7F, 0x04, 0x08, 0x10, 0x7F},  // 'N'
    {0x3E, 0x41, 0x41, 0x41, 0x3E},  // 'O'
    {0x7F, 0x09, 0x09, 0x09, 0x06},  // 'P'
    {0x3E, 0x41, 0x51, 0x21, 0x5E},  // 'Q'
    {0x7F, 0x09, 0x19, 0x29, 0x46},  // 'R'
    {0x46, 0x49, 0x49, 0x49, 0x31},  // 'S'
    {0x01, 0x01, 0x7F, 0x01, 0x01},  // 'T'
    {0x3F, 0x40, 0x40, 0x40, 0x3F},  // 'U'
    {0x1F, 0x20, 0x40, 0x20, 0x1F},  // 'V'
    {0x3F, 0x40, 0x38, 0x40, 0x3F},  // 'W'
    {0x63, 0x14, 0x08, 0x14, 0x63},  // 'X'
    {0x07, 0x08, 0x70, 0x08, 0x07},  // 'Y'
    {0x61, 0x51, 0x49, 0x45, 0x43},  // 'Z'
    {0x00, 0x7F, 0x41, 0x41, 0x00},  // '['
    {0x02, 0x04, 0x08, 0x10, 0x20},  // '\\'
    {0x00, 0x41, 0x41, 0x7F, 0x00},  // ']'
    {0x04, 0x02, 0x01, 0x02, 0x04},  // '^'
    {0x40, 0x40, 0x40, 0x40, 0x40},  // '_'
    {0x00, 0x01, 0x02, 0x04, 0x00},  // '`'
    {0x20, 0x54, 0x54, 0x54, 0x78},  // 'a'
    {0x7F, 0x48, 0x44, 0x44, 0x38},  // 'b'
    {0x38, 0x44, 0x44, 0x44, 0x20},  // 'c'
    {0x38, 0x44, 0x44, 0x48, 0x7F},  // 'd'
    {0x38, 0x54, 0x54, 0x54, 0x18},  // 'e'
    {0x08, 0x7E, 0x09, 0x01, 0x02},  // 'f'
    {0x0C, 0x52, 0x52, 0x52, 0x3E},  // 'g'
    {0x7F, 0x08, 0x04, 0x04, 0x78},  // 'h'
    {0x00, 0x44, 0x7D, 0x40, 0x00},  // 'i'
    {0x20, 0x40, 0x44, 0x3D, 0x00},  // 'j'
    {0x7F, 0x10, 0x28, 0x44, 0x00},  // 'k'
    {0x00, 0x41, 0x7F, 0x40, 0x00},  // 'l'
    {0x7C, 0x04, 0x18, 0x04, 0x78},  // 'm'
    {0x7C, 0x08, 0x04, 0x04, 0x78},  // 'n'
    {0x38, 0x44, 0x44, 0x44, 0x38},  // 'o'
    {0x7C, 0x14, 0x14, 0x14, 0x08},  // 'p'
    {0x08, 0x14, 0x14, 0x18, 0x7C},  // 'q'
    {0x7C, 0x08, 0x04, 0x04, 0x08},  // 'r'
    {0x48, 0x54, 0x54, 0x54, 0x20},  // 's'
    {0x04, 0x3F, 0x44, 0x40, 0x20},  // 't'
    {0x3C, 0x40, 0x40, 0x20, 0x7C},  // 'u'
    {0x1C, 0x20, 0x40, 0x20, 0x1C},  // 'v'
    {0x3C, 0x40, 0x30, 0x40, 0x3C},  // 'w'
    {0x44, 0x28, 0x10, 0x28, 0x44},  // 'x'
    {0x0C, 0x50, 0x50, 0x50, 0x3C},  // 'y'
    {0x44, 0x64, 0x54, 0x4C, 0x44},  // 'z'
    {0x00, 0x08, 0x36, 0x41, 0x00},  // '{'
    {0x00, 0x00, 0x7F, 0x00, 0x00},  // '|'
    {0x00, 0x41, 0x36, 0x08, 0x00},  // '}'
    {0x08, 0x08, 0x2A, 0x1C, 0x08},  // '~'
};

struct Rect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

bool Contains(const Rect& rect, int px, int py) {
  return rect.w > 0 && rect.h > 0 && px >= rect.x && px < rect.x + rect.w &&
         py >= rect.y && py < rect.y + rect.h;
}

// Button geometry shared by the drawing and the hit test. The buttons sit at
// the right end of the bar, close rightmost, maximize left of it. In a 28 px
// bar each button is 22 px tall and 22 px wide; HitTest gives each one the full
// height of the bar and the space next to it, so the click targets are larger
// than the drawn buttons.
void ButtonRects(int x, int y, int width, int height, Rect* close, Rect* maximize) {
  Rect close_rect;
  Rect maximize_rect;
  if (width > 0 && height > 0) {
    int button = height - 6;
    button = std::min(button, 24);
    button = std::max(button, 4);
    button = std::min(button, height);
    int margin = 6;
    int gap = 4;
    if (width < 2 * button + gap + 2 * margin) {
      // A very narrow bar: shrink the buttons and gaps so both still fit.
      int candidate = button;
      while (candidate > 1 && 2 * candidate + 1 > width) {
        --candidate;
      }
      button = std::max(1, candidate);
      margin = 0;
      gap = width >= 2 * button + 1 ? 1 : 0;
    }
    const int top = y + (height - button) / 2;
    close_rect = Rect{x + width - margin - button, top, button, button};
    maximize_rect =
        Rect{close_rect.x - gap - button, top, button, button};
  }
  if (close) {
    *close = close_rect;
  }
  if (maximize) {
    *maximize = maximize_rect;
  }
}

// Clickable rectangles of the two buttons: the drawn rectangle grown to the
// full bar height, plus the gap and the right margin, so a near miss still
// lands on the button. Close owns everything right of the midpoint between the
// two buttons; Maximize owns the half gap to its left.
void HitRects(int x, int y, int width, int height, Rect* close, Rect* maximize) {
  Rect close_draw;
  Rect maximize_draw;
  ButtonRects(x, y, width, height, &close_draw, &maximize_draw);
  Rect close_hit;
  Rect maximize_hit;
  if (close_draw.w > 0 && height > 0) {
    const int gap = maximize_draw.w > 0
                        ? close_draw.x - (maximize_draw.x + maximize_draw.w)
                        : 0;
    const int half_gap = std::max(0, gap / 2);
    const int close_left = std::max(x, close_draw.x - half_gap);
    const int bar_right = x + width;
    close_hit = Rect{close_left, y, std::max(0, bar_right - close_left), height};
    if (maximize_draw.w > 0) {
      const int max_left = std::max(x, maximize_draw.x - half_gap);
      const int max_right = std::max(max_left, close_left);
      maximize_hit = Rect{max_left, y, max_right - max_left, height};
    }
  }
  if (close) {
    *close = close_hit;
  }
  if (maximize) {
    *maximize = maximize_hit;
  }
}

void WritePixel(uint8_t* pixels,
                int buffer_width,
                int buffer_height,
                int stride,
                int x,
                int y,
                uint32_t color) {
  if (!pixels || x < 0 || y < 0 || x >= buffer_width ||
      y >= buffer_height) {
    return;
  }
  uint8_t* pixel =
      pixels + static_cast<size_t>(y) * static_cast<size_t>(stride) +
      static_cast<size_t>(x) * 4;
  pixel[0] = static_cast<uint8_t>(color & 0xFFu);
  pixel[1] = static_cast<uint8_t>((color >> 8) & 0xFFu);
  pixel[2] = static_cast<uint8_t>((color >> 16) & 0xFFu);
  pixel[3] = 0xFF;
}

void FillRect(uint8_t* pixels,
              int buffer_width,
              int buffer_height,
              int stride,
              int x,
              int y,
              int width,
              int height,
              uint32_t color) {
  if (!pixels || width <= 0 || height <= 0 || buffer_width <= 0 ||
      buffer_height <= 0 || stride <= 0) {
    return;
  }
  const int x0 = std::max(0, x);
  const int y0 = std::max(0, y);
  const int x1 = std::min(buffer_width, x + width);
  const int y1 = std::min(buffer_height, y + height);
  if (x1 <= x0 || y1 <= y0) {
    return;
  }
  for (int py = y0; py < y1; ++py) {
    uint8_t* row = pixels + static_cast<size_t>(py) * static_cast<size_t>(stride);
    for (int px = x0; px < x1; ++px) {
      uint8_t* pixel = row + static_cast<size_t>(px) * 4;
      pixel[0] = static_cast<uint8_t>(color & 0xFFu);
      pixel[1] = static_cast<uint8_t>((color >> 8) & 0xFFu);
      pixel[2] = static_cast<uint8_t>((color >> 16) & 0xFFu);
      pixel[3] = 0xFF;
    }
  }
}

// Draws one ASCII glyph at (x, y) with integer |scale|. Out-of-range pixels
// are clipped.
void DrawGlyph(uint8_t* pixels,
               int buffer_width,
               int buffer_height,
               int stride,
               int x,
               int y,
               int scale,
               char glyph,
               uint32_t color) {
  if (glyph < 0x20 || glyph > 0x7E || scale <= 0) {
    return;
  }
  const uint8_t* columns = kFont[static_cast<size_t>(glyph - 0x20)];
  for (int col = 0; col < 5; ++col) {
    const uint8_t bits = columns[col];
    for (int row = 0; row < 7; ++row) {
      if ((bits & (1u << row)) == 0) {
        continue;
      }
      for (int sy = 0; sy < scale; ++sy) {
        for (int sx = 0; sx < scale; ++sx) {
          WritePixel(pixels, buffer_width, buffer_height, stride,
                     x + col * scale + sx, y + row * scale + sy, color);
        }
      }
    }
  }
}

// Replaces non-ASCII UTF-8 sequences with '?', so the byte-wise font lookup
// never renders half of a code point or reads out of the table.
std::string AsciiTitle(const std::string& title) {
  std::string result;
  result.reserve(title.size());
  size_t i = 0;
  while (i < title.size()) {
    const unsigned char c = static_cast<unsigned char>(title[i]);
    if (c < 0x80) {
      result.push_back(c < 0x20 || c == 0x7F ? ' ' : static_cast<char>(c));
      ++i;
      continue;
    }
    // Skip this UTF-8 sequence's continuation bytes and show one '?'.
    int extra = 0;
    if ((c & 0xE0) == 0xC0) {
      extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
      extra = 2;
    } else if ((c & 0xF8) == 0xF0) {
      extra = 3;
    }
    ++i;
    for (int k = 0; k < extra && i < title.size() &&
                    (static_cast<unsigned char>(title[i]) & 0xC0) == 0x80;
         ++k) {
      ++i;
    }
    result.push_back('?');
  }
  return result;
}

}  // namespace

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
                  bool focused) {
  if (!pixels || buffer_width <= 0 || buffer_height <= 0 || stride <= 0 ||
      width <= 0 || height <= 0) {
    return;
  }
  // Reject a stride that cannot hold one row of the buffer; the callers pass
  // the real buffer width/height, and this keeps a bad caller from making
  // WritePixel address outside the buffer.
  if (static_cast<int64_t>(stride) <
      static_cast<int64_t>(buffer_width) * 4) {
    return;
  }

  // Clip the bar rectangle to the buffer before doing any layout math.
  const int bar_x = std::max(0, x);
  const int bar_y = std::max(0, y);
  const int bar_right = std::min(buffer_width, x + width);
  const int bar_bottom = std::min(buffer_height, y + height);
  if (bar_right <= bar_x || bar_bottom <= bar_y) {
    return;
  }

  const uint32_t background =
      focused ? kFocusedBackground : kInactiveBackground;
  const uint32_t highlight = focused ? kFocusedHighlight : kInactiveHighlight;
  const uint32_t border = focused ? kFocusedBorder : kInactiveBorder;
  const uint32_t text_color = focused ? kFocusedText : kInactiveText;

  FillRect(pixels, buffer_width, buffer_height, stride, bar_x, bar_y,
           bar_right - bar_x, bar_bottom - bar_y, background);
  // Subtle top highlight and bottom border, only where they are on screen.
  if (y >= 0 && y < buffer_height) {
    FillRect(pixels, buffer_width, buffer_height, stride, bar_x, y,
             bar_right - bar_x, 1, highlight);
  }
  const int bottom_y = y + height - 1;
  if (bottom_y >= 0 && bottom_y < buffer_height) {
    FillRect(pixels, buffer_width, buffer_height, stride, bar_x, bottom_y,
             bar_right - bar_x, 1, border);
  }

  const int scale = height >= 20 ? 2 : 1;
  Rect close_rect;
  Rect maximize_rect;
  ButtonRects(x, y, width, height, &close_rect, &maximize_rect);

  // Draw the maximize button first, then the close button on top.
  const uint32_t maximize_bg =
      focused ? kMaximizeBackground : kMaximizeInactiveBackground;
  const uint32_t maximize_glyph =
      focused ? kMaximizeGlyph : kInactiveMaximizeGlyph;
  if (maximize_rect.w >= 4 && maximize_rect.h >= 4) {
    FillRect(pixels, buffer_width, buffer_height, stride, maximize_rect.x,
             maximize_rect.y, maximize_rect.w, maximize_rect.h, maximize_bg);
    const int inset = std::max(2, maximize_rect.w / 5);
    const int gx = maximize_rect.x + inset;
    const int gy = maximize_rect.y + inset;
    const int gw = maximize_rect.w - 2 * inset;
    const int gh = maximize_rect.h - 2 * inset;
    const uint32_t glyph = maximize_glyph;
    if (gw >= 5 && gh >= 5 && maximized) {
      // Two overlapping squares: the restore glyph.
      const int offset = std::max(1, maximize_rect.w / 6);
      // Back square, shifted up and right.
      FillRect(pixels, buffer_width, buffer_height, stride, gx + offset, gy,
               gw - offset, 1, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx + offset,
               gy + gh - offset - 1, gw - offset, 1, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx + offset, gy,
               1, gh - offset, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx + gw - 1, gy,
               1, gh - offset, glyph);
      // Front square, shifted down and left.
      FillRect(pixels, buffer_width, buffer_height, stride, gx, gy + offset,
               gw - offset, 1, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx,
               gy + gh - 1, gw - offset, 1, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx, gy + offset,
               1, gh - offset, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride,
               gx + gw - offset - 1, gy + offset, 1, gh - offset, glyph);
    } else if (gw >= 5 && gh >= 5) {
      // One square outline.
      FillRect(pixels, buffer_width, buffer_height, stride, gx, gy, gw, 1,
               glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx, gy + gh - 1,
               gw, 1, glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx, gy, 1, gh,
               glyph);
      FillRect(pixels, buffer_width, buffer_height, stride, gx + gw - 1, gy,
               1, gh, glyph);
    }
  }

  const uint32_t close_bg =
      focused ? kCloseBackground : kCloseInactiveBackground;
  const uint32_t close_glyph = focused ? kCloseGlyph : kInactiveCloseGlyph;
  if (close_rect.w >= 4 && close_rect.h >= 4) {
    FillRect(pixels, buffer_width, buffer_height, stride, close_rect.x,
             close_rect.y, close_rect.w, close_rect.h, close_bg);
    const int inset = std::max(2, close_rect.w / 4);
    const int gx0 = close_rect.x + inset;
    const int gy0 = close_rect.y + inset;
    const int gx1 = close_rect.x + close_rect.w - 1 - inset;
    const int gy1 = close_rect.y + close_rect.h - 1 - inset;
    const int gw = gx1 - gx0 + 1;
    const int gh = gy1 - gy0 + 1;
    if (gw >= 1 && gh >= 1) {
      for (int i = 0; i < gw; ++i) {
        const int t = gw == 1 ? 0 : (i * (gh - 1)) / (gw - 1);
        const int px = gx0 + i;
        const int py0 = std::clamp(gy0 + t, gy0, gy1);
        const int py1 = std::clamp(gy1 - t, gy0, gy1);
        WritePixel(pixels, buffer_width, buffer_height, stride, px, py0,
                   close_glyph);
        WritePixel(pixels, buffer_width, buffer_height, stride, px, py1,
                   close_glyph);
        // Two-pixel strokes only on buttons large enough to keep them inside.
        if (gw >= 10 && gh >= 10) {
          WritePixel(pixels, buffer_width, buffer_height, stride, px, py0 + 1,
                     close_glyph);
          WritePixel(pixels, buffer_width, buffer_height, stride, px, py1 - 1,
                     close_glyph);
        }
      }
    }
  }

  // Title text between the left padding and the maximize button.
  const int text_left = std::max(bar_x, x + 10);
  const int text_right =
      std::min(bar_right, maximize_rect.w > 0 ? maximize_rect.x - 8
                                              : bar_right - 10);
  const int text_width = text_right - text_left;
  const int advance = 6 * scale;
  if (text_width >= advance && height >= 7 * scale) {
    const int max_chars = text_width / advance;
    std::string text = AsciiTitle(title);
    // A missing or blank title shows a plain word instead of an empty bar.
    if (text.find_first_not_of(' ') == std::string::npos) {
      text = kFallbackTitle;
    }
    if (static_cast<int>(text.size()) > max_chars) {
      if (max_chars >= 4) {
        text.resize(static_cast<size_t>(max_chars - 3));
        text += "...";
      } else {
        text.resize(static_cast<size_t>(max_chars));
      }
    }
    const int glyph_height = 7 * scale;
    const int text_y = y + (height - glyph_height) / 2;
    int cursor_x = text_left;
    for (char glyph : text) {
      if (cursor_x + 5 * scale > text_right) {
        break;
      }
      DrawGlyph(pixels, buffer_width, buffer_height, stride, cursor_x, text_y,
                scale, glyph, text_color);
      cursor_x += advance;
    }
  }
}

Button HitTest(int px, int py, int x, int y, int width, int height) {
  if (width <= 0 || height <= 0 || px < x || py < y || px >= x + width ||
      py >= y + height) {
    return Button::kNone;
  }
  Rect close_rect;
  Rect maximize_rect;
  HitRects(x, y, width, height, &close_rect, &maximize_rect);
  if (Contains(close_rect, px, py)) {
    return Button::kClose;
  }
  if (Contains(maximize_rect, px, py)) {
    return Button::kMaximize;
  }
  return Button::kTitleBar;
}

void CloseButtonRect(int x,
                     int y,
                     int width,
                     int height,
                     int* out_x,
                     int* out_y,
                     int* out_w,
                     int* out_h) {
  Rect close_rect;
  ButtonRects(x, y, width, height, &close_rect, nullptr);
  if (out_x) {
    *out_x = close_rect.x;
  }
  if (out_y) {
    *out_y = close_rect.y;
  }
  if (out_w) {
    *out_w = close_rect.w;
  }
  if (out_h) {
    *out_h = close_rect.h;
  }
}

void MaximizeButtonRect(int x,
                        int y,
                        int width,
                        int height,
                        int* out_x,
                        int* out_y,
                        int* out_w,
                        int* out_h) {
  Rect maximize_rect;
  ButtonRects(x, y, width, height, nullptr, &maximize_rect);
  if (out_x) {
    *out_x = maximize_rect.x;
  }
  if (out_y) {
    *out_y = maximize_rect.y;
  }
  if (out_w) {
    *out_w = maximize_rect.w;
  }
  if (out_h) {
    *out_h = maximize_rect.h;
  }
}

}  // namespace titlebar
}  // namespace kibaos
