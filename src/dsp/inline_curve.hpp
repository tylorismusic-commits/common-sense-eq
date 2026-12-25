// Common Sense EQ - inline_curve.hpp
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dependency-free ARGB rasteriser for the mixer-strip / TCP / MCP views.
// The editor uses Cairo, but the inline views cannot assume that Cairo is
// loaded in the host's audio process, so this file draws the same model with
// plain pixels.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "curve.hpp"
#include "params.hpp"
#include "util.hpp"

namespace cse {

struct InlineSnapshot {
  Params params;
  float dynDb[8] = {};
  float spectrum[32] = {};
  bool hasSpectrum = false;
  int selectedBand = -1;
};

// Straight-alpha ARGB helpers.  The final buffer is opaque, which keeps the
// Harrison inline-display surface and Reaper's LICE bitmap happy.
inline constexpr uint32_t argb(int r, int g, int b) {
  return 0xff000000u | (static_cast<uint32_t>(r) << 16) |
         (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

inline uint32_t mix(uint32_t dst, uint32_t rgb, float a) {
  a = std::min(std::max(a, 0.0f), 1.0f);
  const float ia = 1.0f - a;
  const int dr = (dst >> 16) & 0xff;
  const int dg = (dst >> 8) & 0xff;
  const int db = dst & 0xff;
  const int sr = (rgb >> 16) & 0xff;
  const int sg = (rgb >> 8) & 0xff;
  const int sb = rgb & 0xff;
  return argb(static_cast<int>(sr * a + dr * ia),
              static_cast<int>(sg * a + dg * ia),
              static_cast<int>(sb * a + db * ia));
}

struct PlotRect {
  float left;
  float top;
  float right;
  float bottom;
};

inline PlotRect plotRect(int width, int height, bool roomForGrid) {
  const float inset = roomForGrid ? 5.0f : 3.0f;
  return {inset, inset, static_cast<float>(width) - inset,
          static_cast<float>(height) - inset};
}

inline float logFreq(float x, const PlotRect& r) {
  const float t = clamp((x - r.left) / std::max(1.0f, r.right - r.left), 0.0f,
                        1.0f);
  return 20.0f * std::pow(1000.0f, t);
}

inline float freqX(float freq, const PlotRect& r) {
  const float t = std::log(std::max(freq, 20.0f) / 20.0f) / std::log(1000.0f);
  return r.left + clamp(t, 0.0f, 1.0f) * (r.right - r.left);
}

inline float dbY(float db, const PlotRect& r) {
  const float t = clamp((30.0f - db) / 60.0f, 0.0f, 1.0f);
  return r.top + t * (r.bottom - r.top);
}

inline float yDb(float y, const PlotRect& r) {
  const float t = clamp((y - r.top) / std::max(1.0f, r.bottom - r.top), 0.0f,
                        1.0f);
  return 30.0f - t * 60.0f;
}

inline uint32_t bandColor(int band) {
  static constexpr uint32_t colors[8] = {
      argb(216, 201, 74), argb(224, 138, 60), argb(229, 207, 106),
      argb(85, 192, 122), argb(79, 185, 168), argb(106, 169, 224),
      argb(165, 138, 216), argb(217, 138, 138)};
  return colors[clamp(band, 0, 7)];
}

inline void put(uint32_t* pixels, int width, int height, int rowSpan, int x,
                int y, uint32_t color, float alpha) {
  if (x < 0 || y < 0 || x >= width || y >= height) {
    return;
  }
  uint32_t* p = pixels + static_cast<size_t>(y) * rowSpan + x;
  *p = mix(*p, color, alpha);
}

inline void fillRect(uint32_t* pixels, int width, int height, int rowSpan,
                     int x0, int y0, int x1, int y1, uint32_t color,
                     float alpha) {
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      put(pixels, width, height, rowSpan, x, y, color, alpha);
    }
  }
}

inline void fillCircle(uint32_t* pixels, int width, int height, int rowSpan,
                       float cx, float cy, float radius, uint32_t color,
                       float alpha) {
  if (radius <= 0.0f) {
    return;
  }
  const int x0 = static_cast<int>(std::floor(cx - radius));
  const int x1 = static_cast<int>(std::ceil(cx + radius));
  const int y0 = static_cast<int>(std::floor(cy - radius));
  const int y1 = static_cast<int>(std::ceil(cy + radius));
  const float r2 = radius * radius;
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const float dx = static_cast<float>(x) + 0.5f - cx;
      const float dy = static_cast<float>(y) + 0.5f - cy;
      if (dx * dx + dy * dy <= r2) {
        put(pixels, width, height, rowSpan, x, y, color, alpha);
      }
    }
  }
}

