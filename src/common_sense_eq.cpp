// Common Sense EQ - LV2 wrapper
// SPDX-License-Identifier: GPL-3.0-or-later
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
#include <vector>

#include <lv2/atom/atom.h>
#include <lv2/core/lv2.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>

#include "cse/param_info.hpp"
#include "cse/value_text.hpp"
#include "dsp/curve.hpp"
#include "dsp/inline_curve.hpp"
#include "dsp/params.hpp"
#include "dsp/strip.hpp"
#include "insert_peer.hpp"

namespace cse {

inline constexpr const char* kInlineInterfaceURI =
    "http://harrisonconsoles.com/lv2/inlinedisplay#interface";
inline constexpr const char* kInlineQueueDrawURI =
    "http://harrisonconsoles.com/lv2/inlinedisplay#queue_draw";

struct InlineDisplaySurface {
  unsigned char* data = nullptr;
  int width = 0;
  int height = 0;
  int stride = 0;
};

struct InlineDisplayQueueDraw {
  void* handle = nullptr;
  void (*queue_draw)(void* handle) = nullptr;
};

struct InlineDisplayInterface {
  InlineDisplaySurface* (*render)(void* instance, uint32_t width,
                                  uint32_t height) = nullptr;
};

class Instance {
public:
  float* ports[PORT_COUNT] = {};
  float sampleRate = 48000.0f;
  Strip strip;
  Params params;
  InlineDisplay display;
  InlineDisplaySurface surface;
  const InlineDisplayQueueDraw* queueDraw = nullptr;
  uint32_t blocks = 0;

  // Seqlock-protected snapshot for the GUI thread renderer.
  std::atomic<uint32_t> seq{0};
  InlineSnapshot snapshot;

  // Insert peer (protocol v5).  The host owns the control ports and rewrites
  // them every block, so remote edits live in an override layer that readPort
  // consults; a real host change clears the override.
  suite::peer::Client peer;
  bool peerRegistered = false;
  std::thread peerThread;
  std::atomic<bool> peerRun{false};
  std::atomic<uint32_t> linkBus{0};
  std::atomic<uint32_t> linkChannel{0};
  std::atomic<uint32_t> linkSlot{0};
  std::atomic<float> remoteValue[PORT_COUNT];
  std::atomic<uint8_t> remoteOn[PORT_COUNT];
  float hostLast[PORT_COUNT] = {};
  const LV2_URID_Map* uridMap = nullptr;
  uint32_t chunkType = 0;
  uint32_t stateKey = 0;

