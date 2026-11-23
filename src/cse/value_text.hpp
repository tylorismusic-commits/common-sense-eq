// Common Sense EQ — parameter readout text.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared by the CLAP host glue, the LV2 insert peer and the tests, so a value
// is formatted identically everywhere.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>

#include "param_info.hpp"

namespace cse {

inline void formatValue(const ParamInfo& info, double value, char* out,
                        uint32_t size) {
  if (info.toggle) {
    std::snprintf(out, size, "%s", value > 0.5 ? "On" : "Off");
    return;
  }
  if (info.enumeration) {
    for (int i = 0; i < info.pointCount; ++i) {
      if (std::fabs(info.points[i].value - value) < 0.001) {
        std::snprintf(out, size, "%s", info.points[i].label);
        return;
      }
    }
    std::snprintf(out, size, "%.0f", value);
    return;
  }
  const char* symbol = info.symbol;
  if (std::strstr(symbol, "_freq")) {
    if (value >= 1000.0) {
      std::snprintf(out, size, "%.0f Hz", value);
    } else if (value >= 100.0) {
      std::snprintf(out, size, "%.0f Hz", value);
    } else {
      std::snprintf(out, size, "%.1f Hz", value);
    }
  } else if (std::strstr(symbol, "attack") ||
             std::strstr(symbol, "release")) {
    if (value >= 1000.0) {
      std::snprintf(out, size, "%.2f s", value * 0.001);
    } else if (value >= 100.0) {
      std::snprintf(out, size, "%.0f ms", value);
    } else {
      std::snprintf(out, size, "%.1f ms", value);
    }
  } else if (std::strstr(symbol, "_q")) {
    std::snprintf(out, size, "%.2f", value);
  } else if (std::strstr(symbol, "ratio")) {
    std::snprintf(out, size, "%.1f:1", value);
  } else if (std::strstr(symbol, "_gain") || std::strstr(symbol, "range") ||
             std::strstr(symbol, "threshold")) {
    std::snprintf(out, size, "%+.1f dB", value);
  } else if (std::strstr(symbol, "slope")) {
    std::snprintf(out, size, "%.0f dB/Oct", value);
  } else {
    std::snprintf(out, size, "%.2f", value);
  }
}

} // namespace cse
