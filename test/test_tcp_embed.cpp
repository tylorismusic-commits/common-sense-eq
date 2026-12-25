// Common Sense EQ - REAPER TCP embedded display test
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

#include <clap/clap.h>

#include "clap/reaper_embed.hpp"
#include "cse/param_info.hpp"
#include "dsp/inline_curve.hpp"

namespace {

int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}

int gShowRequests = 0;
void hostResizeHintsChanged(const clap_host_t*) {}
bool hostRequestResize(const clap_host_t*, uint32_t, uint32_t) { return false; }
bool hostRequestShow(const clap_host_t*) {
  ++gShowRequests;
  return true;
}
bool hostRequestHide(const clap_host_t*) { return false; }
void hostClosed(const clap_host_t*, bool) {}

const clap_host_gui_t gHostGui = {
    &hostResizeHintsChanged, &hostRequestResize, &hostRequestShow,
    &hostRequestHide,        &hostClosed};

const void* hostGetExtension(const clap_host_t*, const char* id) {
  if (id && !std::strcmp(id, CLAP_EXT_GUI)) {
    return &gHostGui;
  }
  return nullptr;
}
void hostRequestRestart(const clap_host_t*) {}
void hostRequestProcess(const clap_host_t*) {}
void hostRequestCallback(const clap_host_t*) {}

const clap_host_t gHost = {
    CLAP_VERSION,
    nullptr,
    "TCP embed test host",
    "tylor",
    "https://example.invalid",
    "0.1",
    &hostGetExtension,
    &hostRequestRestart,
    &hostRequestProcess,
    &hostRequestCallback};

struct FakeBitmap : reaper::IBitmap {
  int w = 400;
  int h = 100;
  bool flippedMode = false;
  std::vector<unsigned int> pixels;
  FakeBitmap() : pixels(static_cast<size_t>(w) * h, 0u) {}
  unsigned int* getBits() override { return pixels.data(); }
  int getWidth() override { return w; }
  int getHeight() override { return h; }
  int getRowSpan() override { return w; }
  bool isFlipped() override { return flippedMode; }
  bool resize(int nw, int nh) override {
    w = nw;
    h = nh;
    pixels.assign(static_cast<size_t>(w) * h, 0u);
    return true;
  }
};

struct Draw {
  reaper::DrawInfo info{};
  void set(int context, int width, int height, int x = 0, int y = 0,
           int wheel = 0) {
    info = reaper::DrawInfo{};
    info.context = context;
    info.dpi = 256;
    info.width = width;
    info.height = height;
    info.mouse_x = x;
    info.mouse_y = y;
    info.mousewheel_amt = wheel;
  }
};

double getValue(const clap_plugin_params_t* params, const clap_plugin_t* plugin,
                uint32_t id) {
  double value = 0.0;
  if (params) {
    params->get_value(plugin, id, &value);
  }
  return value;
}

void snapshotFromParams(const clap_plugin_params_t* params,
                        const clap_plugin_t* plugin, cse::InlineSnapshot& snap) {
  snap = cse::InlineSnapshot{};
  auto get = [&](uint32_t id) {
    return static_cast<float>(getValue(params, plugin, id));
  };
  snap.params.enabled = get(cse::PORT_ENABLE) > 0.5f;
  snap.params.qCouple = get(cse::PORT_Q_COUPLE) > 0.5f;
  for (int b = 0; b < 8; ++b) {
    cse::BandParams& bp = snap.params.bands[b];
    bp.on = get(cse::bandParam(b, cse::kSlotOn)) > 0.5f;
    bp.freq = get(cse::bandParam(b, cse::kSlotFreq));
    bp.gainDb = get(cse::bandParam(b, cse::kSlotGain));
    bp.q = get(cse::bandParam(b, cse::kSlotQ));
    bp.slope =
        static_cast<int>(std::lround(get(cse::bandParam(b, cse::kSlotSlope))));
    bp.dynOn = get(cse::bandParam(b, cse::kSlotDynOn)) > 0.5f;
  }
}

void nodePoint(const cse::InlineSnapshot& snap, int band, int w, int h,
               bool tcp, int& x, int& y) {
  const cse::PlotRect r = cse::InlineDisplay::plotFor(w, h, tcp);
  const cse::BandParams& bp = snap.params.bands[band];
  x = static_cast<int>(std::lround(cse::freqX(bp.freq, r)));
  y = static_cast<int>(std::lround(
      cse::dbY(cse::clamp(bp.gainDb + snap.dynDb[band], -30.0f, 30.0f), r)));
}

