// Suite — CLAP host track identity helper
// SPDX-License-Identifier: GPL-3.0-or-later
//
// REAPER exposes clap.track-info/1 for every CLAP plug-in instance.  Channel
// strips and insert plug-ins both publish this identity over the Suite peer
// bus so Suite Control can keep an insert picker scoped to the track the
// selected channel strip is actually on.
#pragma once

#include <cstdint>
#include <cstring>

#include <clap/clap.h>

namespace suite {

struct HostTrackIdentity {
  uint64_t key = 0;
  char name[48] = {};
};

inline uint64_t trackHashBytes(uint64_t h, const void* data, size_t n) noexcept {
  const auto* p = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < n; ++i) {
    h ^= static_cast<uint64_t>(p[i]);
    h *= 1099511628211ull;
  }
  return h;
}

inline HostTrackIdentity queryHostTrack(const clap_host_t* host) noexcept {
  HostTrackIdentity out;
  if (!host || !host->get_extension) return out;
  const auto* ext = static_cast<const clap_host_track_info_t*>(
      host->get_extension(host, CLAP_EXT_TRACK_INFO));
  if (!ext) {
    ext = static_cast<const clap_host_track_info_t*>(
        host->get_extension(host, CLAP_EXT_TRACK_INFO_COMPAT));
  }
  if (!ext || !ext->get) return out;
  clap_track_info_t info{};
  if (!ext->get(host, &info)) return out;
  if (info.flags == 0) return out;

  if (info.flags & CLAP_TRACK_INFO_HAS_TRACK_NAME) {
    size_t n = 0;
    while (n < CLAP_NAME_SIZE && info.name[n] && n + 1 < sizeof(out.name)) {
      out.name[n] = info.name[n];
      ++n;
    }
    out.name[n] = '\0';
  }
  if (out.name[0] == '\0') std::strncpy(out.name, "Track", sizeof(out.name) - 1);

  // Name is the primary identity; colour/type/channel count disambiguate
  // tracks that share a name.  Same track gives the same hash for every
  // plug-in instance loaded on it.
  uint64_t h = 1469598103934665603ull;
  h = trackHashBytes(h, out.name, std::strlen(out.name));
  h = trackHashBytes(h, &info.flags, sizeof(info.flags));
  if (info.flags & CLAP_TRACK_INFO_HAS_TRACK_COLOR) {
    const uint32_t rgba = info.color.alpha << 24 | info.color.red << 16 |
                          info.color.green << 8 | info.color.blue;
    h = trackHashBytes(h, &rgba, sizeof(rgba));
  }
  if (info.flags & CLAP_TRACK_INFO_HAS_AUDIO_CHANNEL) {
    h = trackHashBytes(h, &info.audio_channel_count,
                       sizeof(info.audio_channel_count));
    if (info.audio_port_type) {
      h = trackHashBytes(h, info.audio_port_type,
                         std::strlen(info.audio_port_type));
    }
  }
  out.key = h ? h : 1;
  return out;
}

} // namespace suite