// Compact 5x7 pixel face for the embedded TCP/MCP readouts.  The editor
// uses DejaVu/Jost-style sans lettering; the embedded view cannot rely on
// Cairo or system fonts, so these short labels are drawn as crisp pixels in
// the same palette and weight.
inline const uint8_t* glyphRows(char ch) {
  if (ch >= 'a' && ch <= 'z') {
    ch = static_cast<char>(ch - 'a' + 'A');
  }
  static constexpr uint8_t kSpace[7] = {0, 0, 0, 0, 0, 0, 0};
  static constexpr uint8_t kDigits[10][7] = {
      {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
      {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
      {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
      {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
      {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
      {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
      {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
      {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
      {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
      {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}};
  if (ch >= '0' && ch <= '9') {
    return kDigits[ch - '0'];
  }
  switch (ch) {
    case 'A': { static constexpr uint8_t g[7] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}; return g; }
    case 'B': { static constexpr uint8_t g[7] = {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}; return g; }
    case 'C': { static constexpr uint8_t g[7] = {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}; return g; }
    case 'D': { static constexpr uint8_t g[7] = {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}; return g; }
    case 'E': { static constexpr uint8_t g[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}; return g; }
    case 'F': { static constexpr uint8_t g[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}; return g; }
    case 'G': { static constexpr uint8_t g[7] = {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E}; return g; }
    case 'H': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}; return g; }
    case 'I': { static constexpr uint8_t g[7] = {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}; return g; }
    case 'J': { static constexpr uint8_t g[7] = {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}; return g; }
    case 'K': { static constexpr uint8_t g[7] = {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}; return g; }
    case 'L': { static constexpr uint8_t g[7] = {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}; return g; }
    case 'M': { static constexpr uint8_t g[7] = {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}; return g; }
    case 'N': { static constexpr uint8_t g[7] = {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}; return g; }
    case 'O': { static constexpr uint8_t g[7] = {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}; return g; }
    case 'P': { static constexpr uint8_t g[7] = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}; return g; }
    case 'Q': { static constexpr uint8_t g[7] = {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}; return g; }
    case 'R': { static constexpr uint8_t g[7] = {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}; return g; }
    case 'S': { static constexpr uint8_t g[7] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}; return g; }
    case 'T': { static constexpr uint8_t g[7] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}; return g; }
    case 'U': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}; return g; }
    case 'V': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}; return g; }
    case 'W': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}; return g; }
    case 'X': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}; return g; }
    case 'Y': { static constexpr uint8_t g[7] = {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}; return g; }
    case 'Z': { static constexpr uint8_t g[7] = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}; return g; }
    case '.': { static constexpr uint8_t g[7] = {0, 0, 0, 0, 0, 0x06, 0x06}; return g; }
    case '+': { static constexpr uint8_t g[7] = {0, 0x04, 0x04, 0x1F, 0x04, 0x04, 0}; return g; }
    case '-': { static constexpr uint8_t g[7] = {0, 0, 0, 0x1F, 0, 0, 0}; return g; }
    case '/': { static constexpr uint8_t g[7] = {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}; return g; }
    case ':': { static constexpr uint8_t g[7] = {0, 0x06, 0x06, 0, 0x06, 0x06, 0}; return g; }
    default: return kSpace;
  }
}

inline int textWidth(const char* text, int scale) {
  int n = 0;
  while (text && text[n]) {
    ++n;
  }
  return n > 0 ? (n * 6 - 1) * scale : 0;
}

