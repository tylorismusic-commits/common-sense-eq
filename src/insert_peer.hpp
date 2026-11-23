// Common Sense EQ — insert peer glue (Suite Control protocol v5).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The peer header is a copy of suite-control/src/peer.hpp; the segment version
// guard rejects any mismatch.  Parameters are addressed densely (0..100) in
// the peer, while the plug-in uses port ids (4..104) — kParams[i].index is the
// mapping.
#pragma once

#include <algorithm>
#include <cstdio>

#include "cse/param_info.hpp"
#include "peer.hpp"

namespace cse {

inline void peerText(char* dst, size_t size, const char* text) {
  std::snprintf(dst, size, "%s", text ? text : "");
}

inline void fillParamMeta(suite::peer::ParamMeta* out) {
  for (int i = 0; i < kParamCount; ++i) {
    const ParamInfo& info = kParams[i];
    suite::peer::ParamMeta& meta = out[i];
    meta = suite::peer::ParamMeta{};
    peerText(meta.symbol, sizeof(meta.symbol), info.symbol);
    peerText(meta.name, sizeof(meta.name), info.name);
    peerText(meta.group, sizeof(meta.group),
             info.group >= 0 && info.group < kGroupCount
                 ? kGroupNames[info.group]
                 : "Global");
    const char* unit = "";
    switch (info.unit) {
      case Unit::Db: unit = "dB"; break;
      case Unit::Hz: unit = "Hz"; break;
      case Unit::Ms: unit = "ms"; break;
      case Unit::Percent: unit = "%"; break;
      case Unit::Unitless: break;
    }
    peerText(meta.unit, sizeof(meta.unit), unit);
    meta.min = info.min;
    meta.max = info.max;
    meta.def = info.def;
    if (info.toggle) meta.flags |= suite::peer::kMetaToggle;
    if (info.logarithmic) meta.flags |= suite::peer::kMetaLog;
    if (info.enumeration) {
      const uint32_t count = std::min<uint32_t>(
          static_cast<uint32_t>(info.pointCount), suite::peer::kMaxLabels);
      meta.labelCount = count;
      for (uint32_t p = 0; p < count; ++p) {
        peerText(meta.label[p], sizeof(meta.label[p]), info.points[p].label);
        meta.labelValue[p] = static_cast<float>(info.points[p].value);
      }
    }
  }
}

struct InsertLink {
  uint32_t bus = 0;
  uint32_t channel = 0;
  uint32_t slot = 0;
};

} // namespace cse