  void publish() noexcept {
    const uint32_t s = seq.load(std::memory_order_relaxed);
    seq.store(s + 1, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    snapshot.params = params;
    for (uint32_t b = 0; b < 8; ++b) {
      snapshot.dynDb[b] = strip.dynDb(static_cast<int>(b));
    }
    const float* spec = strip.spectrum();
    std::memcpy(snapshot.spectrum, spec, sizeof(snapshot.spectrum));
    snapshot.hasSpectrum = strip.spectrumPrimed();
    seq.store(s + 2, std::memory_order_release);
  }

  bool copySnapshot(InlineSnapshot& out) noexcept {
    for (int attempt = 0; attempt < 4; ++attempt) {
      const uint32_t s1 = seq.load(std::memory_order_acquire);
      if (s1 & 1u) {
        continue;
      }
      out = snapshot;
      std::atomic_thread_fence(std::memory_order_acquire);
      const uint32_t s2 = seq.load(std::memory_order_acquire);
      if (s1 == s2) {
        return true;
      }
    }
    return false;
  }
};

static float clampToInfo(uint32_t index, float value,
                         float fallback) noexcept {
  const ParamInfo* info = infoFor(index);
  if (!info) {
    return fallback;
  }
  if (!std::isfinite(value)) {
    return fallback;
  }
  return clamp(value, std::min(info->min, info->max),
               std::max(info->min, info->max));
}

static float readPort(Instance* self, uint32_t index) noexcept {
  const ParamInfo* info = infoFor(index);
  const float fallback = info ? info->def : 0.0f;
  if (index < PORT_COUNT &&
      self->remoteOn[index].load(std::memory_order_acquire)) {
    return self->remoteValue[index].load(std::memory_order_relaxed);
  }
  float value = fallback;
  if (index < PORT_COUNT && self->ports[index]) {
    value = self->ports[index][0];
  }
  return clampToInfo(index, value, fallback);
}

static void readParams(Instance* self, Params& p) noexcept {
  p.enabled = readPort(self, PORT_ENABLE) > 0.5f;
  p.outputGainDb = readPort(self, PORT_OUTPUT_GAIN);
  p.analyzerMode = static_cast<int>(std::lround(readPort(self, PORT_ANALYZER_MODE)));
  p.qCouple = readPort(self, PORT_Q_COUPLE) > 0.5f;
  p.processing = static_cast<int>(std::lround(readPort(self, PORT_PROCESSING)));
  for (int b = 0; b < 8; ++b) {
    BandParams& bp = p.bands[b];
    bp.on = readPort(self, bandParam(b, kSlotOn)) > 0.5f;
    bp.freq = readPort(self, bandParam(b, kSlotFreq));
    bp.gainDb = readPort(self, bandParam(b, kSlotGain));
    bp.q = readPort(self, bandParam(b, kSlotQ));
    bp.slope = static_cast<int>(std::lround(readPort(self, bandParam(b, kSlotSlope))));
    bp.dynOn = readPort(self, bandParam(b, kSlotDynOn)) > 0.5f;
    bp.dynThresholdDb = readPort(self, bandParam(b, kSlotDynThreshold));
    bp.dynRatio = readPort(self, bandParam(b, kSlotDynRatio));
    bp.dynAttackMs = readPort(self, bandParam(b, kSlotDynAttack));
    bp.dynReleaseMs = readPort(self, bandParam(b, kSlotDynRelease));
    bp.dynRangeDb = readPort(self, bandParam(b, kSlotDynRange));
    bp.dynMode = static_cast<int>(std::lround(readPort(self, bandParam(b, kSlotDynMode))));
  }
}

static void readParams(Instance* self) noexcept {
  readParams(self, self->params);
}

static void writeTelemetry(Instance* self) noexcept {
  for (uint32_t b = 0; b < kSpectrumCount; ++b) {
    if (self->ports[PORT_SPECTRUM_1 + b]) {
      self->ports[PORT_SPECTRUM_1 + b][0] = self->strip.spectrum()[b];
    }
  }
  for (uint32_t b = 0; b < kGrCount; ++b) {
    if (self->ports[PORT_GR_1 + b]) {
      self->ports[PORT_GR_1 + b][0] =
          self->strip.dynDb(static_cast<int>(b));
    }
  }
}

} // namespace cse

using namespace cse;

extern "C" LV2_Handle lv2_instantiate(const LV2_Descriptor*, double rate,
                                      const char*, const LV2_Feature* const* features) {
  Instance* self = new (std::nothrow) Instance();
  if (!self) {
    return nullptr;
  }
  for (const LV2_Feature* const* f = features; f && *f; ++f) {
    if (!std::strcmp((*f)->URI, kInlineQueueDrawURI) && (*f)->data) {
      self->queueDraw = static_cast<const InlineDisplayQueueDraw*>(
          static_cast<const void*>((*f)->data));
    } else if (!std::strcmp((*f)->URI, LV2_URID__map) && (*f)->data) {
      self->uridMap = static_cast<const LV2_URID_Map*>(f[0]->data);
      self->chunkType =
          self->uridMap->map(self->uridMap->handle, LV2_ATOM__Chunk);
      self->stateKey = self->uridMap->map(
          self->uridMap->handle,
          "https://github.com/tylorismusic-commits/common-sense-eq#insert");
    }
  }
  self->sampleRate = std::max(8000.0f, static_cast<float>(rate));
  self->strip.prepare(self->sampleRate);
  readParams(self);
  self->strip.setTargets(self->params);
  self->publish();
  return self;
}

extern "C" void lv2_connect_port(LV2_Handle handle, uint32_t port,
                                 void* data) {
  Instance* self = static_cast<Instance*>(handle);
  if (self && port < PORT_COUNT) {
    self->ports[port] = static_cast<float*>(data);
  }
}

extern "C" void lv2_activate(LV2_Handle handle) {
  Instance* self = static_cast<Instance*>(handle);
  if (!self) {
    return;
  }
  readParams(self);
  self->strip.setTargets(self->params);
  self->strip.reset();
  self->publish();
  if (!self->peerRegistered &&
      self->peer.registerSlot(0, "Common Sense EQ", kParamCount,
                              suite::peer::kKindInsert, 0) >= 0) {
    self->peerRegistered = true;
    suite::peer::ParamMeta meta[kParamCount];
    cse::fillParamMeta(meta);
    self->peer.publishMeta(meta, kParamCount);
    self->peer.setShortName("CSEQ");
    self->peer.publishLink(self->linkBus.load(std::memory_order_relaxed),
                           self->linkChannel.load(std::memory_order_relaxed),
                           self->linkSlot.load(std::memory_order_relaxed));
    self->peerRun.store(true, std::memory_order_relaxed);
    self->peerThread = std::thread([self] {
      while (self->peerRun.load(std::memory_order_relaxed)) {
        if (self->peerRegistered) {
          for (int i = 0; i < kParamCount; ++i) {
            const ParamInfo& info = kParams[i];
            const uint32_t port = info.index;
            const float host = self->ports[port] ? self->ports[port][0]
                                                 : info.def;
            double requested = 0.0;
            if (self->peer.takeRemote(i, &requested)) {
              self->remoteValue[port].store(static_cast<float>(requested),
                                            std::memory_order_relaxed);
              self->remoteOn[port].store(1, std::memory_order_release);
              self->hostLast[port] = host;
            } else if (self->remoteOn[port].load(std::memory_order_acquire) &&
                       std::fabs(host - self->hostLast[port]) > 1e-6f) {
              // The host moved this control: the host wins.
              self->remoteOn[port].store(0, std::memory_order_release);
            }
            const float effective =
                self->remoteOn[port].load(std::memory_order_acquire)
                    ? self->remoteValue[port].load(std::memory_order_relaxed)
                    : host;
            self->peer.publish(i, effective);
            char text[24] = {};
            cse::formatValue(info, effective, text, sizeof(text));
            self->peer.publishText(i, text);
          }
          Params curveParams;
          readParams(self, curveParams);
          float points[suite::peer::kMaxCurve];
          for (int k = 0; k < suite::peer::kMaxCurve; ++k) {
            const double f = 20.0 * std::pow(1000.0, k / (suite::peer::kMaxCurve - 1.0));
            points[k] = cse::totalResponseDb(curveParams, static_cast<float>(f),
                                             48000.0f);
          }
          self->peer.publishCurve(points, suite::peer::kMaxCurve);
          suite::peer::LinkInfo link;
          if (self->peer.takeRemoteLink(&link)) {
            self->linkBus.store(link.bus, std::memory_order_relaxed);
            self->linkChannel.store(link.channel, std::memory_order_relaxed);
            self->linkSlot.store(link.slot, std::memory_order_relaxed);
          }
          self->peer.beat();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
      }
    });
  }
}

extern "C" void lv2_run(LV2_Handle handle, uint32_t frames) {
  Instance* self = static_cast<Instance*>(handle);
  if (!self) {
    return;
  }
  float* inL = self->ports[PORT_AUDIO_IN_L];
  float* inR = self->ports[PORT_AUDIO_IN_R];
  float* outL = self->ports[PORT_AUDIO_OUT_L];
  float* outR = self->ports[PORT_AUDIO_OUT_R];
  if (!outL || !outR) {
    return;
  }
  if (!inL) {
    inL = outL;
  }
  if (!inR) {
    inR = outR;
  }
  if (inL != outL) {
    std::memcpy(outL, inL, frames * sizeof(float));
  }
  if (inR != outR) {
    std::memcpy(outR, inR, frames * sizeof(float));
  }

  readParams(self);
  self->strip.setTargets(self->params);
  self->strip.process(outL, outR, frames);
  writeTelemetry(self);
  self->publish();

  if (self->queueDraw && self->queueDraw->queue_draw &&
      ((self->blocks++ & 3u) == 0u)) {
    self->queueDraw->queue_draw(self->queueDraw->handle);
  }
}

extern "C" void lv2_deactivate(LV2_Handle handle) {
  Instance* self = static_cast<Instance*>(handle);
  if (self) {
    self->strip.reset();
    self->publish();
    if (self->peerRun.exchange(false) && self->peerThread.joinable()) {
      self->peerThread.join();
    }
    if (self->peerRegistered) {
      self->peer.unregisterSlot();
      self->peerRegistered = false;
    }
  }
}

extern "C" void lv2_cleanup(LV2_Handle handle) {
  Instance* self = static_cast<Instance*>(handle);
  if (self && self->peerRun.exchange(false) && self->peerThread.joinable()) {
    self->peerThread.join();
  }
  delete self;
}

// --------------------------------------------------------------- LV2 state

static constexpr uint32_t kStateMagic = 0x45515343;  // CSEQ
static constexpr uint32_t kStateVersion = 1;

static LV2_State_Status stateSave(LV2_Handle handle,
                                  LV2_State_Store_Function store,
                                  LV2_State_Handle storeHandle, uint32_t,
                                  const LV2_Feature* const*) {
  Instance* self = static_cast<Instance*>(handle);
  if (!self->chunkType || !self->stateKey) {
    return LV2_STATE_ERR_UNKNOWN;
  }
  std::vector<uint8_t> blob(12 + kParamCount * sizeof(double) +
                            3 * sizeof(uint32_t));
  std::memcpy(blob.data(), &kStateMagic, 4);
  std::memcpy(blob.data() + 4, &kStateVersion, 4);
  const uint32_t count = kParamCount;
  std::memcpy(blob.data() + 8, &count, 4);
  size_t offset = 12;
  for (int i = 0; i < kParamCount; ++i) {
    const uint32_t port = kParams[i].index;
    const float host = self->ports[port] ? self->ports[port][0] : kParams[i].def;
    const float effective =
        self->remoteOn[port].load(std::memory_order_acquire)
            ? self->remoteValue[port].load(std::memory_order_relaxed)
            : host;
    const double v = effective;
    std::memcpy(blob.data() + offset, &v, sizeof(double));
    offset += sizeof(double);
  }
  const uint32_t link[3] = {self->linkBus.load(std::memory_order_relaxed),
                            self->linkChannel.load(std::memory_order_relaxed),
                            self->linkSlot.load(std::memory_order_relaxed)};
  std::memcpy(blob.data() + offset, link, sizeof(link));
  return store(storeHandle, self->stateKey, blob.data(), blob.size(),
               self->chunkType, LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE);
}

static LV2_State_Status stateRestore(LV2_Handle handle,
                                     LV2_State_Retrieve_Function retrieve,
                                     LV2_State_Handle stateHandle, uint32_t,
                                     const LV2_Feature* const*) {
  Instance* self = static_cast<Instance*>(handle);
  size_t size = 0;
  uint32_t type = 0;
  uint32_t flags = 0;
  const void* data = retrieve(stateHandle, self->stateKey, &size, &type, &flags);
  if (!data) return LV2_STATE_ERR_NO_PROPERTY;
  if (!self->chunkType || type != self->chunkType) {
    return LV2_STATE_ERR_BAD_TYPE;
  }
  const size_t expected =
      12 + kParamCount * sizeof(double) + 3 * sizeof(uint32_t);
  if (size != expected) return LV2_STATE_ERR_BAD_TYPE;
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  uint32_t magic = 0, version = 0, stored = 0;
  std::memcpy(&magic, bytes, 4);
  std::memcpy(&version, bytes + 4, 4);
  std::memcpy(&stored, bytes + 8, 4);
  if (magic != kStateMagic || version != kStateVersion ||
      stored != static_cast<uint32_t>(kParamCount)) {
    return LV2_STATE_ERR_UNKNOWN;
  }
  size_t offset = 12;
  for (int i = 0; i < kParamCount; ++i) {
    double v = 0.0;
    std::memcpy(&v, bytes + offset, sizeof(double));
    offset += sizeof(double);
    const uint32_t port = kParams[i].index;
    self->remoteValue[port].store(static_cast<float>(v),
                                  std::memory_order_relaxed);
    self->remoteOn[port].store(1, std::memory_order_release);
    self->hostLast[port] =
        self->ports[port] ? self->ports[port][0] : kParams[i].def;
  }
  uint32_t link[3] = {};
  std::memcpy(link, bytes + offset, sizeof(link));
  self->linkBus.store(link[0], std::memory_order_relaxed);
  self->linkChannel.store(link[1], std::memory_order_relaxed);
  self->linkSlot.store(link[2], std::memory_order_relaxed);
  readParams(self);
  self->strip.setTargets(self->params);
  self->publish();
  return LV2_STATE_SUCCESS;
}

static const LV2_State_Interface kStateInterface = {stateSave, stateRestore};

static const void* extensionData(const char* uri) {
  if (uri && !std::strcmp(uri, LV2_STATE__interface)) {
    return &kStateInterface;
  }
  return nullptr;
}

static InlineDisplaySurface* renderInline(void* instance, uint32_t width,
                                          uint32_t height) {
  Instance* self = static_cast<Instance*>(instance);
  if (!self) {
    return nullptr;
  }
  InlineSnapshot snap;
  if (!self->copySnapshot(snap)) {
    return nullptr;
  }
  InlineDisplay::Surface* surface = self->display.render(snap, width, height);
  if (!surface) {
    return nullptr;
  }
  self->surface.data = surface->data;
  self->surface.width = surface->width;
  self->surface.height = surface->height;
  self->surface.stride = surface->stride;
  return &self->surface;
}

static const InlineDisplayInterface kDisplayInterface = {&renderInline};

extern "C" const void* lv2_extension_data(const char* uri) {
  if (!std::strcmp(uri, kInlineInterfaceURI)) {
    return &kDisplayInterface;
  }
  if (!std::strcmp(uri, LV2_STATE__interface)) {
    return &kStateInterface;
  }
  return nullptr;
}

static const LV2_Descriptor kDescriptor = {
    "https://github.com/tylorismusic-commits/common-sense-eq",
    &lv2_instantiate,
    &lv2_connect_port,
    &lv2_activate,
    &lv2_run,
    &lv2_deactivate,
    &lv2_cleanup,
    &lv2_extension_data,
};

extern "C" LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(
    uint32_t index) {
  return index == 0 ? &kDescriptor : nullptr;
}