inline void drawText(uint32_t* pixels, int width, int height, int rowSpan,
                     const char* text, int x, int y, int scale,
                     uint32_t color, float alpha) {
  if (!text || scale <= 0) {
    return;
  }
  int cx = x;
  for (const char* p = text; *p; ++p, cx += 6 * scale) {
    const uint8_t* rows = glyphRows(*p);
    for (int row = 0; row < 7; ++row) {
      const uint8_t bits = rows[row];
      for (int col = 0; col < 5; ++col) {
        if (bits & (0x10u >> col)) {
          fillRect(pixels, width, height, rowSpan, cx + col * scale,
                   y + row * scale, cx + (col + 1) * scale,
                   y + (row + 1) * scale, color, alpha);
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Embedded layout: TCP is a wide/short horizontal strip with a compact header
// showing the product and selected band; MCP/unknown keeps the compact plot.
// ---------------------------------------------------------------------------
inline int tcpHeaderHeight(int height) {
  if (height >= 84) {
    return 22;
  }
  if (height >= 64) {
    return 18;
  }
  return 14;
}

inline PlotRect tcpPlotRect(int width, int height) {
  const int header = tcpHeaderHeight(height);
  const float padX = width >= 260 ? 6.0f : 4.0f;
  const float top = static_cast<float>(header) + 2.0f;
  const float bottom = static_cast<float>(height) - (height >= 70 ? 5.0f : 4.0f);
  return {padX, top, std::max(padX + 1.0f, static_cast<float>(width) - padX),
          std::max(top + 1.0f, bottom)};
}

inline PlotRect displayPlotRect(int width, int height, bool tcp) {
  if (tcp) {
    return tcpPlotRect(width, height);
  }
  return plotRect(width, height, height >= 34 && width >= 90);
}

inline void formatShortFreq(float hz, char* out, size_t size) {
  if (hz >= 10000.0f) {
    std::snprintf(out, size, "%.0fK", hz * 0.001f);
  } else if (hz >= 1000.0f) {
    std::snprintf(out, size, "%.1fK", hz * 0.001f);
  } else {
    std::snprintf(out, size, "%.0f", hz);
  }
}

inline void formatTcpReadout(const InlineSnapshot& snap, int band, int detail,
                             char* out, size_t size) {
  if (!snap.params.enabled) {
    std::snprintf(out, size, "BYPASS");
    return;
  }
  const BandParams& bp = snap.params.bands[band];
  if (!bp.on) {
    std::snprintf(out, size, "B%d OFF", band + 1);
    return;
  }
  char freq[16] = {};
  formatShortFreq(bp.freq, freq, sizeof(freq));
  const bool dyn = bp.dynOn && bandHasGain(band);
  if (bandHasGain(band)) {
    if (detail >= 2) {
      std::snprintf(out, size, "B%d %sHZ %+.1fDB Q%.2f", band + 1, freq,
                    bp.gainDb, bp.q);
    } else if (detail == 1) {
      std::snprintf(out, size, "B%d %s %+.1f Q%.2f", band + 1, freq,
                    bp.gainDb, bp.q);
    } else {
      std::snprintf(out, size, "B%d %s", band + 1, freq);
    }
    if (dyn && detail >= 1 && size > 8) {
      // Prefix a compact dynamics flag on shorter labels.
      char tmp[48] = {};
      std::snprintf(tmp, sizeof(tmp), "D %s", out);
      std::snprintf(out, size, "%s", tmp);
    }
  } else {
    if (detail >= 1) {
      std::snprintf(out, size, "B%d %sHZ %d", band + 1, freq, bp.slope);
    } else {
      std::snprintf(out, size, "B%d %s", band + 1, freq);
    }
  }
}

inline void drawTcpHeader(const InlineSnapshot& snap, int width, int height,
                          uint32_t* pixels, int rowSpan, int headerH) {
  const uint32_t bg = argb(20, 29, 45);
  const uint32_t line = argb(52, 68, 94);
  const uint32_t accent = argb(127, 211, 168);
  const uint32_t textColor = argb(202, 216, 235);
  const uint32_t muted = argb(139, 152, 173);
  fillRect(pixels, width, height, rowSpan, 0, 0, width, headerH, bg, 1.0f);
  fillRect(pixels, width, height, rowSpan, 0, headerH - 1, width, headerH,
           line, 0.95f);

  int scale = 1;
  if (headerH >= 20 && width >= 320) {
    scale = 2;
  }
  const int textH = 7 * scale;
  const int ty = std::max(0, (headerH - 1 - textH) / 2);

  // A small accent bar anchors the product label on the left.
  const int barW = std::max(2, scale + 1);
  fillRect(pixels, width, height, rowSpan, 4, ty, 4 + barW, ty + textH,
           accent, 0.95f);
  const int brandX = 4 + barW + 4;
  const char* brand = (width >= 440 && scale >= 2) ? "COMMON SENSE EQ" : "CSE";
  int brandW = textWidth(brand, scale);
  if (brandX + brandW > width - 6) {
    brand = "CSE";
    brandW = textWidth(brand, scale);
  }
  drawText(pixels, width, height, rowSpan, brand, brandX, ty, scale,
           textColor, 0.92f);

  const int band = snap.selectedBand >= 0 ? clamp(snap.selectedBand, 0, 7) : 3;
  const int readoutMinX = brandX + brandW + 8;
  const int available = width - 6 - readoutMinX;
  char label[48] = {};
  bool fits = false;
  for (int detail = 2; detail >= 0 && !fits; --detail) {
    formatTcpReadout(snap, band, detail, label, sizeof(label));
    if (textWidth(label, scale) <= available + 2) {
      fits = true;
    }
  }
  if (!fits) {
    std::snprintf(label, sizeof(label), "B%d", band + 1);
  }
  const int labelW = textWidth(label, scale);
  const int labelX = std::max(readoutMinX, width - 7 - labelW);
  const uint32_t bandCol = snap.params.enabled
                               ? bandColor(band)
                               : argb(120, 132, 150);
  const int swatch = std::max(3, 3 * scale);
  if (snap.params.enabled) {
    fillRect(pixels, width, height, rowSpan, labelX - swatch - 5, ty + scale,
             labelX - 5, ty + textH - scale, bandCol, 0.95f);
  }
  const uint32_t labelColor = snap.params.enabled ? bandCol : muted;
  drawText(pixels, width, height, rowSpan, label, labelX, ty, scale,
           labelColor, 0.98f);
}

inline void line(uint32_t* pixels, int width, int height, int rowSpan,
                 float x0, float y0, float x1, float y1, uint32_t color,
                 float alpha) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const int steps = static_cast<int>(std::ceil(std::max(std::fabs(dx),
                                                        std::fabs(dy))));
  if (steps <= 0) {
    put(pixels, width, height, rowSpan, static_cast<int>(std::lround(x0)),
        static_cast<int>(std::lround(y0)), color, alpha);
    return;
  }
  for (int i = 0; i <= steps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(steps);
    const float x = x0 + dx * t;
    const float y = y0 + dy * t;
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = x - ix;
    const float fy = y - iy;
    put(pixels, width, height, rowSpan, ix, iy, color, alpha * (1.0f - fx) * (1.0f - fy));
    put(pixels, width, height, rowSpan, ix + 1, iy, color, alpha * fx * (1.0f - fy));
    put(pixels, width, height, rowSpan, ix, iy + 1, color, alpha * (1.0f - fx) * fy);
    put(pixels, width, height, rowSpan, ix + 1, iy + 1, color, alpha * fx * fy);
  }
}

// Draws one curve evaluated at every pixel column.  Returns false if empty.
inline void drawCurve(uint32_t* pixels, int width, int height, int rowSpan,
                      const InlineSnapshot& snap, const PlotRect& r,
                      bool live) {
  const float sampleRate = 48000.0f;
  const int x0 = static_cast<int>(std::ceil(r.left));
  const int x1 = static_cast<int>(std::floor(r.right));
  float prevX = 0.0f;
  float prevY = 0.0f;
  bool have = false;
  const uint32_t sumColor = argb(226, 236, 240);
  for (int x = x0; x <= x1; ++x) {
    const float f = logFreq(static_cast<float>(x) + 0.5f, r);
    const float db = totalResponseDb(snap.params, live ? snap.dynDb : nullptr,
                                     f, sampleRate);
    const float y = dbY(clamp(db, -30.0f, 30.0f), r);
    if (have) {
      line(pixels, width, height, rowSpan, prevX, prevY, static_cast<float>(x),
           y, sumColor, 0.95f);
    }
    prevX = static_cast<float>(x);
    prevY = y;
    have = true;
  }
}

class InlineDisplay {
public:
  struct Surface {
    unsigned char* data = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;
  };

  Surface* render(const InlineSnapshot& snap, uint32_t width,
                  uint32_t height) {
    if (width < 16 || height < 12) {
      return nullptr;
    }
    width = std::min(width, 2048u);
    height = std::min(height, 512u);
    const size_t count = static_cast<size_t>(width) * height;
    if (pixels_.size() != count) {
      pixels_.assign(count, 0xff0e1420u);
    }
    surface_.data = reinterpret_cast<unsigned char*>(pixels_.data());
    surface_.width = static_cast<int>(width);
    surface_.height = static_cast<int>(height);
    surface_.stride = static_cast<int>(width * 4);
    draw(snap, static_cast<int>(width), static_cast<int>(height));
    return &surface_;
  }

  static void draw(const InlineSnapshot& snap, int width, int height,
                   uint32_t* pixels, int rowSpan) {
    drawInto(snap, width, height, pixels, rowSpan);
  }

  static void drawInto(const InlineSnapshot& snap, int width, int height,
                       uint32_t* pixels, int rowSpan, bool tcp = false) {
    const uint32_t bg = argb(14, 20, 32);
    const uint32_t border = argb(62, 78, 104);
    const uint32_t grid = argb(38, 52, 76);
    const uint32_t zero = argb(92, 112, 144);
    const PlotRect r = displayPlotRect(width, height, tcp);
    const float plotH = r.bottom - r.top;
    const bool roomForGrid =
        tcp ? (plotH >= 26.0f && width >= 110) : (height >= 34 && width >= 90);

    fillRect(pixels, width, height, rowSpan, 0, 0, width, height, bg, 1.0f);
    fillRect(pixels, width, height, rowSpan, 0, 0, width, 1, border, 0.9f);
    fillRect(pixels, width, height, rowSpan, 0, height - 1, width, height,
             border, 0.9f);
    fillRect(pixels, width, height, rowSpan, 0, 0, 1, height, border, 0.9f);
    fillRect(pixels, width, height, rowSpan, width - 1, 0, width, height,
             border, 0.9f);

    if (tcp) {
      drawTcpHeader(snap, width, height, pixels, rowSpan,
                    tcpHeaderHeight(height));
    }

    if (roomForGrid) {
      static constexpr float kFreqs[] = {30, 50, 100, 200, 500, 1000,
                                         2000, 5000, 10000};
      for (float f : kFreqs) {
        const int x = static_cast<int>(std::lround(freqX(f, r)));
        fillRect(pixels, width, height, rowSpan, x, static_cast<int>(r.top), x + 1,
                 static_cast<int>(r.bottom), grid, 0.55f);
      }
      if (!tcp || plotH >= 44.0f) {
        for (float db : {-24.0f, -12.0f, 12.0f, 24.0f}) {
          const int y = static_cast<int>(std::lround(dbY(db, r)));
          fillRect(pixels, width, height, rowSpan, static_cast<int>(r.left), y,
                   static_cast<int>(r.right), y + 1, grid, 0.45f);
        }
      }
    }

    const int zeroY = static_cast<int>(std::lround(dbY(0.0f, r)));
    fillRect(pixels, width, height, rowSpan, static_cast<int>(r.left), zeroY,
             static_cast<int>(r.right), zeroY + 1, zero, 0.9f);

    if (!snap.params.enabled) {
      line(pixels, width, height, rowSpan, r.left, zeroY, r.right, zeroY,
           argb(120, 132, 150), 0.8f);
      return;
    }

    if (snap.hasSpectrum) {
      float prevX = 0.0f;
      float prevY = 0.0f;
      for (int i = 0; i < 32; ++i) {
        const float t = static_cast<float>(i) / 31.0f;
        const float f = 20.0f * std::pow(1000.0f, t);
        const float x = freqX(f, r);
        const float level = clamp((snap.spectrum[i] + 60.0f) / 60.0f, 0.0f, 1.0f);
        const float y = r.bottom - level * (r.bottom - r.top);
        if (i > 0) {
          line(pixels, width, height, rowSpan, prevX, prevY, x, y,
               argb(170, 188, 214), 0.62f);
        }
        prevX = x;
        prevY = y;
      }
    }

    // Filled body under the summed curve, from the curve to 0 dB.
    const int x0 = static_cast<int>(std::ceil(r.left));
    const int x1 = static_cast<int>(std::floor(r.right));
    const uint32_t fillColor = argb(95, 190, 150);
    for (int x = x0; x <= x1; ++x) {
      const float f = logFreq(static_cast<float>(x) + 0.5f, r);
      const float db = totalResponseDb(snap.params, snap.dynDb, f, 48000.0f);
      const int y = static_cast<int>(std::lround(dbY(clamp(db, -30.0f, 30.0f), r)));
      const int ya = std::min(y, zeroY);
      const int yb = std::max(y, zeroY);
      const float dist = std::fabs(static_cast<float>(y - zeroY));
      const float a = 0.10f + 0.10f * std::min(1.0f, dist / 40.0f);
      fillRect(pixels, width, height, rowSpan, x, ya, x + 1, yb, fillColor, a);
    }

    // Individual band curves in their Logic-like colours.
    if (width >= 110) {
      for (int b = 0; b < 8; ++b) {
        if (!snap.params.bands[b].on) {
          continue;
        }
        const uint32_t color = bandColor(b);
        float prevX = 0.0f;
        float prevY = 0.0f;
        bool have = false;
        for (int x = x0; x <= x1; ++x) {
          const float f = logFreq(static_cast<float>(x) + 0.5f, r);
          const BandParams& bp = snap.params.bands[b];
          const float db = bandResponseDb(
              shapeForBand(b), bp.freq, bp.gainDb + snap.dynDb[b],
              effectiveQ(snap.params, b), bp.slope, f, 48000.0f);
          const float y = dbY(clamp(db, -30.0f, 30.0f), r);
          if (have) {
            line(pixels, width, height, rowSpan, prevX, prevY,
                 static_cast<float>(x), y, color, 0.42f);
          }
          prevX = static_cast<float>(x);
          prevY = y;
          have = true;
        }
      }
    }

    // Static (set) curve and the reduction ribbon when dynamics are moving
    // the applied curve.
    bool anyDynamic = false;
    for (int b = 0; b < 8; ++b) {
      if (snap.params.bands[b].dynOn &&
          std::fabs(snap.dynDb[b]) > 0.05f) {
        anyDynamic = true;
      }
    }
    if (anyDynamic) {
      for (int x = x0; x <= x1; ++x) {
        const float f = logFreq(static_cast<float>(x) + 0.5f, r);
        const float liveDb =
            totalResponseDb(snap.params, snap.dynDb, f, 48000.0f);
        const float setDb = totalResponseDb(snap.params, nullptr, f, 48000.0f);
        const int yLive =
            static_cast<int>(std::lround(dbY(clamp(liveDb, -30.0f, 30.0f), r)));
        const int ySet =
            static_cast<int>(std::lround(dbY(clamp(setDb, -30.0f, 30.0f), r)));
        const int ya = std::min(yLive, ySet);
        const int yb = std::max(yLive, ySet);
        fillRect(pixels, width, height, rowSpan, x, ya, x + 1, yb,
                 argb(220, 168, 90), 0.22f);
      }
      drawCurve(pixels, width, height, rowSpan, snap, r, false);
    }
    drawCurve(pixels, width, height, rowSpan, snap, r, true);

    // A compact reduction meter along the bottom edge.
    float maxReduction = 0.0f;
    for (int b = 0; b < 8; ++b) {
      if (snap.params.bands[b].dynOn) {
        maxReduction = std::max(maxReduction, std::fabs(snap.dynDb[b]));
      }
    }
    if (maxReduction > 0.05f) {
      const int meterW = static_cast<int>(
          std::lround((std::min(maxReduction, 24.0f) / 24.0f) *
                      (r.right - r.left)));
      if (meterW > 1) {
        fillRect(pixels, width, height, rowSpan, static_cast<int>(r.left),
                 height - 3, static_cast<int>(r.left) + meterW, height - 1,
                 argb(220, 168, 90), 0.9f);
      }
    }

    // Band handles.  The TCP strip always shows them; the selected band gets
    // a white ring and a tiny band number when there is room.
    const int selectedBand = snap.selectedBand;
    const bool drawHandles = tcp ? (width >= 24 && height >= 20)
                                 : (width >= 90 && height >= 26);
    if (drawHandles) {
      const bool labelBands =
          tcp && width >= 240 && (r.bottom - r.top) >= 34.0f;
      for (int b = 0; b < 8; ++b) {
        const BandParams& bp = snap.params.bands[b];
        if (!bp.on) {
          continue;
        }
        const float x = freqX(bp.freq, r);
        const float y = dbY(clamp(bp.gainDb + snap.dynDb[b], -30.0f, 30.0f), r);
        const bool isSelected = tcp && b == selectedBand;
        if (tcp) {
          const bool compact = height < 60;
          const float rad = isSelected ? (compact ? 3.0f : 4.0f)
                                       : (compact ? 2.0f : 2.5f);
          if (isSelected) {
            fillCircle(pixels, width, height, rowSpan, x, y, rad + 2.0f,
                       argb(245, 250, 252), 0.85f);
          } else {
            fillCircle(pixels, width, height, rowSpan, x, y, rad + 1.0f,
                       argb(10, 15, 24), 0.85f);
          }
          fillCircle(pixels, width, height, rowSpan, x, y, rad,
                     bandColor(b), 0.97f);
          fillCircle(pixels, width, height, rowSpan, x, y,
                     isSelected ? 1.5f : 1.0f, argb(245, 250, 252), 0.95f);
          if (labelBands) {
            char digit[2] = {static_cast<char>('1' + b), '\0'};
            int tx = static_cast<int>(std::lround(x)) + static_cast<int>(rad) + 2;
            int ty = static_cast<int>(std::lround(y)) - 8;
            if (tx > static_cast<int>(r.right) - 7) {
              tx = static_cast<int>(std::lround(x)) - static_cast<int>(rad) - 7;
            }
            if (ty < static_cast<int>(r.top)) {
              ty = static_cast<int>(r.top);
            }
            drawText(pixels, width, height, rowSpan, digit, tx, ty, 1,
                     argb(226, 236, 240), 0.8f);
          }
        } else {
          const int rad = (b == 0 || b == 7) ? 1 : 2;
          for (int yy = -rad; yy <= rad; ++yy) {
            for (int xx = -rad; xx <= rad; ++xx) {
              put(pixels, width, height, rowSpan,
                  static_cast<int>(std::lround(x)) + xx,
                  static_cast<int>(std::lround(y)) + yy, bandColor(b), 0.95f);
            }
          }
          put(pixels, width, height, rowSpan,
              static_cast<int>(std::lround(x)),
              static_cast<int>(std::lround(y)), argb(245, 250, 252), 0.9f);
        }
      }
    }
  }

  // Geometry used by Reaper's embedded mouse handling.
  static PlotRect plotFor(int width, int height, bool tcp) {
    return displayPlotRect(width, height, tcp);
  }

  static int hitBand(const InlineSnapshot& snap, int width, int height,
                     float mx, float my, bool tcp = false,
                     bool includeDisabled = false) {
    const PlotRect r = displayPlotRect(width, height, tcp);
    int best = -1;
    const float radius = tcp ? 13.0f : 14.0f;
    float bestDist = radius * radius;
    for (int b = 0; b < 8; ++b) {
      const BandParams& bp = snap.params.bands[b];
      if (!bp.on && !includeDisabled) {
        continue;
      }
      const float x = freqX(bp.freq, r);
      const float y = dbY(clamp(bp.gainDb + snap.dynDb[b], -30.0f, 30.0f), r);
      const float dx = mx - x;
      const float dy = my - y;
      const float d = dx * dx + dy * dy;
      if (d < bestDist) {
        bestDist = d;
        best = b;
      }
    }
    return best;
  }

  static float dbAtPoint(int width, int height, float my,
                         bool tcp = false) {
    return yDb(my, displayPlotRect(width, height, tcp));
  }

  static float freqAtPoint(int width, int height, float mx,
                           bool tcp = false) {
    return logFreq(mx, displayPlotRect(width, height, tcp));
  }

private:
  void draw(const InlineSnapshot& snap, int width, int height) {
    drawInto(snap, width, height, pixels_.data(), width);
  }

  std::vector<uint32_t> pixels_;
  Surface surface_;
};

} // namespace cse