void paint(const reaper::EmbedUI* embed, const clap_plugin_t* plugin,
           FakeBitmap& bitmap, int context, int w, int h) {
  bitmap.resize(w, h);
  Draw d;
  d.set(context, w, h);
  check(embed->inline_editor(plugin, reaper::WM_PAINT, &bitmap, &d.info) == 1,
        "embedded UI paints");
}

unsigned checksum(const FakeBitmap& bitmap) {
  unsigned sum = 0;
  for (unsigned v : bitmap.pixels) {
    sum += v;
  }
  return sum;
}

bool hasDistinctPixels(const FakeBitmap& bitmap, int x0, int y0, int x1,
                       int y1) {
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > bitmap.w) x1 = bitmap.w;
  if (y1 > bitmap.h) y1 = bitmap.h;
  unsigned first = 0;
  bool have = false;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const unsigned v = bitmap.pixels[static_cast<size_t>(y) * bitmap.w + x];
      if (!have) {
        first = v;
        have = true;
      } else if (v != first) {
        return true;
      }
    }
  }
  return false;
}

int countBrightHeaderPixels(const FakeBitmap& bitmap, int headerH) {
  int count = 0;
  // Header background is argb(20, 29, 45) = 0xff141d2d.
  const unsigned bg = 0xff141d2du;
  for (int y = 1; y < headerH - 1 && y < bitmap.h; ++y) {
    for (int x = 1; x < bitmap.w - 1; ++x) {
      const unsigned v = bitmap.pixels[static_cast<size_t>(y) * bitmap.w + x];
      if (v != bg && v != 0u) {
        ++count;
      }
    }
  }
  return count;
}

} // namespace

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "build/clap/CommonSenseEQ.clap";
  const char* id = argc > 2 ? argv[2] : "com.tylorismusic.commonsense";

  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  check(lib != nullptr, "CLAP loads");
  if (!lib) {
    std::printf("%s\n", dlerror());
    return 1;
  }
  auto* entry =
      static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
  check(entry != nullptr, "clap_entry exported");
  if (!entry || !entry->init(path)) {
    std::printf("entry init failed\n");
    dlclose(lib);
    return 1;
  }
  auto* factory = static_cast<const clap_plugin_factory_t*>(
      entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  check(factory != nullptr, "plugin factory");
  const clap_plugin_t* plugin =
      factory ? factory->create_plugin(factory, &gHost, id) : nullptr;
  check(plugin != nullptr, "plugin created");
  if (!plugin) {
    entry->deinit();
    dlclose(lib);
    return 1;
  }
  check(plugin->init(plugin), "plugin init");

  auto* embed = static_cast<const reaper::EmbedUI*>(
      plugin->get_extension(plugin, reaper::kExtensionId));
  auto* params = static_cast<const clap_plugin_params_t*>(
      plugin->get_extension(plugin, CLAP_EXT_PARAMS));
  check(embed != nullptr, "REAPER embedded UI extension");
  check(params != nullptr, "params extension");
  if (!embed || !params) {
    plugin->destroy(plugin);
    entry->deinit();
    dlclose(lib);
    return 1;
  }
  check(embed->inline_editor(plugin, reaper::WM_IS_SUPPORTED, nullptr,
                             nullptr) == 1,
        "embedded UI supported");

  // -------------------------------------------------------------------------
  // Context-aware size hints
  // -------------------------------------------------------------------------
  reaper::SizeHints tcpHints{};
  tcpHints.flags = 1;
  check(embed->inline_editor(plugin, reaper::WM_GETMINMAXINFO, nullptr,
                             &tcpHints) == 1,
        "TCP size hints returned");
  check(tcpHints.preferred_aspect >= 4 * 65536,
        "TCP preferred aspect is wide");
  check(tcpHints.minimum_aspect >= 2 * 65536 &&
            tcpHints.minimum_aspect <= tcpHints.preferred_aspect,
        "TCP minimum aspect allows a short strip");
  check(tcpHints.min_width == 120 && tcpHints.min_height == 40,
        "TCP minimum size is 120x40");
  check(tcpHints.max_width == 1800 && tcpHints.max_height == 300,
        "TCP maximum size is 1800x300");

  reaper::SizeHints mcpHints{};
  mcpHints.flags = 2;
  check(embed->inline_editor(plugin, reaper::WM_GETMINMAXINFO, nullptr,
                             &mcpHints) == 1,
        "MCP size hints returned");
  check(mcpHints.preferred_aspect != tcpHints.preferred_aspect,
        "MCP aspect differs from TCP");
  check(mcpHints.preferred_aspect <= 2 * 65536,
        "MCP fallback is compact/square");
  check(mcpHints.min_height > tcpHints.min_height,
        "MCP fallback is taller than the TCP strip");

  reaper::SizeHints unknownHints{};
  unknownHints.flags = 0;
  check(embed->inline_editor(plugin, reaper::WM_GETMINMAXINFO, nullptr,
                             &unknownHints) == 1,
        "unknown-context size hints returned");
  check(unknownHints.preferred_aspect == mcpHints.preferred_aspect,
        "unknown context uses compact fallback");

  // -------------------------------------------------------------------------
  // TCP paint at wide and small short sizes
  // -------------------------------------------------------------------------
  FakeBitmap bitmap;
  const int sizes[][2] = {{400, 100}, {180, 56}};
  for (const auto& size : sizes) {
    paint(embed, plugin, bitmap, 1, size[0], size[1]);
    check(bitmap.w == size[0] && bitmap.h == size[1], "bitmap keeps host size");
    check(checksum(bitmap) != 0, "TCP bitmap has content");
    check(hasDistinctPixels(bitmap, 2, 2, bitmap.w - 2, bitmap.h - 2),
          "TCP bitmap is not a flat fill");
    const int headerH = cse::tcpHeaderHeight(bitmap.h);
    check(countBrightHeaderPixels(bitmap, headerH) > 24,
          "TCP header draws text/readout pixels");
    const cse::PlotRect plot =
        cse::InlineDisplay::plotFor(bitmap.w, bitmap.h, true);
    check(plot.top > headerH * 0.5f && plot.bottom > plot.top + 8.0f,
          "TCP plot sits below the header with room for the curve");
  }

  // -------------------------------------------------------------------------
  // TCP interactions at 400x100
  // -------------------------------------------------------------------------
  constexpr int kW = 400;
  constexpr int kH = 100;
  paint(embed, plugin, bitmap, 1, kW, kH);
  cse::InlineSnapshot snap;
  snapshotFromParams(params, plugin, snap);

  const int band = 3; // Bell 2, 270 Hz, 0 dB by default.
  const double beforeFreq =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotFreq));
  const double beforeGain =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotGain));
  const double beforeQ =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotQ));
  check(std::fabs(beforeGain) < 0.01, "band starts at 0 dB");

  int nx = 0, ny = 0;
  nodePoint(snap, band, kW, kH, true, nx, ny);
  Draw d;
  d.set(1, kW, kH, nx, ny);
  check(embed->inline_editor(plugin, reaper::WM_LBUTTONDOWN, nullptr, &d.info) ==
            reaper::RETNOTIFY_INVALIDATE,
        "TCP click hits a band marker");
  d.set(1, kW, kH, nx + 60, ny - 12);
  check(embed->inline_editor(plugin, reaper::WM_MOUSEMOVE, nullptr, &d.info) ==
            reaper::RETNOTIFY_INVALIDATE,
        "TCP drag invalidates");
  embed->inline_editor(plugin, reaper::WM_LBUTTONUP, nullptr, &d.info);
  const double afterFreq =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotFreq));
  const double afterGain =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotGain));
  check(afterFreq > beforeFreq * 1.2, "TCP drag raises frequency");
  check(afterGain > beforeGain + 1.0, "TCP drag raises gain");

  snapshotFromParams(params, plugin, snap);
  nodePoint(snap, band, kW, kH, true, nx, ny);
  d.set(1, kW, kH, nx, ny, 120);
  check(embed->inline_editor(plugin, reaper::WM_MOUSEWHEEL, nullptr, &d.info) ==
            reaper::RETNOTIFY_INVALIDATE,
        "TCP wheel invalidates");
  const double afterQ =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotQ));
  check(afterQ > beforeQ * 1.05, "TCP wheel changes Q");

  d.set(1, kW, kH, nx, ny);
  check(embed->inline_editor(plugin, reaper::WM_RBUTTONUP, nullptr, &d.info) ==
            reaper::RETNOTIFY_INVALIDATE,
        "TCP right-click toggles band off");
  check(getValue(params, plugin, cse::bandParam(band, cse::kSlotOn)) < 0.5,
        "TCP right-click disables the band");
  check(embed->inline_editor(plugin, reaper::WM_RBUTTONUP, nullptr, &d.info) ==
            reaper::RETNOTIFY_INVALIDATE,
        "TCP right-click toggles band back on");
  check(getValue(params, plugin, cse::bandParam(band, cse::kSlotOn)) > 0.5,
        "TCP right-click re-enables the band");

  snapshotFromParams(params, plugin, snap);
  nodePoint(snap, band, kW, kH, true, nx, ny);
  const double freqBeforeReset =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotFreq));
  d.set(1, kW, kH, nx, ny);
  check(embed->inline_editor(plugin, reaper::WM_LBUTTONDBLCLK, nullptr,
                             &d.info) == reaper::RETNOTIFY_INVALIDATE,
        "TCP double-click resets band");
  check(std::fabs(getValue(params, plugin, cse::bandParam(band,
                                                         cse::kSlotGain))) <
            0.01,
        "TCP double-click resets gain");
  check(std::fabs(getValue(params, plugin, cse::bandParam(band,
                                                         cse::kSlotFreq)) -
                  freqBeforeReset) < 0.01,
        "TCP band double-click leaves frequency alone");

  // Double-click on empty space asks the host to show the full editor.
  snapshotFromParams(params, plugin, snap);
  int ex = -1, ey = -1;
  for (int y = static_cast<int>(snap.params.enabled ? 30 : 0); y < kH - 4 &&
                                                              ex < 0; y += 4) {
    for (int x = 8; x < kW - 8; x += 4) {
      if (cse::InlineDisplay::hitBand(snap, kW, kH, static_cast<float>(x),
                                      static_cast<float>(y), true) < 0) {
        ex = x;
        ey = y;
        break;
      }
    }
  }
  check(ex >= 0, "found empty TCP area");
  gShowRequests = 0;
  const double gainBeforeEmpty = getValue(
      params, plugin, cse::bandParam(band, cse::kSlotGain));
  d.set(1, kW, kH, ex, ey);
  embed->inline_editor(plugin, reaper::WM_LBUTTONDBLCLK, nullptr, &d.info);
  check(gShowRequests == 1,
        "TCP double-click empty area requests the full editor");
  check(std::fabs(getValue(params, plugin, cse::bandParam(band,
                                                         cse::kSlotGain)) -
                  gainBeforeEmpty) < 0.01,
        "TCP empty double-click leaves bands untouched");

  // -------------------------------------------------------------------------
  // MCP / compact fallback still paints and interacts
  // -------------------------------------------------------------------------
  paint(embed, plugin, bitmap, 2, 320, 90);
  check(checksum(bitmap) != 0, "MCP bitmap has content");
  check(hasDistinctPixels(bitmap, 2, 2, bitmap.w - 2, bitmap.h - 2),
        "MCP bitmap is not a flat fill");
  snapshotFromParams(params, plugin, snap);
  const double mcpFreqBefore =
      getValue(params, plugin, cse::bandParam(band, cse::kSlotFreq));
  nodePoint(snap, band, 320, 90, false, nx, ny);
  d.set(2, 320, 90, nx, ny);
  embed->inline_editor(plugin, reaper::WM_LBUTTONDOWN, nullptr, &d.info);
  d.set(2, 320, 90, nx + 30, ny);
  embed->inline_editor(plugin, reaper::WM_MOUSEMOVE, nullptr, &d.info);
  embed->inline_editor(plugin, reaper::WM_LBUTTONUP, nullptr, &d.info);
  check(getValue(params, plugin, cse::bandParam(band, cse::kSlotFreq)) >
            mcpFreqBefore * 1.05,
        "MCP drag still changes frequency");

  plugin->destroy(plugin);
  entry->deinit();
  dlclose(lib);

  if (failures == 0) {
    std::printf("TCP embedded UI test passed\n");
    return 0;
  }
  std::printf("%d failure(s)\n", failures);
  return 1;
}
