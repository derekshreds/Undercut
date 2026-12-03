#include "../Model/AutomationCurve.h"
#include "../Model/AutomationText.h"
#include "Engine.h"
#include "AudioInputBlock.h"
#include "SectionPrint.h"
#include "../Model/MidiExpression.h"
#include "../Model/MidiBindings.h"
#include "PresetInterchange.h"
#include "ProjectDevices.h"
#include "../Model/DeviceSlots.h"
#include "../Model/Freeze.h"
#include "TruePeak8x.h"
#include "../Model/AppPaths.h"
#include "../Model/PublishFile.h"
#include "../Model/Timeline.h"
#include "../Model/Conductor.h"
#include "Processor.h"
#include "Render.h"
#include "ElasticAudio.h"
#include "FreezeRender.h"
#include "MasterDelivery.h"
#include "MasterFeedWriters.h"
#include "RenderIntegrity.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <optional>
#include <set>
#include <tuple>

namespace studio {
namespace {
// A completion may be the last owner of its offline Engine. Keep it on the
// message thread so dropping it cannot destroy the pool from one of its jobs.
template <typename Callback>
struct PendingEngineCompletion final : juce::DeletedAtShutdown
{
    explicit PendingEngineCompletion(Callback fn) : callback(std::move(fn)) {}
    Callback callback;
    JUCE_DECLARE_WEAK_REFERENCEABLE(PendingEngineCompletion)
};

template <typename Callback>
auto engineCompletion(Callback callback)
{
    using Pending = PendingEngineCompletion<Callback>;
    struct Delivery
    {
        juce::WeakReference<Pending> pending;
        bool posted = false;
        ~Delivery()
        {
            if (posted) return;
            if (juce::MessageManager::existsAndIsCurrentThread())
                delete pending.get();
            else
                juce::MessageManager::callAsync([target = pending] { delete target.get(); });
        }
    };
    auto delivery = std::make_shared<Delivery>();
    delivery->pending = new Pending(std::move(callback));
    return [delivery](auto... result) {
        delivery->posted = juce::MessageManager::callAsync(
            [target = delivery->pending, result = std::make_tuple(std::move(result)...)]() mutable {
                if (auto pending = std::unique_ptr<Pending>(target.get()))
                    std::apply(pending->callback, std::move(result));
            });
        // If shutdown has stopped dispatch, JUCE deletes Pending on the message thread.
    };
}

// The audio thread owns one slot, the UI owns another, and the atomic index
// holds the third. Publishing again replaces an unread frame without waiting.
class MasterSpectrumTap {
public:
    void resetPartial() noexcept { filled = 0; }

    void push(const juce::AudioBuffer<float>& audio, int count, double sampleRate) noexcept {
        const auto* left = audio.getReadPointer(0);
        const auto* right = audio.getReadPointer(1);
        for (int offset = 0; offset < count;) {
            const int n = std::min(count - offset, Engine::MasterSamples::size - filled);
            auto& slot = frames[writer];
            for (int i = 0; i < n; ++i) slot.mono[size_t(filled + i)] = .5f * (left[offset + i] + right[offset + i]);
            filled += n;
            offset += n;
            if (filled == Engine::MasterSamples::size) {
                slot.sampleRate = sampleRate;
                writer = middle.exchange(writer | ready, std::memory_order_acq_rel) & mask;
                // Half-overlap preserves bass resolution while refreshing the display smoothly.
                filled = Engine::MasterSamples::size / 2;
                std::copy_n(slot.mono.data() + filled, filled, frames[writer].mono.data());
            }
        }
    }

    bool read(Engine::MasterSamples& destination) noexcept {
        if ((middle.load(std::memory_order_acquire) & ready) == 0) return false;
        reader = middle.exchange(reader, std::memory_order_acq_rel) & mask;
        destination = frames[reader];
        return true;
    }

private:
    static constexpr unsigned ready = 4, mask = 3;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::array<Engine::MasterSamples, 3> frames {};
    std::atomic<unsigned> middle {1};
    unsigned writer = 0, reader = 2;
    int filled = 0;
};

thread_local bool applyingHardware = false;

struct ControllerTargets
{
    struct Target
    {
        juce::AudioProcessorParameter *parameter = nullptr;
        int track = -1, slot = -1, index = -1, ch = 1, cc = 0, previous = -1;
        float last = -1;
        bool caught = false;
        std::int64_t release = -1;
    };
    std::array<int, 16 * 128> lookup;
    std::vector<Target> targets;
    std::vector<int> held;
    std::int64_t expiry = INT64_MAX;
    bool reserved = false;

    ControllerTargets()
    {
        lookup.fill(-1);
    }
    ControllerTargets(const Session &s, RenderGraph &graph) : ControllerTargets()
    {
        midiMap::devices(
            s,
            [&](int track, int slot, const PluginSlot &device)
            {
                if ((track>=0 && freeze::ownsSlot(s.tracks[size_t(track)],slot)) || device.midiBindings.empty())
                    return;
                auto *plugin = graph.ownsInstance(track,slot,device.instanceId)?graph.processor(track,slot):nullptr;
                for (const auto &b : device.midiBindings)
                {
                    if (!juce::isPositiveAndBelow(b.channel - 1, 16) || !juce::isPositiveAndBelow(b.cc, 120))
                        continue;
                    auto &item = lookup[(size_t)((b.channel - 1) * 128 + b.cc)];
                    if (item != -1)
                        continue;
                    reserved = true;
                    item = -2; // A missing device keeps its learned input reserved until reassigned.
                    auto *p = plugin
                                  ? findParameter(*plugin, b.parameterId, b.parameterIndex, b.parameterName)
                                  : nullptr;
                    if (!p)
                        continue;
                    item = (int)targets.size();
                    targets.push_back({p, track, slot, p->getParameterIndex(), b.channel, b.cc});
                }
            });
        held.reserve(targets.size());
    }
};

// Plug-in callbacks may come from the editor, an automation thread, or a realtime worker. Each queue
// cell has a publish sequence so the message thread never reads a partially written event.
class ParameterWatch final : private juce::AudioProcessorParameter::Listener
{
    enum Kind
    {
        value,
        begin,
        end,
        boundary
    };
    struct Raw
    {
        int index = -1;
        float normalized = 0;
        double beat = 0;
        Kind kind = value;
        bool rolling = false, hardware=false;
    };
    struct Cell
    {
        std::atomic<std::uint64_t> sequence{0};
        Raw event;
    };
    static constexpr unsigned capacity = 4096;
    static constexpr std::uint64_t empty = std::numeric_limits<std::uint64_t>::max();
    struct Entry
    {
        ParameterInfo info;
        std::atomic<bool> down{false}, latched{false};
        juce::AudioProcessorParameter *parameter = nullptr;
        std::atomic<std::uint64_t> overflow[3]{{empty}, {empty}, {empty}};
    };

  public:
    ParameterWatch(juce::AudioProcessor &processor, int track, int slot, const std::atomic<double> &beat,
                   const std::atomic<bool> &playing)
        : trackIndex(track), slotIndex(slot), count(processor.getParameters().size()),
          gesture(std::make_unique<std::atomic<bool>[]>((size_t)count)),
          entries(std::make_unique<Entry[]>((size_t)count)), clock(beat), running(playing),
          ownerThread(juce::Thread::getCurrentThreadId())
    {
        for (unsigned i = 0; i < capacity; ++i)
            queue[i].sequence.store(i, std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
            gesture[i].store(false, std::memory_order_relaxed);
        for (auto &descriptor : describeParameters(processor))
        {
            const int index = descriptor.index;
            if (!juce::isPositiveAndBelow(index, count))
                continue;
            auto &item = entries[index];
            item.info = std::move(descriptor);
            item.parameter = processor.getParameters()[index];
            item.parameter->addListener(this);
        }
    }
    ~ParameterWatch() override
    {
        for (int i = 0; i < count; ++i)
            if (entries[i].parameter)
                entries[i].parameter->removeListener(this);
    }
    std::vector<TouchedParameter> drain()
    {
        std::vector<TouchedParameter> result;
        auto append = [&](const Raw &event)
        {
            if (event.kind == boundary)
            {
                TouchedParameter marker;
                marker.track = trackIndex;
                marker.slot = slotIndex;
                marker.beat = event.beat;
                marker.passEnd = true;
                result.push_back(std::move(marker));
                return;
            }
            auto info = entries[event.index].info;
            info.value = event.normalized;
            result.push_back({trackIndex, slotIndex, std::move(info), event.beat, event.kind == begin,
                              event.kind == end, event.rolling, false, event.hardware});
        };
        for (;;)
        {
            auto &cell = queue[reader % capacity];
            if (cell.sequence.load(std::memory_order_acquire) != reader + 1)
                break;
            append(cell.event);
            cell.sequence.store(reader + capacity, std::memory_order_release);
            ++reader;
        }
        if (overflowed.exchange(false, std::memory_order_acq_rel))
        {
            std::vector<Raw> tail;
            for (int i = 0; i < count; ++i)
                if (entries[i].parameter)
                {
                    for (auto kind : {begin, value, end})
                    {
                        const auto packed =
                            entries[i].overflow[kind].exchange(empty, std::memory_order_acq_rel);
                        if (packed != empty)
                            tail.push_back({i, float(packed & 0x3fffffu) / float(0x3fffffu),
                                            double(packed >> 24) / 1048576., kind,
                                            (packed & 0x800000u) != 0,(packed & 0x400000u)!=0});
                    }
                }
            std::stable_sort(tail.begin(), tail.end(),
                             [](const Raw &a, const Raw &b) { return a.beat < b.beat; });
            for (auto event : tail)
                append(event);
        }
        const double lost = overflowBoundary.exchange(-1., std::memory_order_acq_rel);
        if (lost >= 0)
            append({-1, 0, lost, boundary, false});
        return result;
    }
    void finish(double beat)
    {
        if (mode.load(std::memory_order_acquire) == AutomationWriteMode::read)
            return;
        if (active.exchange(false, std::memory_order_acq_rel))
        {
            for (int i = 0; i < count; ++i)
            {
                entries[i].latched.store(false, std::memory_order_release);
                entries[i].down.store(false, std::memory_order_release);
                gesture[i].store(false, std::memory_order_release);
            }
            publish({-1, 0, beat, boundary, false});
        }
    }
    void setMode(AutomationWriteMode next)
    {
        finish(clock.load(std::memory_order_acquire));
        mode.store(next, std::memory_order_release);
    }
    void controller(int index, float position, bool start, bool stop, double beat, bool rolling,
                    float prior = 0)
    {
        if (!juce::isPositiveAndBelow(index, count) || !entries[index].parameter)
            return;
        auto &e = entries[index];
        if (start)
        {
            if (mode.load() != AutomationWriteMode::read)
                active.store(true);
            publish({index, prior, beat, begin, rolling, true});
        }
        if (stop)
        {
            publish({index, position, beat, end, rolling, true});
            return;
        }
        if (rolling && mode.load() == AutomationWriteMode::latch)
        {
            e.latched.store(true);
            gesture[index].store(true);
        }
        publish({index, position, beat, value, rolling, true});
    }
    std::atomic<bool> ignore{false};
    const int trackIndex, slotIndex, count;
    std::unique_ptr<std::atomic<bool>[]> gesture;

  private:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
                  std::atomic<double>::is_always_lock_free);
    std::unique_ptr<Entry[]> entries;
    const std::atomic<double> &clock;
    const std::atomic<bool> &running;
    std::atomic<AutomationWriteMode> mode{AutomationWriteMode::read};
    std::atomic<bool> active{false};
    std::atomic<double> overflowBoundary{-1.};
    const juce::Thread::ThreadID ownerThread;
    std::array<Cell, capacity> queue{};
    std::atomic<std::uint64_t> writer{0};
    std::uint64_t reader = 0;
    std::atomic<bool> overflowed{false};

    void push(int index, float normalized, Kind kind) noexcept
    {
        publish({index, juce::jlimit(0.f, 1.f, normalized), clock.load(std::memory_order_acquire), kind,
                 running.load(std::memory_order_acquire)});
    }
    void publish(const Raw &event) noexcept
    {
        auto pos = writer.load(std::memory_order_relaxed);
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            auto &cell = queue[pos % capacity];
            const auto turn = cell.sequence.load(std::memory_order_acquire);
            if (turn < pos)
                break;
            if (turn == pos && writer.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
            {
                cell.event = event;
                cell.sequence.store(pos + 1, std::memory_order_release);
                return;
            }
            pos = writer.load(std::memory_order_relaxed);
        }
        // On a stalled UI retain the latest value and gesture boundaries per parameter. No producer waits.
        if (event.kind == boundary)
        {
            overflowBoundary.store(event.beat, std::memory_order_release);
            return;
        }
        const auto time = (std::uint64_t)std::llround(juce::jlimit(0., 1048575., event.beat) * 1048576.);
        const auto v = (std::uint64_t)std::llround(event.normalized * double(0x3fffffu));
        entries[event.index].overflow[event.kind].store((time << 24) | (event.rolling ? 0x800000u : 0u) | (event.hardware?0x400000u:0u) | v,
                                                        std::memory_order_release);
        overflowed.store(true, std::memory_order_release);
    }
    void parameterValueChanged(int index, float newValue) override
    {
        if (applyingHardware || ignore.load(std::memory_order_acquire) || RenderGraph::applyingAutomation() ||
            !juce::isPositiveAndBelow(index, count) || !std::isfinite(newValue))
            return;
        auto &entry = entries[index];
        const bool down = entry.down.load(std::memory_order_acquire);
        if (!down && juce::Thread::getCurrentThreadId() != ownerThread)
            return;
        if (down && running.load(std::memory_order_acquire) &&
            mode.load(std::memory_order_acquire) == AutomationWriteMode::latch)
        {
            entry.latched.store(true, std::memory_order_release);
            gesture[index].store(true, std::memory_order_release);
            active.store(true, std::memory_order_release);
        }
        push(index, newValue, value);
    }
    void parameterGestureChanged(int index, bool starting) override
    {
        if (applyingHardware || ignore.load(std::memory_order_acquire) || RenderGraph::applyingAutomation() ||
            !juce::isPositiveAndBelow(index, count))
            return;
        auto &entry = entries[index];
        entry.down.store(starting, std::memory_order_release);
        if (starting)
        {
            gesture[index].store(true, std::memory_order_release);
            if (mode.load(std::memory_order_acquire) != AutomationWriteMode::read)
                active.store(true, std::memory_order_release);
        }
        push(index, entry.parameter->getValue(), starting ? begin : end);
        if (!starting && !entry.latched.load(std::memory_order_acquire))
            gesture[index].store(false, std::memory_order_release);
    }
};

// Reference and take players supply stereo to the same final hardware matrix.
// Their storage, registration and device lifecycle stay on control paths.
class MonitorDeviceManager final : public juce::AudioDeviceManager
{
  public:
    void attach(juce::AudioIODeviceCallback* cb)
    {
        if (!cb) return;
        const juce::ScopedLock lifecycle(lifecycleLock);
        {
            const juce::ScopedLock lock(sourceLock);
            if(std::find(sources.begin(),sources.end(),cb)!=sources.end()) return;
        }
        // Let currently audible players continue while a new reader prepares.
        if (device) cb->audioDeviceAboutToStart(device);
        const juce::ScopedLock lock(sourceLock);
        sources.push_back(cb);
        haveSources.store(true,std::memory_order_release);
    }
    void detach(juce::AudioIODeviceCallback* cb)
    {
        const juce::ScopedLock lifecycle(lifecycleLock);
        {
            const juce::ScopedLock lock(sourceLock);
            const auto it=std::find(sources.begin(),sources.end(),cb);
            if (it==sources.end()) return;
            sources.erase(it);
            haveSources.store(!sources.empty(),std::memory_order_release);
        }
        if (device) cb->audioDeviceStopped();
    }
    void startSources(juce::AudioIODevice* next,int maximum)
    {
        const juce::ScopedLock lifecycle(lifecycleLock);
        device=next;
        scratch.setSize(2,maximum);
        for (auto* source:sources) source->audioDeviceAboutToStart(next);
    }
    void stopSources()
    {
        const juce::ScopedLock lifecycle(lifecycleLock);
        if (!device) return;
        device=nullptr;
        for (auto* source:sources) source->audioDeviceStopped();
    }
    void mixSources(juce::AudioBuffer<float>& audio,const juce::AudioIODeviceCallbackContext& context)
    {
        if (!haveSources.load(std::memory_order_acquire)) return;
        const juce::ScopedLock lock(sourceLock);
        const int frames=audio.getNumSamples();
        for(auto* source:sources)
        {
            scratch.clear(0,frames);
            source->audioDeviceIOCallbackWithContext(nullptr,0,scratch.getArrayOfWritePointers(),2,frames,context);
            for (int ch=0;ch<2;++ch) audio.addFrom(ch,0,scratch,ch,0,frames);
        }
    }
  private:
    juce::CriticalSection lifecycleLock,sourceLock;
    std::vector<juce::AudioIODeviceCallback*> sources;
    std::atomic<bool> haveSources{false};
    juce::AudioIODevice* device=nullptr;
    juce::AudioBuffer<float> scratch;
};

juce::File settingsDirectory() {
    return appPaths::settingsFile("Audio");
}

struct LiveMidiKeyboard
{
    struct Key
    {
        unsigned short held = 0;
        double lightUntil = 0.;
    };
    std::array<std::array<Key, 128>, 16> channels{};

    void clear()
    {
        for (auto& channel : channels) channel.fill({});
    }

    void update(const juce::MidiBuffer& input)
    {
        if (input.isEmpty()) return;
        // Keep taps visible through the next piano-roll refresh, even when both events share a block.
        const double lightUntil = juce::Time::getMillisecondCounterHiRes() + 75.;
        for (const auto event : input)
        {
            if (event.numBytes != 3 || event.data[0] >= 0xf0 || event.data[1] >= 128) continue;
            auto& channel = channels[event.data[0] & 15];
            const int status = event.data[0] & 0xf0, number = event.data[1];
            if (status == 0xb0 && (number == 120 || number == 123))
                channel.fill({});
            else if (status == 0x80 || status == 0x90)
            {
                auto& key = channel[size_t(number)];
                if (status == 0x90 && event.data[2] != 0)
                {
                    if (key.held < USHRT_MAX) ++key.held;
                    key.lightUntil = lightUntil;
                }
                else if (key.held != 0)
                    --key.held;
            }
        }
    }

    std::bitset<128> litKeys(int channel) const
    {
        std::bitset<128> result;
        if (channel < 0 || channel > int(channels.size())) return result;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        const int first = channel == 0 ? 0 : channel - 1;
        const int end = channel == 0 ? int(channels.size()) : channel;
        for (int ch = first; ch < end; ++ch)
            for (size_t pitch = 0; pitch < channels[size_t(ch)].size(); ++pitch)
            {
                const auto& key = channels[size_t(ch)][pitch];
                if (key.held != 0 || key.lightUntil > now) result.set(pitch);
            }
        return result;
    }
};
}

void attachMonitorSource(juce::AudioDeviceManager& manager,juce::AudioIODeviceCallback* source)
{
    if(auto* studio=dynamic_cast<MonitorDeviceManager*>(&manager))studio->attach(source);
    else manager.addAudioCallback(source);
}
void detachMonitorSource(juce::AudioDeviceManager& manager,juce::AudioIODeviceCallback* source)
{
    if(auto* studio=dynamic_cast<MonitorDeviceManager*>(&manager))studio->detach(source);
    else manager.removeAudioCallback(source);
}

struct Engine::Impl final : juce::AudioIODeviceCallback, juce::ChangeListener {
    explicit Impl(bool readCatalog) {
        files.registerBasicFormats();
        juce::addDefaultFormatsToManager(plugins);
        if (readCatalog)if(auto xml=juce::XmlDocument::parse(appPaths::settingsFile("Audio/plugins.xml")))known.recreateFromXml(*xml);
        live.ensureSize(16384);incoming.ensureSize(16384);mapped.ensureSize(16384);
        collector.ensureStorageAllocated(16384);
    }

    ~Impl() override {
        exportAlive->store(false);
        bool discardEmptyCycle = false;
        auto activeCycle=detachCycle(discardEmptyCycle);
        ++*elasticRevision;
        if(elasticWorker)elasticWorker->removeAllJobs(true,-1);
        ++*freezeRevision;
        if(freezeWorker)freezeWorker->removeAllJobs(true,-1);
        if (exporter) exporter->removeAllJobs(true, -1);
        exportingGraph.reset();
        if (attached) {
            manager.removeChangeListener(this);
            if (auto xml = rememberDeviceSetup ? manager.createStateXml() : nullptr) {
                const auto dir = settingsDirectory();
                if (dir.createDirectory().wasOk()) xml->writeTo(dir.getChildFile("devices.xml"));
            }
            manager.removeMidiInputDeviceCallback({}, &collector);
            manager.removeAudioCallback(this);
        }
        manager.closeAudioDevice();
        if(activeCycle){MidiCycleCapture archived;activeCycle->finish(archived, discardEmptyCycle);}
        // Workers publish their durable MIDI and receipt before decrementing
        // this count; no message-thread dispatch is needed to drain on quit.
        while(cyclesFinishing.load()>0)cycleDrained.wait(100);
        if(cycleFinalizers)cycleFinalizers->removeAllJobs(false,-1);
        clearWatch();
        audioWriters.clear();
        disk.stopThread(5000);
    }

    ControllerTargets controllers;
    juce::MidiBuffer incoming, mapped;
    LiveMidiKeyboard liveKeyboard;
    juce::StringArray enabledMidiInputs;
    bool learnInput = false;
    std::optional<ControllerInput> learned;
    std::int64_t inputClock = 0;
    std::atomic<std::uint64_t> controllerEdits{0};

    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        juce::StringArray current;
        for (const auto& device : juce::MidiInput::getAvailableDevices())
            if (manager.isMidiInputDeviceEnabled(device.identifier)) current.add(device.identifier);
        const bool removed = std::any_of(enabledMidiInputs.begin(), enabledMidiInputs.end(),
                                         [&](const auto& id) { return !current.contains(id); });
        enabledMidiInputs = std::move(current);
        if (removed)
        {
            const juce::ScopedLock lock(gate);
            liveKeyboard.clear();
        }
    }

    double watchBeat() const
    {
        if (!graph)
            return 0.;
        return watch ? graph->parameterBeat(watch->trackIndex, watch->slotIndex, frame, running, looping)
                     : graph->frameToBeat(frame);
    }
    void releaseController(ControllerTargets::Target &t)
    {
        if (t.release < 0)
            return;
        graph->holdController(t.track, t.slot, t.index, false);
        if (watch && watch->trackIndex == t.track && watch->slotIndex == t.slot)
            watch->controller(t.index, t.parameter->getValue(), false, true, watchBeat(), running);
        t.release = -1;
    }
    void finishControllers(bool watchOnly = false)
    {
        auto &held = controllers.held;
        held.erase(std::remove_if(held.begin(), held.end(),
                                  [&](int i)
                                  {
                                      auto &t = controllers.targets[(size_t)i];
                                      if (watchOnly && (!watch || t.track != watch->trackIndex ||
                                                        t.slot != watch->slotIndex))
                                          return false;
                                      releaseController(t);
                                      t.caught = false;
                                      t.previous = -1;
                                      return true;
                                  }),
                   held.end());
        controllers.expiry = INT64_MAX;
        for (int i : held)
            controllers.expiry = std::min(controllers.expiry, controllers.targets[(size_t)i].release);
    }
    void installControllers(ControllerTargets &next)
    {
        for (auto &old : controllers.targets)
        {
            const int i = next.lookup[(size_t)((old.ch - 1) * 128 + old.cc)];
            if (i >= 0 && next.targets[(size_t)i].parameter == old.parameter)
            {
                next.targets[(size_t)i] = old;
                if (old.release >= 0)
                {
                    next.held.push_back(i);
                    next.expiry = std::min(next.expiry, old.release);
                }
            }
            else
                releaseController(old);
        }
        std::swap(controllers, next);
    }
    void expireControllers()
    {
        if (inputClock < controllers.expiry)
            return;
        auto &held = controllers.held;
        controllers.expiry = INT64_MAX;
        held.erase(std::remove_if(held.begin(), held.end(),
                                  [&](int i)
                                  {
                                      auto &t = controllers.targets[(size_t)i];
                                      if (t.release > inputClock)
                                      {
                                          controllers.expiry = std::min(controllers.expiry, t.release);
                                          return false;
                                      }
                                      releaseController(t);
                                      return true;
                                  }),
                   held.end());
    }
    void liveInput(int frames)
    {
        incoming.clear();
        live.clear();
        mapped.clear();
        collector.removeNextBlockOfMessages(incoming, frames);
        liveKeyboard.update(incoming);
        if (!learnInput && !controllers.reserved)
        {
            live.swapWith(incoming);
            return;
        }
        for (const auto meta : incoming)
        {
            if (meta.numBytes == 3 && (meta.data[0] & 0xf0) == 0xb0 && meta.data[1] < 120)
            {
                const int ch = (meta.data[0] & 15) + 1, cc = meta.data[1];
                if (learnInput && (!learned || (learned->channel == ch && learned->cc == cc)))
                {
                    if (!learned)
                        learned = ControllerInput{ch, cc, meta.data[2]};
                    continue;
                }
                if (const int binding = controllers.lookup[(size_t)((ch - 1) * 128 + cc)]; binding != -1)
                {
                    if (binding >= 0)
                        mapped.addEvent(meta.data, 3, meta.samplePosition);
                    continue;
                }
            }
            live.addEvent(meta.data, meta.numBytes, meta.samplePosition);
        }
    }
    void useController(const juce::MidiMessageMetadata &meta)
    {
        const int i = controllers.lookup[(size_t)((meta.data[0] & 15) * 128 + meta.data[1])];
        auto &t = controllers.targets[(size_t)i];
        const int raw = meta.data[2], previous = t.previous;
        t.previous = raw;
        const float current = t.parameter->getValue(), position = raw / 127.f;
        const int target = juce::roundToInt(current * 127.f);
        if (t.release < 0 && t.last >= 0 && std::abs(current - t.last) > .012f)
            t.caught = false;
        if (!t.caught)
        {
            const bool crosses =
                previous >= 0 && std::min(raw, previous) <= target && target <= std::max(raw, previous);
            if (!crosses && std::abs(raw - target) > 1)
                return;
            t.caught = true;
        }
        float value = position;
        const int steps = t.parameter->getNumSteps();
        if (t.parameter->isDiscrete() && steps > 1 &&
            steps < juce::AudioProcessor::getDefaultNumParameterSteps())
            value = std::round(value * (steps - 1)) / (steps - 1);
        const bool start = t.release < 0;
        if (start && std::abs(value - current) < 1.e-7f)
        {
            t.last = current;
            return;
        }
        if (start)
        {
            controllers.held.push_back(i);
            graph->holdController(t.track, t.slot, t.index, true);
        }
        t.release = inputClock + std::max<std::int64_t>(1, std::llround(rate * .25));
        controllers.expiry = std::min(controllers.expiry, t.release);
        const bool watched = watch && watch->trackIndex == t.track && watch->slotIndex == t.slot;
        // The explicit performance event carries the musical sample timestamp. Suppress the
        // synchronous processor echo, including when a test host drives callbacks on the UI thread.
        {
            juce::ScopedValueSetter<bool> guard(applyingHardware, true);
            t.parameter->setValueNotifyingHost(value);
        }
        t.last = t.parameter->getValue();
        if (watched)
            watch->controller(t.index, t.last, start, false, watchBeat(), running, current);
        controllerEdits.fetch_add(1, std::memory_order_relaxed);
    }
    void updateTouchClock() noexcept
    {
        touchRolling.store(running, std::memory_order_release);
        touchBeat.store(watchBeat(), std::memory_order_release);
    }
    std::uint64_t nextAudition=0,auditionToken=0;
    void endAudition()
    {
        auditionToken=0;
        if(graph)graph->endNoteAudition();
    }
    void endWritePass()
    {
        if (graph)
            finishControllers();
        if (watch && graph)
            watch->finish(watchBeat());
    }
    void followLoopRange() {
        if (!graph || !running || !looping || capturingAudio() || midiRecording) return;
        const auto range = graph->sampleRange(true);
        if (range.contains(frame)) return;
        endWritePass();
        frame = range.getStart();
        ++playheadRelocation;
        graph->reset(); chase = true; updateTouchClock();
    }
    void clearWatch() {
        std::unique_ptr<ParameterWatch> old;
        {
            const juce::ScopedLock lock(gate);
            learnInput=false;learned.reset();
            if(!watch)return;
            if(graph)finishControllers(true);
            if (graph) graph->setGestureFlags(watch->trackIndex, watch->slotIndex, nullptr, 0);
            old=std::move(watch);
        }
    }

    MonitorDeviceManager manager;
    StereoMonitor controlRoom;
    juce::AudioFormatManager files;
    juce::AudioPluginFormatManager plugins;
    juce::KnownPluginList known;
    std::shared_ptr<std::atomic<bool>> exportAlive = std::make_shared<std::atomic<bool>>(true);
    std::unique_ptr<juce::ThreadPool> exporter,elasticWorker,freezeWorker;
    std::atomic<float> freezeFraction{-1};
    std::shared_ptr<const freezeRender::Playback> lastFreeze;
    std::shared_ptr<std::atomic<std::uint64_t>> freezeRevision=std::make_shared<std::atomic<std::uint64_t>>(0);
    std::shared_ptr<const elasticAudio::Snapshot> stagedElastic;
    std::shared_ptr<std::atomic<std::uint64_t>> elasticRevision=std::make_shared<std::atomic<std::uint64_t>>(0);
    std::unique_ptr<RenderGraph> exportingGraph;
    juce::MidiMessageCollector collector;
    juce::MidiBuffer live, sliceMidi;
    juce::TimeSliceThread disk { "Undercut recording writer" };
    juce::CriticalSection gate;
    // Serialize control-thread tail queries with device callbacks that prepare or reset processors.
    juce::CriticalSection deviceSetup;
    std::unique_ptr<RenderGraph> graph;
    std::vector<int> auditionRoutes;
    std::atomic<double> touchBeat{0};
    std::atomic<bool> touchRolling{false};
    std::unique_ptr<ParameterWatch> watch;
    juce::AudioBuffer<float> output, clicks;
    audioPerformance::Capture audioTimings;
    MasterSpectrumTap spectrum;
    LoudnessMeter loudness;
    metering::TruePeak8x truePeak;
    std::atomic<float> heldTruePeak{0};
    void publishTruePeak() {
        const auto peak=truePeak.maximum();
        heldTruePeak.store(std::max(peak[0],peak[1]),std::memory_order_relaxed);
    }
    void resetProgramme() {
        loudness.requestReset();
        truePeak.reset();heldTruePeak.store(0,std::memory_order_relaxed);
    }
    double rate = 48000.;
    int block = 512;
    std::uint64_t deviceGeneration = 0;
    AudioInputDeviceMap deviceInputChannels;
    std::atomic<AudioInputMonitorMode> audioInputMonitor{AudioInputMonitorMode::off};
    AudioCapture capture;
    juce::String receiptProblem;
    std::int64_t frame = 0, recorded = 0;
    std::uint64_t playheadRelocation = 0;
    bool running = false, looping = false, metronome = false, chase = true, attached = false, rememberDeviceSetup = true;
    bool midiRecording = false;
    struct CountIn
    {
        std::int64_t length = 0, elapsed = 0;
        double samplesPerPulse = 0.;
        int pulses = 0;
        bool waiting() const noexcept { return elapsed < length; }
    } countIn;
    void startCapture(bool withCountIn, double startBeat)
    {
        countIn = {};
        if (withCountIn && !running && graph)
        {
            const auto& map = graph->conductor();
            const auto followingBar = map.barStart(map.barAt(startBeat) + 1);
            if (graph->beatToFrame(followingBar) == frame) startBeat = followingBar;
            const auto meter = map.meterAt(startBeat);
            const auto bpm = map.tempoAt(startBeat);
            countIn.samplesPerPulse = rate * (60. / bpm) * (4. / meter.denominator);
            countIn.pulses = meter.numerator;
            countIn.length = std::max<std::int64_t>(1, std::llround(countIn.samplesPerPulse * countIn.pulses));
        }
        running = !countIn.waiting();
    }
    double midiStartBeat = 0.;
    MidiPerformance take;
    std::shared_ptr<MidiCycleRecorder> cycleMidi;
    std::unique_ptr<juce::ThreadPool> cycleFinalizers;
    std::atomic<int> cyclesFinishing{0};
    juce::WaitableEvent cycleDrained;
    std::shared_ptr<MidiCycleRecorder> detachCycle(bool& withCountIn)
    {
        const juce::ScopedLock lock(gate);
        if(!cycleMidi)return {};
        auto owned=std::move(cycleMidi);
        withCountIn = countIn.length > 0;
        countIn = {};
        endWritePass();midiRecording=running=false;chase=true;
        if(graph){graph->setMidiCycleMonitor({});graph->reset();graph->chaseParameters(frame);}
        updateTouchClock();
        return owned;
    }
    struct ActiveKey
    {
        int first = -1, last = -1;
    };
    std::array<std::array<ActiveKey, 128>, 16> activeNotes{};
    std::vector<int> nextHeld;
    enum class RecordingProblem
    {
        none,
        overflow,
        disconnected,
        tooManyNotes,
        tooManyControls,
        diskError
    };

    void finishNote(ActiveKey &key, double beat, float release)
    {
        if (key.first < 0)
            return;
        auto &n = take.notes[(size_t)key.first];
        const auto start=graph->beatToFrame(midiStartBeat+n.beat);
        n.length=std::max(graph->frameToBeat(start+1)-graph->frameToBeat(start),beat-n.beat);
        n.releaseVelocity = release;
        key.first = nextHeld[(size_t)key.first];
        if (key.first < 0)
            key.last = -1;
    }
    void captureMidi(int frames, int skip = 0)
    {
        if (!midiRecording || !graph || skip >= frames) return;
        if (cycleMidi)
        {
            if (skip == 0) cycleMidi->push(live, frames);
            else
            {
                sliceMidi.clear();
                sliceMidi.addEvents(live, skip, frames - skip, -skip);
                cycleMidi->push(sliceMidi, frames - skip);
            }
            return;
        }
        for (const auto &meta : live)
        {
            if (meta.numBytes < 2 || meta.numBytes > 3 || meta.samplePosition < skip)
                continue;
            auto m = meta.getMessage();
            const int ch = m.getChannel();
            if (ch < 1 || ch > 16)
                continue;
            const double beat = std::max(0., graph->frameToBeat(frame + juce::jlimit(0, frames - 1, meta.samplePosition) - skip) -
                                                 midiStartBeat);
            if (m.isNoteOnOrOff())
            {
                auto &key = activeNotes[(size_t)ch - 1][(size_t)m.getNoteNumber()];
                if (m.isNoteOff())
                {
                    finishNote(key, beat, m.getFloatVelocity());
                    continue;
                }
                if (take.notes.size() == take.notes.capacity())
                {
                    recordingProblem = RecordingProblem::tooManyNotes;
                    continue;
                }
                const int index = (int)take.notes.size();
                if (key.last >= 0)
                    nextHeld[(size_t)key.last] = index;
                else
                    key.first = index;
                key.last = index;
                nextHeld.push_back(-1);
                take.notes.push_back({m.getNoteNumber(), beat, 0., m.getFloatVelocity(), ch});
            }
            else if (auto c = readMidiControl(m, beat))
            {
                if (take.controls.size() == take.controls.capacity())
                {
                    recordingProblem = RecordingProblem::tooManyControls;
                    continue;
                }
                take.controls.push_back(*c);
                if (m.isAllSoundOff() || m.isAllNotesOff())
                    for (auto &k : activeNotes[(size_t)ch - 1])
                        while (k.first >= 0)
                            finishNote(k, beat, 0);
            }
        }
    }
    RecordingProblem recordingProblem = RecordingProblem::none;
    struct CaptureWriter
    {
        AudioCaptureTarget target;
        int channels = 0;
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    };
    std::vector<CaptureWriter> audioWriters;
    bool capturingAudio() const noexcept { return !audioWriters.empty(); }

    void writeInputs(const AudioInputBlock& inputs, int frames, int offset = 0)
    {
        if (!capturingAudio() || recordingProblem != RecordingProblem::none) return;
        for (const auto& entry : audioWriters)
            if (inputs.select(entry.target.audioInput).count() < entry.channels)
            {
                recordingProblem = RecordingProblem::disconnected;
                return;
            }
        for (auto& entry : audioWriters)
        {
            const auto selected = inputs.select(entry.target.audioInput);
            const float* planes[]{selected.left + offset, selected.right ? selected.right + offset : nullptr};
            if (!entry.writer->write(planes, frames))
            {
                recordingProblem = RecordingProblem::overflow;
                return;
            }
        }
        recorded += frames;
    }

    void addClickPulse(juce::AudioBuffer<float>& out, std::int64_t first, int count,
                       std::int64_t start, bool accent)
    {
        const auto from = std::max(first, start);
        const auto end = std::min<std::int64_t>(first + count, start + clicks.getNumSamples());
        if (end > from)
            for (int ch = 0; ch < 2; ++ch)
                out.addFrom(ch, int(from - first), clicks, accent ? 1 : 0, int(from - start), int(end - from));
    }
    void addCountInClick(juce::AudioBuffer<float>& out, int count)
    {
        for (int pulse = 0; pulse < countIn.pulses; ++pulse)
        {
            const auto start = std::llround(pulse * countIn.samplesPerPulse);
            if (start >= countIn.elapsed + count) break;
            addClickPulse(out, countIn.elapsed, count, start, pulse == 0);
        }
    }
    void addClick(juce::AudioBuffer<float> &out, std::int64_t first, int count)
    {
        const auto &map = graph->conductor();
        const auto earliest = std::max<std::int64_t>(0, first - clicks.getNumSamples() + 1);
        const auto beat = graph->frameToBeat(earliest);
        int bar = map.barAt(beat);
        for (;; ++bar)
        {
            const auto startBeat = map.barStart(bar);
            if (graph->beatToFrame(startBeat) >= first + count)
                break;
            const auto meter = map.meterAt(startBeat);
            const double spacing = 4. / meter.denominator;
            const int begin =
                bar == map.barAt(beat) ? std::max(0, int(std::floor((beat - startBeat) / spacing)) - 1) : 0;
            for (int pulse = begin; pulse < meter.numerator; ++pulse)
            {
                const double tick = startBeat + pulse * spacing;
                if (tick >= map.barStart(bar + 1))
                    break; // A pickup may end before its declared measure.
                const auto start = graph->beatToFrame(tick);
                if (start >= first + count)
                    break;
                addClickPulse(out, first, count, start, pulse == 0);
            }
        }
    }

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
        const juce::ScopedLock setup(deviceSetup);
        const juce::ScopedLock lock(gate);
        audioTimings.reset();
        ++deviceGeneration;
        deviceInputChannels.prepare(device->getActiveInputChannels(), device->getInputChannelNames().size());
        endAudition();endWritePass();
        const double newRate = device->getCurrentSampleRate();
        if(cycleMidi && newRate!=rate){cycleMidi->interrupted();running=false;}
        frame = std::llround(frame * newRate / rate);
        rate = newRate;
        spectrum.resetPartial();
        loudness.prepare(rate);truePeak.reset();heldTruePeak.store(0);
        block = std::max(16, device->getCurrentBufferSizeSamples());
        output.setSize(2, block);
        controlRoom.prepare(rate,device->getActiveOutputChannels().countNumberOfSetBits()==1);
        manager.startSources(device,block);
        clicks.setSize(2, (int) std::ceil(rate * 0.04));
        for (int i = 0; i < clicks.getNumSamples(); ++i) {
            const double t = i / rate;
            const double envelope = (1. - std::exp(-t * 2000.)) * std::exp(-t * 170.);
            clicks.setSample(0, i, (float)(0.16 * envelope * std::sin(t * juce::MathConstants<double>::twoPi * 960.)));
            clicks.setSample(1, i, (float)(0.23 * envelope * std::sin(t * juce::MathConstants<double>::twoPi * 1536.)));
        }
        collector.reset(rate);
        liveKeyboard.clear();
        sliceMidi.ensureSize(16384);
        if (graph) graph->prepare(rate, block);
        followLoopRange(); updateTouchClock();
        chase = true;
    }

    void audioDeviceStopped() override {
        const juce::ScopedLock setup(deviceSetup);
        const juce::ScopedLock lock(gate);
        audioTimings.reset();
        ++deviceGeneration;
        liveKeyboard.clear();
        audioInputMonitor.store(AudioInputMonitorMode::off, std::memory_order_relaxed);
        manager.stopSources();
        controlRoom.clearField();
        if(cycleMidi){cycleMidi->interrupted();running=false;}
        if (capturingAudio() || midiRecording) recordingProblem = RecordingProblem::disconnected;
        endAudition();endWritePass();
        if (graph) graph->reset();
        chase = true;
    }

    void hardwareOutput(juce::AudioBuffer<float>& audio,float* const* outs,int channels,int offset,
                        const juce::AudioIODeviceCallbackContext& context)
    {
        if(channels==0)return;
        auto sliceContext=context;
        std::uint64_t time=0;
        if(context.hostTimeNs && offset>0)
        {
            time=*context.hostTimeNs+std::uint64_t(std::llround(offset*1.e9/rate));
            sliceContext.hostTimeNs=&time;
        }
        // Tone generators, the reference deck and note/take previews all pass
        // through this final stage. Programme taps and exports are upstream.
        manager.mixSources(audio,sliceContext);
        controlRoom.process(audio.getWritePointer(0),audio.getWritePointer(1),audio.getNumSamples(),channels==1);
        const int n=audio.getNumSamples();
        for(int ch=0;ch<channels;++ch)juce::FloatVectorOperations::copy(outs[ch]+offset,audio.getReadPointer(ch),n);
        if(channels==1)
        {
            juce::FloatVectorOperations::add(outs[0]+offset,audio.getReadPointer(1),n);
            juce::FloatVectorOperations::multiply(outs[0]+offset,.5f,n);
        }
    }

    void audioDeviceIOCallbackWithContext(const float* const* ins, int numIns, float* const* outs, int numOuts,
                                          int frames, const juce::AudioIODeviceCallbackContext& context) override {
        const auto ticket = audioTimings.configuration();
        const bool measuring = audioPerformance::Capture::isActive(ticket);
        const double started = measuring ? juce::Time::getMillisecondCounterHiRes() : 0.;
        double callbackRate = 0.;
        const juce::ScopeGuard measure{[&] {
            if (measuring && callbackRate > 0.)
                audioTimings.record(ticket, frames, callbackRate, juce::Time::getMillisecondCounterHiRes() - started);
        }};
        juce::ScopedNoDenormals noDenormals;
        float* enabledOuts[2] {};
        int enabledCount = 0;
        for (int ch = 0; ch < numOuts; ++ch) if (outs[ch]) {
            juce::FloatVectorOperations::clear(outs[ch], frames);
            if (enabledCount < 2) enabledOuts[enabledCount++] = outs[ch];
        }
        if (frames <= 0) return;
        const juce::ScopedLock lock(gate);
        callbackRate = rate;
        const AudioInputBlock inputs(deviceInputChannels, ins, numIns);
        const bool audioRecording = capturingAudio();
        const bool punching = audioRecording && capture.punch;
        const bool interruptedCountIn = countIn.waiting() && recordingProblem != RecordingProblem::none;
        const int prefix = interruptedCountIn ? frames
            : int(std::min<std::int64_t>(frames, countIn.length - countIn.elapsed));
        if (!punching && prefix < frames) writeInputs(inputs, frames - prefix, prefix);
        liveInput(frames);
        if (!graph)
        {
            for(int offset=0;offset<frames;)
            {
                const int n=std::min(block,frames-offset);
                juce::AudioBuffer<float> view(output.getArrayOfWritePointers(),2,n);
                view.clear();
                hardwareOutput(view,enabledOuts,enabledCount,offset,context);
                offset+=n;
            }
            return;
        }
        captureMidi(frames, prefix);
        const bool capturing = audioRecording || midiRecording;
        const bool cycleCapture=(audioRecording && capture.cycle && !punching) || bool(cycleMidi);
        const bool bounded=punching || !capturing || cycleCapture;
        const bool loopPlayback=cycleCapture || (looping && !capturing);
        const auto loop = audioRecording && capture.cycle ? juce::Range<std::int64_t>(capture.loopIn,capture.loopOut) : graph->sampleRange(true);
        const auto boundary = punching ? capture.loopOut + capture.compensation
                                      : loopPlayback ? loop.getEnd() : graph->length();
        const auto finishPass = [&] {
            if (!running || !bounded || frame < boundary) return;
            endWritePass();
            if (loopPlayback) { frame = loop.getStart(); graph->restartLoop(); }
            else { running = false;truePeak.flush();publishTruePeak();graph->reset(); graph->chaseParameters(frame); }
            chase = true;
        };
        finishPass();
        auto control=mapped.begin();
        for (int done = 0; done < frames;) {
            expireControllers();
            while(control!=mapped.end() && (*control).samplePosition<=done){useController(*control);++control;}
            auto n = std::min(block, frames - done);
            if(control!=mapped.end())n=std::min(n,(*control).samplePosition-done);
            if(controllers.expiry!=INT64_MAX)n=(int)std::min<std::int64_t>(n,controllers.expiry-inputClock);
            const bool counting = done < prefix;
            if (counting) n = std::min(n, prefix - done);
            if (running && bounded) n = (int)std::min<std::int64_t>(n, boundary - frame);
            if (punching && running)
            {
                if (frame < capture.loopIn) n = int(std::min<std::int64_t>(n, capture.loopIn - frame));
                else if (frame < capture.loopOut) n = int(std::min<std::int64_t>(n, capture.loopOut - frame));
                if (frame >= capture.loopIn) writeInputs(inputs, n, done);
            }
            sliceMidi.clear();
            sliceMidi.addEvents(live, done, n, -done);
            juce::AudioBuffer<float> view(output.getArrayOfWritePointers(), 2, n);
            updateTouchClock();
            const auto mode = audioInputMonitor.load(std::memory_order_relaxed);
            const bool audibleCapture = !counting && audioRecording &&
                (!punching || (running && frame >= capture.loopIn && frame < capture.loopOut));
            const bool hearInput = mode == AudioInputMonitorMode::input ||
                (mode == AudioInputMonitorMode::automatic && (!running || audibleCapture));
            const RenderGraph::InputBlock inputSlice{&inputs, done, hearInput};
            graph->render(view, frame, n, running, &sliceMidi, !counting && chase, loopPlayback,
                          audibleCapture || (!counting && midiRecording), inputSlice);
            spectrum.push(view, n, rate);
            if(running){
                loudness.push(view.getReadPointer(0),view.getReadPointer(1),n);
                truePeak.push(view.getReadPointer(0),view.getReadPointer(1),n);publishTruePeak();
            }
            if (counting && !interruptedCountIn) addCountInClick(view, n);
            else if (running && metronome) addClick(view, frame, n);
            if (!counting) chase = false;
            hardwareOutput(view,enabledOuts,enabledCount,done,context);
            inputClock+=n;
            if (counting)
            {
                if (!interruptedCountIn)
                {
                    countIn.elapsed += n;
                    if (!countIn.waiting()) { running = true; finishPass(); }
                }
            }
            else if (running) {
                frame += n;
                finishPass();
            }
            updateTouchClock();
            done += n;
        }
    }
};

Engine::Engine() : Engine(true) {}
Engine::Engine(bool readCatalog) : impl(std::make_unique<Impl>(readCatalog)) {}
Engine::~Engine() = default;
juce::AudioDeviceManager& Engine::devices() { return impl->manager; }
void Engine::setAudioPerformanceCapture(bool active)
{
    if (active) impl->audioTimings.start();
    else impl->audioTimings.pause();
}
void Engine::resetAudioPerformanceCapture() { impl->audioTimings.reset(); }
AudioPerformanceReading Engine::audioPerformanceReading() const
{
    AudioPerformanceReading reading;
    if (auto *device = impl->manager.getCurrentAudioDevice())
    {
        reading.deviceName = device->getName();
        reading.driverName = device->getTypeName();
        reading.sampleRate = device->getCurrentSampleRate();
        reading.bufferFrames = device->getCurrentBufferSizeSamples();
        reading.inputChannels = device->getActiveInputChannels().countNumberOfSetBits();
        reading.outputChannels = device->getActiveOutputChannels().countNumberOfSetBits();
        reading.inputLatencyFrames = device->getInputLatencyInSamples();
        reading.outputLatencyFrames = device->getOutputLatencyInSamples();
        reading.driverXRuns = device->getXRunCount();
    }
    reading.timing = impl->audioTimings.read();
    return reading;
}

juce::var AudioPerformanceReading::report() const
{
    using namespace juce;
    DynamicObject::Ptr document = new DynamicObject;
    document->setProperty("format", "Undercut audio performance");
    document->setProperty("version", 1);
    document->setProperty("capturedAt", Time::getCurrentTime().toISO8601(true));
    document->setProperty("device", deviceName);
    document->setProperty("driver", driverName);
    document->setProperty("sampleRateHz", sampleRate);
    document->setProperty("bufferFrames", bufferFrames);
    document->setProperty("inputChannels", inputChannels);
    document->setProperty("outputChannels", outputChannels);
    document->setProperty("inputLatencyFrames", inputLatencyFrames);
    document->setProperty("outputLatencyFrames", outputLatencyFrames);
    document->setProperty("driverSessionXRuns", driverXRuns < 0 ? var{} : var(driverXRuns));
    document->setProperty("callbacks", int64(timing.callbacks));
    document->setProperty("callbacksOverBudget", int64(timing.lateCallbacks));
    document->setProperty("captureActive", timing.active);
    if (timing.callbacks > 0)
    {
        document->setProperty("lastCallbackFrames", timing.latestFrames);
        document->setProperty("lastCallbackMs", timing.latestMs);
        document->setProperty("lastDeadlineMs", timing.latestDeadlineMs);
        document->setProperty("meanLoadPercent", 100. * timing.averageLoad);
        document->setProperty("peakLoadPercent", 100. * timing.peakLoad);
        document->setProperty("p95BoundaryPercent", 100. * timing.percentile95Boundary);
        document->setProperty("p95AtOrAboveBoundary", timing.percentile95AboveBoundary);
    }
    return var(document.get());
}

juce::String Engine::startDevice(bool useSavedSettings) {
    auto& d = *impl;
    if (d.attached && d.manager.getCurrentAudioDevice()) return {};
    if (!d.attached) {
        d.manager.addAudioCallback(&d);
        d.manager.addMidiInputDeviceCallback({}, &d.collector);
        d.manager.addChangeListener(&d);
        d.attached = true;
    }
    d.rememberDeviceSetup = useSavedSettings;
    const auto saved = useSavedSettings ? juce::XmlDocument::parse(appPaths::settingsFile("Audio/devices.xml")) : nullptr;
    return d.manager.initialise(0, 2, saved.get(), true);
}

juce::String Engine::setSession(const Session& s,bool reuseLoadedElastic,bool keepCurrentOnError)
{
    return installSession(s,reuseLoadedElastic,keepCurrentOnError,{});
}

juce::String Engine::installSession(const Session& s,bool reuseLoadedElastic,bool keepCurrentOnError,const juce::String& requiredInstance) {
    {const juce::ScopedLock lock(impl->gate);if(impl->cycleMidi)return "Finish MIDI cycle recording before replacing the live graph.";}
    auto staged=std::move(impl->stagedElastic);
    if(impl->lastFreeze && impl->lastFreeze->project!=s.folder)impl->lastFreeze.reset();
    if(!staged && reuseLoadedElastic && impl->graph)staged=impl->graph->loadedElastic();
    cancelElasticUpdate();
    std::vector<int> order;
    if(auto result=validateConductor(s);result.failed())return result.getErrorMessage();
    if(auto result=midiMap::validate(s);result.failed())return result.getErrorMessage();
    if (auto result = channelRenderOrder(s, order); result.failed())
        return result.getErrorMessage();
    auto& d = *impl;
    double rate; int block;
    {
        const juce::ScopedLock lock(d.gate);
        rate = d.rate; block = d.block;
    }
    FreezePlaybackMap prints;
    if(reuseLoadedElastic && d.graph)prints=d.graph->loadedFreezes();
    if(reuseLoadedElastic && d.lastFreeze)
        for(const auto& t:s.tracks)if(t.freeze && t.freeze->id==d.lastFreeze->receipt.id)prints[t.id]=d.lastFreeze;
    auto next = std::make_unique<RenderGraph>(s, d.files, d.plugins, d.known, rate, block, false,-1,false,staged.get(),-1,&prints);
    auto issues = next->errors;
    if(keepCurrentOnError && issues.isNotEmpty())return issues;
    if(requiredInstance.isNotEmpty())
    {
        juce::String failure="The requested device was not present in the prepared graph.";
        visitDeviceSlots(s,[&](int track,int slot,const PluginSlot& model,const juce::String&){
            if(model.instanceId!=requiredInstance)return;
            const auto* status=next->deviceStatus(track<0?juce::String{}:s.tracks[size_t(track)].id,slot,requiredInstance);
            if(status)failure=status->loaded?juce::String{}:studio::projectDevices::diagnostic(*status);
        });
        if(failure.isNotEmpty())return failure;
    }
    ControllerTargets bindings(s,*next);
    d.auditionRoutes.reserve(s.tracks.size());
    d.clearWatch();
    {
        const juce::ScopedLock lock(d.gate);
        const auto beat = d.graph ? d.graph->frameToBeat(d.frame) : 0.;
        if (d.rate != rate || d.block != block) next->prepare(d.rate, d.block);
        if(d.graph)d.finishControllers();
        std::swap(d.controllers,bindings);
        d.endAudition();
        d.graph.swap(next);
        d.looping = s.loopEnabled;
        d.frame = std::min<std::int64_t>(d.graph->length(), d.graph->beatToFrame(beat));
        d.updateTouchClock();
        if (!d.running) d.graph->chaseParameters(d.frame);
        d.followLoopRange();
        d.chase = true;
    }
    return requiredInstance.isEmpty()?issues:juce::String{};
}

juce::Result Engine::freezeTrack(const Session& s, const juce::String& id, int count, double rate, double tail,
                                 TrackFreeze& out, const std::function<bool()>& cancel)
{
    freezeRender::Plan plan;
    if (auto r = freezeRender::plan(s, id, count, rate, tail, plan, cancel); r.failed())
        return r;
    std::unique_ptr<RenderGraph> graph;
    if (auto r = freezeRender::build(s, plan, impl->files, impl->plugins, impl->known, graph); r.failed())
        return r;
    TrackFreeze made;
    if (auto r = freezeRender::write(s, plan, *graph, made, cancel); r.failed())
        return r;
    if (auto r = freezeRender::open(s.folder, made, true, impl->lastFreeze); r.failed())
        return r;
    out = std::move(made);
    return juce::Result::ok();
}

void Engine::cancelFreeze()
{
    ++*impl->freezeRevision;
    impl->freezeFraction.store(-1.f);
}
float Engine::freezeProgress() const noexcept { return impl->freezeFraction.load(std::memory_order_relaxed); }

juce::Result Engine::installFreeze(const Session& session, const juce::String& id)
{
    auto& d = *impl;
    auto it =
        std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) { return t.id == id; });
    if (it == session.tracks.end() || !it->freeze)
        return juce::Result::fail("No frozen performance selected.");
    if (auto r = freeze::validate(*it); r.failed())
        return r;
    const auto index = int(it - session.tracks.begin());
    auto prepared = d.lastFreeze;
    if (!prepared || !prepared->matches(session.folder, *it->freeze))
        if (auto r = freezeRender::open(session.folder, *it->freeze, false, prepared); r.failed())
            return r;
    RenderGraph* original = nullptr;
    double rate;
    int block;
    {
        const juce::ScopedLock lock(d.gate);
        if (!d.graph || d.capturingAudio() || d.midiRecording)
            return juce::Result::fail("No available playback graph, or recording is active.");
        original = d.graph.get();
        rate = d.rate;
        block = d.block;
    }
    juce::String error;
    auto swap = original->prepareFreezeInstall(session, index, prepared, error);
    if (!swap)
        return juce::Result::fail(error);
    ControllerTargets bindings(session, *original);
    if (d.watch && d.watch->trackIndex == index && freeze::ownsSlot(*it, d.watch->slotIndex))
        d.clearWatch();
    bool removeDelay = false;
    {
        const juce::ScopedLock lock(d.gate);
        if (d.graph.get() != original || d.rate != rate || d.block != block || d.capturingAudio() || d.midiRecording)
            return juce::Result::fail("Track or audio device changed during freeze installation.");
        d.finishControllers();
        std::swap(d.controllers, bindings);
        swap();
        removeDelay = !d.running && original->hasPrintedDelay();
    }
    if (removeDelay)
    {
        auto align = original->prepareLatencyRefresh(true, true);
        const juce::ScopedLock lock(d.gate);
        align();
    }
    d.lastFreeze = std::move(prepared);
    return juce::Result::ok();
}

void Engine::freezeTrackAsync(Session s, juce::String id, int count, double rate, double tail,
                              std::function<void(juce::Result, TrackFreeze)> done)
{
    auto* d = impl.get();
    auto revision = d->freezeRevision;
    const auto generation = ++*revision;
    d->freezeFraction.store(0.f);
    if (!d->freezeWorker)
        d->freezeWorker = std::make_unique<juce::ThreadPool>(1);
    auto snapshot = std::make_shared<const Session>(std::move(s));
    auto plan = std::make_shared<freezeRender::Plan>();
    const auto alive = d->exportAlive;
    const auto cancelled = [revision, generation, alive]
    { return !alive->load() || revision->load() != generation; };
    d->freezeWorker->addJob(
        [d, snapshot, id, count, rate, tail, plan, revision, generation, cancelled, alive,
         done = std::move(done)]()
        {
            // Fingerprint the authored data before opening source media. Repeat its check
            // before publishing so replacement during a print cannot change the receipt.
            auto status = freezeRender::plan(*snapshot, id, count, rate, tail, *plan, cancelled);
            juce::MessageManager::callAsync(
                [d, snapshot, plan, revision, generation, cancelled, alive, status, done]() mutable
                {
                    if (!alive->load())
                        return;
                    std::unique_ptr<RenderGraph> prepared;
                    if (cancelled())
                        status = juce::Result::fail("Freeze canceled.");
                    if (status.wasOk())
                        status =
                            freezeRender::build(*snapshot, *plan, d->files, d->plugins, d->known, prepared);
                    if (status.failed())
                    {
                        if (generation == revision->load())
                            d->freezeFraction.store(-1.f);
                        if (done)
                            done(status, {});
                        return;
                    }
                    std::shared_ptr<RenderGraph> graph(
                        prepared.release(),
                        [](RenderGraph* retire)
                        {
                            auto* mm = juce::MessageManager::getInstanceWithoutCreating();
                            if (mm && !mm->isThisTheMessageThread() &&
                                juce::MessageManager::callAsync([retire] { delete retire; }))
                                return;
                            delete retire;
                        });
                    d->freezeWorker->addJob(
                        [d, snapshot, plan, graph = std::move(graph), revision, generation, cancelled, alive,
                         done]() mutable
                        {
                            TrackFreeze print;
                            auto rendered = freezeRender::write(*snapshot, *plan, *graph, print, cancelled,
                                                                [&](float p)
                                                                {
                                                                    if (!cancelled())
                                                                        d->freezeFraction.store(
                                                                            p, std::memory_order_relaxed);
                                                                });
                            std::shared_ptr<const freezeRender::Playback> media;
                            if (rendered.wasOk())
                                rendered = freezeRender::open(snapshot->folder, print, true, media);
                            juce::MessageManager::callAsync(
                                [d, rendered, media = std::move(media), print = std::move(print),
                                 graph = std::move(graph), revision, generation, alive, done]() mutable
                                {
                                    // The last reference to the offline hosted processors belongs to the
                                    // message thread.
                                    if (!alive->load())
                                        return;
                                    if (revision->load() == generation)
                                    {
                                        d->freezeFraction.store(-1.f);
                                        if (rendered.wasOk())
                                            d->lastFreeze = std::move(media);
                                    }
                                    if (done)
                                        done(rendered, std::move(print));
                                });
                        });
                });
        });
}

void Engine::cancelElasticUpdate()
{
    impl->stagedElastic.reset();
    ++*impl->elasticRevision;
}

void Engine::stageElastic(const Session& s, std::function<void(juce::String)> done, const juce::File& cacheDirectory,
                          std::shared_ptr<const std::atomic<bool>> requestActive)
{
    jassert(juce::MessageManager::existsAndIsCurrentThread());
    auto& d = *impl;
    d.stagedElastic.reset();
    auto revision = d.elasticRevision;
    const auto id = ++*revision;
    double rate;
    {
        const juce::ScopedLock lock(d.gate);
        rate = d.rate;
    }
    if (!d.elasticWorker)
        d.elasticWorker = std::make_unique<juce::ThreadPool>(1);
    auto complete = engineCompletion([revision, id, alive = d.exportAlive, owner = &d, requestActive,
                                      done = std::move(done)](juce::String issue,
                                                              std::shared_ptr<elasticAudio::Snapshot> snapshot) {
        if (!alive->load())
            return;
        const bool current = id == revision->load() && (!requestActive || requestActive->load());
        if (current && issue.isEmpty())
            owner->stagedElastic = std::move(snapshot);
        if (done)
            done(current ? issue : "Elastic preparation canceled.");
    });
    d.elasticWorker->addJob(
        [s, revision, id, rate, cacheDirectory, alive = d.exportAlive, complete = std::move(complete),
         requestActive = std::move(requestActive)]()
        {
            auto cancelled = [&] {
                return id != revision->load() || !alive->load() || (requestActive && !requestActive->load());
            };
            auto snapshot = std::make_shared<elasticAudio::Snapshot>();
            auto issue = elasticAudio::stage(s, cancelled, snapshot.get(), rate, cacheDirectory).getErrorMessage();
            complete(std::move(issue), std::move(snapshot));
        });
}

void Engine::setElasticClipAsync(const Session& s, const juce::String& trackId, const juce::String& clipId,
                                 std::function<void(juce::String)> done, std::function<bool()> stillCurrent)
{
    auto* d = impl.get();
    auto revision = d->elasticRevision;
    const auto id = ++*revision;
    RenderGraph* original = nullptr;
    double rate = 0;
    {
        const juce::ScopedLock lock(d->gate);
        original = d->graph.get();
        rate = d->rate;
    }
    if (!d->elasticWorker)
        d->elasticWorker = std::make_unique<juce::ThreadPool>(1);
    d->elasticWorker->addJob(
        [s, trackId, clipId, revision, id, original, rate, d, alive = d->exportAlive, done = std::move(done),
         stillCurrent = std::move(stillCurrent)]()
        {
            auto cancelled = [&] { return id != revision->load() || !alive->load(); };
            juce::String error;
            bool found = false;
            for (const auto& t : s.tracks)
                if (t.id == trackId && t.type == "audio")
                    found = std::any_of(t.clips.begin(), t.clips.end(),
                                        [&](const auto& c) { return c.id == clipId; });
            RenderGraph::AudioCommit swap;
            if (!found || !original)
                error = "Selected elastic clip is unavailable.";
            else if (!cancelled())
                swap = RenderGraph::buildAudioTrack(s, trackId, rate, cancelled, error);
            juce::MessageManager::callAsync(
                [d, id, revision, original, rate, alive, swap = std::move(swap), error, done,
                 stillCurrent]() mutable
                {
                    if (!alive->load())
                        return;
                    const bool valid = id == revision->load() && (!stillCurrent || stillCurrent());
                    {
                        const juce::ScopedLock lock(d->gate);
                        if (!valid || id != revision->load() || original != d->graph.get() || rate != d->rate)
                            error = "Elastic preparation canceled.";
                        else if (swap)
                            swap(*original);
                    }
                    if (done)
                        done(error);
                });
        });
}

bool Engine::setConductor(const Session &session, bool includeTrackAutomation)
{
    auto staged=std::move(impl->stagedElastic);
    cancelElasticUpdate();
    if (validateConductor(session).failed())
        return false;
    auto &d = *impl;
    RenderGraph *graph = nullptr;
    double rate;
    int block;
    {
        const juce::ScopedLock lock(d.gate);
        if (d.capturingAudio() || d.midiRecording || !d.graph)
            return false;
        graph = d.graph.get();
        rate = d.rate;
        block = d.block;
    }
    auto commit = graph->prepareConductor(session, rate, block,staged.get());
    if (!commit)
        return false;
    std::function<void()> mix, parameters;
    if (includeTrackAutomation)
    {
        mix = graph->prepareMixSettings(session);
        parameters = graph->prepareParameterLanes(session);
    }
    {
        const juce::ScopedLock lock(d.gate);
        if (graph != d.graph.get() || rate != d.rate || block != d.block || d.capturingAudio() || d.midiRecording)
            return false;
        const auto projected = commit(d.frame, d.running && !d.chase);
        if (includeTrackAutomation)
        {
            mix();
            parameters();
        }
        d.looping = session.loopEnabled;
        d.frame = std::clamp<std::int64_t>(projected, 0, graph->length());
        if (d.frame != projected)
        {
            // Shortening the song past the playhead is a genuine relocation.
            ++d.playheadRelocation;
            d.endAudition();
            d.endWritePass();
            graph->reset();
            d.chase = true;
        }
        d.followLoopRange();
        if (!d.running)
            graph->chaseParameters(d.frame);
        d.updateTouchClock();
    }
    return true;
}

juce::Result Engine::updateClipGain(const Session &s, const juce::String &track, const juce::String &clip)
{
    return updateClipGains(s, track, {clip});
}

juce::Result Engine::updateClipGains(const Session &s, const juce::String &track,
                                     const std::vector<juce::String> &clips)
{
    return applyClipGains(s, track, clips, nullptr);
}

juce::Result Engine::previewClipGains(const Session &s, const juce::String &track,
                                      const std::vector<std::pair<juce::String, ClipGain>> &changes)
{
    std::vector<juce::String> ids;
    ids.reserve(changes.size());
    for (const auto &change : changes)
        ids.push_back(change.first);
    return applyClipGains(s, track, ids, &changes);
}

juce::Result Engine::applyClipGains(const Session &s, const juce::String &track,
                                    const std::vector<juce::String> &clips,
                                    const std::vector<std::pair<juce::String, ClipGain>> *changes)
{
    auto &d = *impl;
    RenderGraph *graph;
    double rate;
    int block;
    {
        const juce::ScopedLock lock(d.gate);
        graph = d.graph.get();
        rate = d.rate;
        block = d.block;
    }
    if (!graph)
        return juce::Result::fail("No active audio session.");
    juce::String issue;
    auto commit = graph->prepareClipGains(s, track, clips, issue, changes);
    if (!commit)
        return juce::Result::fail(issue);
    {
        const juce::ScopedLock lock(d.gate);
        if (graph != d.graph.get() || rate != d.rate || block != d.block)
            return juce::Result::fail("The active audio graph changed.");
        commit(d.frame, d.running && !d.chase);
    }
    return juce::Result::ok();
}

bool Engine::updateMidiTrack(const Session &s, const juce::String &id)
{
    auto &d = *impl;
    RenderGraph *graph = nullptr;
    double rate = 0;
    int block = 0;
    {
        const juce::ScopedLock lock(d.gate);
        graph = d.graph.get();
        rate = d.rate;
        block = d.block;
    }
    if (!graph)
        return false;
    auto commit = graph->prepareMidiTrack(s, id, rate, block);
    if (!commit)
        return false;
    {
        const juce::ScopedLock lock(d.gate);
        if (graph != d.graph.get() || rate != d.rate || block != d.block)
            return false;
        commit(d.frame, d.running && !d.chase);
        graph->setRanges(s);
    }
    return true;
}

void Engine::setParameterLanes(const Session& s) {
    if (!impl->graph) return;
    auto swap = impl->graph->prepareParameterLanes(s);
    {
        const juce::ScopedLock lock(impl->gate);
        swap();
        if (!impl->running) impl->graph->chaseParameters(impl->frame);
    }
}

void Engine::previewAutomation(const Session& session, const automation::CurvePreview* preview)
{
    auto& d = *impl;
    const juce::ScopedLock setup(d.deviceSetup);
    if (!d.graph) return;
    auto install = d.graph->prepareAutomationPreview(session, preview);
    if (!install) return;
    const juce::ScopedLock lock(d.gate);
    install(d.frame, d.running);
}

std::vector<ParameterInfo> Engine::parameters(int track, int slot) const {
    if (auto* p = impl->graph ? impl->graph->processor(track, slot) : nullptr) return describeParameters(*p);
    return {};
}
std::vector<InstrumentBusInfo> Engine::instrumentOutputs(int track) const
{
    return impl->graph?impl->graph->instrumentOutputs(track):std::vector<InstrumentBusInfo>{};
}
juce::Result Engine::setInstrumentParameter(int track,const ParameterInfo& info,float normalized)
{
    auto* p=track>=0 && impl->graph?impl->graph->processor(track,-1):nullptr;
    auto* control=p?findParameter(*p,info.id,info.index,info.name):nullptr;
    if(!control || !std::isfinite(normalized) || normalized<0 || normalized>1)
        return juce::Result::fail("The instrument parameter or its requested value is unavailable.");
    control->beginChangeGesture();
    control->setValueNotifyingHost(normalized);
    control->endChangeGesture();
    return juce::Result::ok();
}

juce::String Engine::parameterText(int track, int slot, const juce::String& id, float normalized,int index,const juce::String& name) const {
    normalized = std::isfinite(normalized) ? juce::jlimit(0.f, 1.f, normalized) : 0.f;
    if (auto* proc = impl->graph ? impl->graph->processor(track, slot) : nullptr) {
        if (auto* p = findParameter(*proc,id,index,name)) {
            auto result = p->getText(normalized, 128).trim();
            const auto unit = p->getLabel().trim();
            if (result.isNotEmpty()) return unit.isEmpty() || result.endsWithIgnoreCase(unit) ? result : result + " " + unit;
        }
    }
    return juce::String(normalized * 100.f, 1) + "%";
}

juce::Result Engine::parameterValueForText(int track, int slot, const juce::String &id, int index,
                                           const juce::String &name, const juce::String &input,
                                           float &result) const
{
    using namespace juce;
    auto *proc = impl->graph ? impl->graph->processor(track, slot) : nullptr;
    auto *p = proc ? findParameter(*proc, id, index, name) : nullptr;
    if (!p)
        return Result::fail("The assigned parameter is unavailable.");
    const auto text = automation::cleanNumber(input);
    if (text.isEmpty() || text.length() > 128)
        return Result::fail("Enter a parameter value.");
    const auto label = p->getLabel().trim();
    auto shown = [&](float value) { return automation::cleanNumber(p->getText(value, 128)); };
    auto exact = [&](const String &choice)
    {
        return choice.isNotEmpty() && (choice.equalsIgnoreCase(text) ||
                                       (label.isNotEmpty() && (choice + " " + label).equalsIgnoreCase(text)));
    };
    const int steps = p->getNumSteps();
    if ((p->isDiscrete() || p->isBoolean()) && steps >= 2 && steps <= 4096)
    {
        for (int i = 0; i < steps; ++i)
        {
            const auto value = float(i) / (steps - 1);
            if (exact(shown(value)))
            {
                result = value;
                return Result::ok();
            }
        }
        return Result::fail("Enter one of the parameter's displayed choices.");
    }
    auto requested = automation::quantity(text);
    const auto lowText = shown(0), highText = shown(1);
    auto low = automation::quantity(lowText), high = automation::quantity(highText);
    const String unit = label.isNotEmpty() ? label : (low ? low->unit : String{});
    if (requested)
        automation::baseUnit(*requested, unit);
    if (low && high && requested)
    {
        automation::baseUnit(*low, unit);
        automation::baseUnit(*high, unit);
        if (low->unit == high->unit && low->unit == requested->unit &&
            (requested->value < std::min(low->value, high->value) - 1.e-9 ||
             requested->value > std::max(low->value, high->value) + 1.e-9))
            return Result::fail("Enter a value between " + lowText + " and " + highText + ".");
    }
    const auto accept = [&](float value)
    {
        if (!std::isfinite(value) || value < 0.f || value > 1.f)
            return false;
        const auto representation = shown(value);
        if (exact(representation))
            return true;
        auto printed = automation::quantity(representation);
        if (!requested || !printed)
            return false;
        automation::baseUnit(*printed, unit);
        const double tolerance =
            std::max(1.e-9 * std::max(1., std::abs(printed->value)), .500001 * printed->resolution);
        return printed->unit == requested->unit && std::abs(printed->value - requested->value) <= tolerance;
    };
    // Some VST3 controllers parse the unit, others expect a bare physical number. Only
    // accept an inverse conversion that the same parameter formats back to the requested value.
    StringArray candidates{text};
    if (requested)
    {
        automation::Quantity one{1., 1., unit};
        automation::baseUnit(one, unit);
        if (one.unit == requested->unit)
            candidates.addIfNotAlreadyThere(String(requested->value / one.value, 12));
    }
    for (const auto &candidate : candidates)
    {
        const auto parsed = p->getValueForText(candidate);
        if (accept(parsed))
        {
            result = parsed;
            return Result::ok();
        }
    }
    return Result::fail("Enter a value in the parameter's displayed units.");
}

void Engine::watchParameters(int track, int slot) {
    if (impl->watch && impl->watch->trackIndex == track && impl->watch->slotIndex == slot) return;
    impl->clearWatch();
    if (auto* proc = impl->graph ? impl->graph->processor(track, slot) : nullptr) {
        auto watch = std::make_unique<ParameterWatch>(*proc, track, slot, impl->touchBeat, impl->touchRolling);
        const juce::ScopedLock lock(impl->gate);
        impl->graph->setGestureFlags(track, slot, watch->gesture.get(), watch->count);
        impl->watch = std::move(watch);
    }
}
void Engine::setAutomationWriteMode(AutomationWriteMode mode)
{
    const juce::ScopedLock lock(impl->gate);
    if(impl->watch)impl->watch->setMode(mode);
}
void Engine::endParameterWritePass()
{
    const juce::ScopedLock lock(impl->gate);
    impl->finishControllers(true);
    if(impl->watch)impl->watch->finish(impl->watchBeat());
}
void Engine::clearParameterWatch() { impl->clearWatch(); }
std::vector<TouchedParameter> Engine::drainParameterTouches() {
    return impl->watch ? impl->watch->drain() : std::vector<TouchedParameter>{};
}

double Engine::watchedPosition() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->watchBeat();
}
std::uint64_t Engine::controllerRevision() const
{
    return impl->controllerEdits.load(std::memory_order_relaxed);
}
void Engine::beginControllerLearn()
{
    const juce::ScopedLock lock(impl->gate);
    impl->learned.reset();
    impl->learnInput = true;
}
void Engine::cancelControllerLearn()
{
    const juce::ScopedLock lock(impl->gate);
    impl->learnInput = false;
    impl->learned.reset();
}
std::optional<Engine::ControllerInput> Engine::learnedController() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->learned;
}
juce::Result Engine::assignController(Session &s, int track, int slot, const ParameterInfo &p, int ch, int cc)
{
    if (ch < 1 || ch > 16 || cc < 0 || cc >= 120)
        return juce::Result::fail("Select a MIDI CC between 0 and 119.");
    auto *graph = impl->graph.get();
    auto *processor = graph ? graph->processor(track, slot) : nullptr;
    if (!processor || !findParameter(*processor, p.id, p.index, p.name))
        return juce::Result::fail("The parameter is unavailable.");
    PluginSlot *chosen = nullptr;
    juce::String conflict;
    midiMap::devices(s,
                     [&](int t, int fx, PluginSlot &device)
                     {
                         if (t == track && fx == slot)
                             chosen = &device;
                         for (auto &b : device.midiBindings)
                             if (b.channel == ch && b.cc == cc &&
                                 (t != track || fx != slot || !midiMap::matches(b, p.id, p.index, p.name)))
                                 conflict = "Ch " + juce::String(ch) + " CC " + juce::String(cc) +
                                            " already controls " + b.parameterName + ". Unmap it first.";
                     });
    if (conflict.isNotEmpty())
        return juce::Result::fail(conflict);
    if (!chosen || !graph->ownsInstance(track,slot,chosen->instanceId))
        return juce::Result::fail("The selected device has moved.");
    auto &all = chosen->midiBindings;
    auto existing = std::find_if(all.begin(), all.end(),
                                 [&](const auto &b) { return midiMap::matches(b, p.id, p.index, p.name); });
    MidiBinding binding{p.id, p.name, p.index, ch, cc};
    if (existing == all.end())
        all.push_back(binding);
    else
        *existing = binding;
    ControllerTargets next(s, *graph);
    {
        const juce::ScopedLock lock(impl->gate);
        if (impl->learned && impl->learned->channel == ch && impl->learned->cc == cc)
        {
            const int i = next.lookup[(size_t)((ch - 1) * 128 + cc)];
            if (i >= 0)
                next.targets[(size_t)i].previous = impl->learned->value;
        }
        impl->installControllers(next);
        impl->learnInput = false;
        impl->learned.reset();
    }
    return juce::Result::ok();
}
bool Engine::removeController(Session &s, int track, int slot, const ParameterInfo &p)
{
    bool removed = false;
    midiMap::devices(s,
                     [&](int t, int fx, PluginSlot &device)
                     {
                         if (t != track || fx != slot)
                             return;
                         auto &all = device.midiBindings;
                         const auto old = all.size();
                         all.erase(std::remove_if(all.begin(), all.end(), [&](const auto &b)
                                                  { return midiMap::matches(b, p.id, p.index, p.name); }),
                                   all.end());
                         removed = all.size() != old;
                     });
    if (removed && impl->graph)
    {
        ControllerTargets next(s, *impl->graph);
        const juce::ScopedLock lock(impl->gate);
        impl->installControllers(next);
    }
    return removed;
}

void Engine::setRanges(const Session& s) {
    const juce::ScopedLock lock(impl->gate);
    if (!impl->graph || impl->capturingAudio() || impl->midiRecording) return;
    impl->graph->setRanges(s);
    impl->looping = s.loopEnabled;
    impl->followLoopRange();
}

void Engine::previewRange(bool loop, juce::Range<double> beats)
{
    const juce::ScopedLock lock(impl->gate);
    if (!impl->graph || impl->capturingAudio() || impl->midiRecording) return;
    impl->graph->setBeatRange(loop, beats);
    if (loop) impl->followLoopRange();
}

void Engine::refreshLatency()
{
    {
        const juce::ScopedLock lock(impl->gate);
        if (!impl->graph || !impl->graph->latencyNeedsRefresh())
            return;
    }
    auto commit = impl->graph->prepareLatencyRefresh();
    {
        const juce::ScopedLock lock(impl->gate);
        commit();
    }
}

int Engine::processingLatencySamples() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->graph ? impl->graph->latency() : 0;
}

LatencySnapshot Engine::latencyReport() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->graph ? impl->graph->latencyReport() : nullptr;
}

void Engine::setMix(const Session &s)
{
    if (!impl->graph)
        return;
    auto commit = impl->graph->prepareMixSettings(s);
    {
        const juce::ScopedLock lock(impl->gate);
        commit();
    }
}

bool Engine::restoreMix(const Session& session)
{
    if (!impl->graph || !impl->graph->matchesTopology(session)) return false;
    setMix(session);
    return true;
}

bool Engine::restoreEffectBypass(const Session& session)
{
    auto& audio = *impl;
    RenderGraph* graph = nullptr;
    double rate;
    int block;
    {
        const juce::ScopedLock lock(audio.gate);
        if (!audio.running || !audio.graph || audio.capturingAudio() || audio.midiRecording) return false;
        graph = audio.graph.get();
        rate = audio.rate;
        block = audio.block;
    }
    auto install = graph->prepareEffectBypass(session);
    if (!install) return false;
    const juce::ScopedLock lock(audio.gate);
    return audio.running && graph == audio.graph.get() && rate == audio.rate && block == audio.block &&
           !audio.capturingAudio() && !audio.midiRecording && install();
}

bool Engine::restoreEffectRack(const Session& before, const Session& after)
{
    if (before.tracks.size() != after.tracks.size()) return false;
    auto& audio = *impl;
    const juce::ScopedLock setup(audio.deviceSetup);
    RenderGraph* graph;
    {
        const juce::ScopedLock lock(audio.gate);
        if (!audio.running || !audio.graph || audio.capturingAudio() || audio.midiRecording || audio.watch)
            return false;
        graph = audio.graph.get();
    }
    auto install = graph->prepareEffectRack(before, after, audio.plugins, audio.known);
    if (!install) return false;
    const juce::ScopedLock lock(audio.gate);
    return audio.running && graph == audio.graph.get() && !audio.capturingAudio() &&
           !audio.midiRecording && !audio.watch && install();
}

juce::String Engine::installEffectRack(const Session& before, const Session& after, const juce::String& requiredEffect)
{
    if (restoreEffectRack(before, after)) return {};
    return installSession(after, true, requiredEffect.isEmpty(), requiredEffect);
}

void Engine::previewMixerControls(const std::vector<MixerControlPreview>& controls, bool pan)
{
    const juce::ScopedLock lock(impl->gate);
    if (impl->graph) impl->graph->previewMixerControls(controls, pan);
}

void Engine::previewSendControls(const juce::String& source, const juce::String& target, float gain, float balance)
{
    const juce::ScopedLock lock(impl->gate);
    if (impl->graph) impl->graph->previewSendControls(source, target, gain, balance);
}

void Engine::capturePluginState(Session& s) {
    const juce::ScopedLock lock(impl->gate);
    if (impl->graph) impl->graph->captureState(s);
}

std::uint64_t Engine::beginNoteAudition(const juce::String &trackId, int pitch, int channel, float velocity)
{
    auto &d = *impl;
    if (pitch < 0 || pitch > 127 || channel < 1 || channel > 16 || !std::isfinite(velocity) || velocity <= 0)
        return 0;
    const juce::ScopedLock setup(d.deviceSetup);
    const auto allowed = [&] {
        return d.graph && d.manager.getCurrentAudioDevice() && !d.running && !d.capturingAudio() && !d.midiRecording;
    };
    RenderGraph* graph;
    {
        const juce::ScopedLock lock(d.gate);
        if (!allowed()) return 0;
        graph = d.graph.get();
    }
    const auto route = graph->noteAuditionRoute(trackId);
    if (route < 0) return 0;
    auto refresh = graph->prepareNoteAuditionTailRefresh({route});
    const juce::ScopedLock lock(d.gate);
    if (!allowed() || d.graph.get() != graph) return 0;
    refresh();
    if (++d.nextAudition == 0)
        ++d.nextAudition;
    if (!d.graph->beginNoteAudition(trackId, pitch, channel, std::min(1.f, velocity), d.nextAudition))
        return 0;
    return d.auditionToken = d.nextAudition;
}

void Engine::refreshNoteAuditionTails()
{
    auto& d = *impl;
    const juce::ScopedLock setup(d.deviceSetup);
    RenderGraph* graph;
    {
        const juce::ScopedLock lock(d.gate);
        if (!d.graph || d.running) return;
        graph = d.graph.get();
        graph->noteAuditionRoutes(d.auditionRoutes);
    }
    if (d.auditionRoutes.empty()) return;
    // A hosted parameter can reach its processor in a later audio block than the UI edit.
    auto refresh = graph->prepareNoteAuditionTailRefresh(d.auditionRoutes);
    const juce::ScopedLock lock(d.gate);
    if (d.graph.get() == graph && !d.running) refresh();
}

void Engine::endNoteAudition(std::uint64_t token)
{
    auto &d = *impl;
    const juce::ScopedLock lock(d.gate);
    if (token && token == d.auditionToken)
        d.endAudition();
}

void Engine::play() {
    auto& d = *impl;
    const juce::ScopedLock lock(d.gate);
    if (!d.graph || d.running || d.countIn.waiting()) return;
    d.endAudition();
    if (!d.looping && d.frame >= d.graph->length())
    {
        d.frame = d.graph->sampleRange(false).getStart();
        ++d.playheadRelocation;
    }
    d.resetProgramme();
    d.chase = true; d.running = true;
    d.followLoopRange();
    d.updateTouchClock();
}

void Engine::stop() {
    bool removeDelay=false;
    {
        const juce::ScopedLock lock(impl->gate);
        if(impl->capturingAudio() || impl->midiRecording) return;
        impl->endAudition();impl->endWritePass();
        if (impl->graph) { impl->graph->reset(); impl->graph->chaseParameters(impl->frame);removeDelay=impl->graph->hasPrintedDelay(); }
        if(impl->running){impl->truePeak.flush();impl->publishTruePeak();}
        impl->running = false; impl->updateTouchClock(); impl->chase = true;
    }
    if(removeDelay)
    {
        auto commit=impl->graph->prepareLatencyRefresh(true,true);
        const juce::ScopedLock lock(impl->gate);commit();
    }
}

void Engine::seek(double beat) {
    auto& d = *impl;
    const juce::ScopedLock lock(d.gate);
    if(d.capturingAudio() || d.midiRecording) return;
    d.endAudition();d.endWritePass();
    d.resetProgramme();
    if (d.graph) {
        d.frame = juce::jlimit<std::int64_t>(0, d.graph->length(), d.graph->beatToFrame(beat));
        ++d.playheadRelocation;
        d.followLoopRange();
        d.graph->reset(); d.graph->chaseParameters(d.frame); d.updateTouchClock(); d.chase = true;
    }
}

bool Engine::playing() const { const juce::ScopedLock lock(impl->gate); return impl->running; }
Engine::Playhead Engine::playhead() const
{
    const juce::ScopedLock lock(impl->gate);
    return {impl->graph ? impl->graph->frameToBeat(impl->frame) : 0., impl->playheadRelocation, impl->running};
}
double Engine::position() const { return playhead().beat; }
void Engine::setLoop(bool enabled) { const juce::ScopedLock lock(impl->gate); if(!impl->capturingAudio() && !impl->midiRecording){impl->looping=enabled;impl->followLoopRange();} }
void Engine::setMetronome(bool enabled) { const juce::ScopedLock lock(impl->gate); impl->metronome = enabled; }
float Engine::level(int track, int c) const {
    const juce::ScopedLock lock(impl->gate);
    return impl->graph ? impl->graph->level(track, c) : 0.f;
}

void Engine::setMonitorMode(MonitorMode mode) noexcept {impl->controlRoom.setMode(mode);}
MonitorMode Engine::monitorMode() const noexcept {return impl->controlRoom.mode();}
void Engine::setMonitorBand(MonitorBand band) noexcept { impl->controlRoom.setBand(band); }
MonitorBand Engine::monitorBand() const noexcept { return impl->controlRoom.band(); }
bool Engine::hasAudioInput() const noexcept
{
    const auto* device = impl->manager.getCurrentAudioDevice();
    return device && !device->getActiveInputChannels().isZero();
}
bool Engine::setAudioInputMonitorMode(AudioInputMonitorMode mode) noexcept
{
    if (mode != AudioInputMonitorMode::off && !hasAudioInput()) return false;
    impl->audioInputMonitor.store(mode, std::memory_order_relaxed);
    return true;
}
AudioInputMonitorMode Engine::audioInputMonitorMode() const noexcept
{
    return impl->audioInputMonitor.load(std::memory_order_relaxed);
}
void Engine::setMonitorDim(bool dim) noexcept {impl->controlRoom.setDim(dim);}
bool Engine::monitorDim() const noexcept {return impl->controlRoom.isDim();}
StereoFieldReading Engine::monitorField() const noexcept {return impl->controlRoom.field();}
void Engine::addMonitorSource(juce::AudioIODeviceCallback* cb){impl->manager.attach(cb);}
void Engine::removeMonitorSource(juce::AudioIODeviceCallback* cb){impl->manager.detach(cb);}

LoudnessMeter::Reading Engine::masterLoudness() const noexcept {return impl->loudness.read();}
void Engine::resetMasterLoudness() noexcept {const juce::ScopedLock lock(impl->gate);impl->resetProgramme();}
float Engine::maximumMasterTruePeak() const noexcept {return impl->heldTruePeak.load(std::memory_order_relaxed);}

bool Engine::readMasterSamples(MasterSamples& frame) noexcept { return impl->spectrum.read(frame); }

std::unique_ptr<Engine> Engine::makeOfflinePeer() const
{
    // Build a separate print graph for an editor reference. Rendering or closing the
    // reference cannot occupy the mixdown queue, change the transport or open a device.
    auto peer=std::make_unique<Engine>(false);
    for(const auto& descriptor:knownPlugins())peer->impl->known.addType(descriptor);
    return peer;
}
juce::Array<juce::PluginDescription> Engine::knownPlugins() const
{
    auto all=impl->known.getTypes();
    all.removeIf([](const auto& d){return d.pluginFormatName=="VST3" && juce::File::isAbsolutePath(d.fileOrIdentifier) && !juce::File(d.fileOrIdentifier).exists();});
    return all;
}

juce::Array<juce::PluginDescription> Engine::scanPlugins(const juce::FileSearchPath& extra, bool includeDefaults) {
    const auto dir = settingsDirectory();
    if (includeDefaults) dir.createDirectory();
    for (auto* format : impl->plugins.getFormats()) {
        if (format->getName() != "VST3") continue;
        auto paths = includeDefaults ? format->getDefaultLocationsToSearch() : juce::FileSearchPath{};
        paths.addPath(extra);
        paths.removeRedundantPaths();
        // A fresh scoped inventory also removes classes deleted from a still-installed shell bundle.
        // Preserve registrations outside the requested roots while ignoring absent installations.
        juce::KnownPluginList discovered;
        for(const auto& entry:impl->known.getBlacklistedFiles())discovered.addToBlacklist(entry);
        juce::PluginDirectoryScanner scanner(discovered,*format,paths,true,
            includeDefaults?dir.getChildFile("scan-in-progress.txt"):juce::File{});
        juce::String name;
        while(scanner.scanNextFile(false,name)){}
        for(const auto& entry:impl->known.getTypes())
        {
            if(entry.pluginFormatName!=format->getName() || !juce::File::isAbsolutePath(entry.fileOrIdentifier))continue;
            const juce::File file(entry.fileOrIdentifier);
            if(paths.isFileInPath(file,true) || !file.exists())impl->known.removeType(entry);
        }
        for(const auto& entry:discovered.getTypes())impl->known.addType(entry);
        for(const auto& entry:discovered.getBlacklistedFiles())impl->known.addToBlacklist(entry);
    }
    if (includeDefaults)
        if (auto xml = impl->known.createXml()) xml->writeTo(dir.getChildFile("plugins.xml"));
    return knownPlugins();
}

std::vector<ProjectDevice> Engine::projectDevices(const Session& session) const
{
    const auto catalog=knownPlugins();
    std::vector<ProjectDevice> rows;
    visitDeviceSlots(session,[&](int track,int index,const PluginSlot& slot,const juce::String& id){
        auto match=studio::projectDevices::resolve(slot,id,catalog);
        auto row=std::move(match.device);
        row.track=track;row.slot=index;
        if(track>=0){
            const auto& t=session.tracks[size_t(track)];
            row.trackId=t.id;row.baked=freeze::ownsSlot(t,index);
        }
        if(impl->graph)
            if(const auto* live=impl->graph->deviceStatus(row.trackId,index,slot.instanceId);live && live->identifier==id)
            {
                row.loaded=live->loaded;
                if(row.classId.isEmpty())row.classId=live->classId;
                if((row.availability==DeviceAvailability::native || (row.availability==DeviceAvailability::available && live->location==row.location)) &&
                    (live->availability==DeviceAvailability::failed || live->availability==DeviceAvailability::mismatch))
                {row.availability=live->availability;row.detail=live->detail;}
            }
        rows.push_back(std::move(row));
    });
    return rows;
}

juce::String Engine::retryProjectDevices(Session& session)
{
    // Capture only loaded and identity-matched slots. Unavailable/frozen slots retain their saved bytes.
    capturePluginState(session);
    auto result=setSession(session,true);
    capturePluginState(session);
    return result;
}

juce::Result Engine::rebindProjectDevice(Session& session,const juce::String& instanceId,const juce::PluginDescription& selected)
{
    using juce::Result;
    if(instanceId.isEmpty() || selected.pluginFormatName!="VST3")return Result::fail("Select a saved VST3 and a registered installation.");
    const auto catalog=knownPlugins();
    auto desc=std::find_if(catalog.begin(),catalog.end(),[&](const auto& item){return item.isDuplicateOf(selected) && item.name==selected.name && item.pluginFormatName=="VST3";});
    if(desc==catalog.end())return Result::fail("The chosen VST3 is no longer registered. Scan its folder again.");
    auto edited=session;
    capturePluginState(edited);
    PluginSlot* target=nullptr;int track=-1,index=0,occurrences=0;juce::String authoredId;
    visitDeviceSlots(edited,[&](int t,int slot,PluginSlot& p,const juce::String& id){
        if(p.instanceId==instanceId){++occurrences;target=&p;track=t;index=slot;authoredId=id;}
    });
    if(occurrences!=1 || !authoredId.startsWith("VST3-"))return Result::fail("Select one authored external device instance.");
    auto match=studio::projectDevices::resolve(*target,authoredId,{*desc});
    if(!match.candidate)return Result::fail(studio::projectDevices::diagnostic(match.device));
    juce::String problem;
    auto probe=impl->plugins.createPluginInstance(*desc,impl->rate,impl->block,problem);
    if(!probe)return Result::fail("Could not open the chosen VST3. "+problem);
    if(auto verified=studio::projectDevices::verifyInstance(*probe,*target,match);verified.failed())return verified;
    if(match.device.classId.isEmpty())return Result::fail("The chosen device could not confirm its component class.");
    target->classId=match.device.classId;target->deviceName=match.device.name;target->manufacturer=match.device.manufacturer;
    target->preferredIdentifier=desc->createIdentifierString();
    probe.reset();
    if(track<0 || !freeze::ownsSlot(edited.tracks[size_t(track)],index))
    {
        problem=installSession(edited,true,false,instanceId);
        if(problem.isNotEmpty())return Result::fail(problem);
    }
    session=std::move(edited);
    return Result::ok();
}

juce::Result Engine::capturePreset(int track,int slot,const juce::String& id,juce::MemoryBlock& data)
{
    const juce::ScopedLock lock(impl->gate);
    if(auto* proc=impl->graph?impl->graph->processor(track,slot):nullptr)return presets::capture(*proc,id,data);
    return juce::Result::fail("The selected device is unavailable.");
}
juce::Result Engine::applyPreset(int track,int slot,const juce::String& id,const juce::MemoryBlock& data)
{
    const juce::ScopedLock lock(impl->gate);
    if(auto* proc=impl->graph?impl->graph->processor(track,slot):nullptr)
    {
        auto* watch=impl->watch.get();
        if(!watch || watch->trackIndex!=track || watch->slotIndex!=slot)return presets::apply(*proc,id,data);
        impl->endWritePass();
        watch->ignore.store(true,std::memory_order_release);
        juce::ScopeGuard restore{[&]{watch->ignore.store(false,std::memory_order_release);}};
        return presets::apply(*proc,id,data);
    }
    return juce::Result::fail("The selected device is unavailable.");
}

bool Engine::acceptsSidechain(int track, int slot) const {
    auto* p=impl->graph ? impl->graph->processor(track,slot) : nullptr;
    return slot!=-1 && p && p->getBusCount(true)>1;
}
bool Engine::builtinControls(int track, int slot, std::array<float, 8>& values) const {
    auto* processor = impl->graph ? impl->graph->processor(track, slot) : nullptr;
    auto* builtin = dynamic_cast<devices::Processor*>(processor);
    if (!builtin) return false;
    const auto count = std::min(values.size(), devices::parametersFor(builtin->kind).size());
    for (size_t i = 0; i < count; ++i) values[i] = builtin->value(i);
    return true;
}

std::unique_ptr<juce::AudioProcessorEditor> Engine::createEditor(int track, int slot) {
    auto* processor = impl->graph ? impl->graph->processor(track, slot) : nullptr;
    if (!processor || processor->getActiveEditor()) return {};
    if (auto* editor = processor->createEditorIfNeeded()) return std::unique_ptr<juce::AudioProcessorEditor>(editor);
    return std::make_unique<juce::GenericAudioProcessorEditor>(*processor);
}

namespace {
constexpr int exportBlock = 512;
struct ExportFormat
{
    int rate, bits;
    double tailSeconds;
    std::unordered_map<juce::String,juce::String> cues;
};

void holdCurve(std::vector<Point> &points, double end, std::optional<float> initial,bool holdInitial=false)
{
    std::stable_sort(points.begin(), points.end(),
                     [](const auto &a, const auto &b) { return a.beat < b.beat; });
    auto next = std::upper_bound(points.begin(), points.end(), end,
                                 [](double beat, const Point &p) { return beat < p.beat; });
    if (next == points.end())
        return;
    if (next!=points.begin() && (next-1)->beat==end)
    {
        points.erase(next,points.end());return;
    }
    Point seed{0.,initial.value_or(points.front().value),holdInitial?Interpolation::hold:Interpolation::linear};
    auto& left=next==points.begin()?seed:*(next-1);
    auto cut=automation::split(left,*next,end);
    cut.interpolation=Interpolation::linear;
    points.erase(next,points.end());points.push_back(cut);

}

std::unique_ptr<RenderGraph> makeExportGraph(const Session &source, bool loop, int track, bool masterFeed,
                                             juce::AudioFormatManager &files,
                                             juce::AudioPluginFormatManager &plugins,
                                             const juce::KnownPluginList &known,const elasticAudio::Snapshot* staged=nullptr)
{
    auto build = [&](const Session &session, std::optional<double> midiCutoff = {}) {
        return std::make_unique<RenderGraph>(session, files, plugins, known, source.renderRate, exportBlock,
                                             true, track, masterFeed, staged, -1, nullptr, nullptr, midiCutoff);
    };
    if (source.exportTailSeconds == 0)
        return build(source);
    Session trimmed = source;
    const auto end = timeline::bounds(source, loop).getEnd();
    auto holdLanes = [&](auto &lanes) {
        for (auto &lane : lanes)
            holdCurve(lane.points, end, lane.initialValue,lane.discrete);
    };
    for (auto &channel : trimmed.tracks)
    {
        if (channel.type != "midi")
        {
            auto& clips = channel.clips;
            clips.erase(std::remove_if(clips.begin(), clips.end(), [end](const Clip& clip) { return clip.beat >= end; }),
                        clips.end());
            for (auto& clip : clips)
                clip.length = std::min(clip.length, end - clip.beat);
        }
        holdCurve(channel.automation, end, std::nullopt);
        holdCurve(channel.panAutomation, end, automation::panToUnit(channel.pan));
        holdLanes(channel.parameterLanes);
        for (auto &send : channel.sends)
        {
            holdCurve(send.automation, end, send.gain);
            holdCurve(send.balanceAutomation, end, automation::panToUnit(send.balance));
        }
    }
    holdLanes(trimmed.masterParameterLanes);
    auto graph=build(trimmed, end);
    graph->cropFrozenSources(source,end);
    return graph;
}

juce::String validateExport(const Session &s, int track, bool masterFeed)
{
    if(auto valid=validateConductor(s);valid.failed())return valid.getErrorMessage();
    if (masterFeed && track != -1 && (!juce::isPositiveAndBelow(track, (int)s.tracks.size()) ||
                       s.tracks[(size_t)track].outputId.isNotEmpty()))
        return "Select a channel that directly feeds Master.";
    if (!std::isfinite(s.exportTailSeconds) || s.exportTailSeconds < 0 || s.exportTailSeconds > 120)
        return "WAV tail must be between 0 and 120 seconds.";
    if (track < -1 || track >= (int)s.tracks.size())
        return "The selected track does not exist.";
    if (s.renderRate != 44100 && s.renderRate != 48000 && s.renderRate != 88200 && s.renderRate != 96000)
        return "Select a supported WAV export sample rate.";
    if (s.renderBits != 16 && s.renderBits != 24 && s.renderBits != 32)
        return "Select a supported WAV export bit depth.";
    return {};
}

juce::String writeExport(RenderGraph &graph, const juce::File &destination, bool useLoopRange,
                         ExportFormat format, const std::atomic<bool> *alive = nullptr,
                         StemBatch *batch = nullptr, const juce::File &preMaster = {},
                         const std::atomic<bool>* requestActive = nullptr)
{
    if (graph.errors.isNotEmpty())
        return graph.errors;
    auto result = destination.getParentDirectory().createDirectory();
    if (result.failed())
        return result.getErrorMessage();
    const auto range = graph.sampleRange(useLoopRange);
    const int bytesPerFrame = 2 * (format.bits / 8);
    const auto tailFrames = std::int64_t(std::llround(format.tailSeconds * format.rate));
    std::int64_t headerBudget = 8192;
    for (const auto& entry : format.cues) headerBudget += 40 + entry.second.getNumBytesAsUTF8();
    if (range.getLength() + tailFrames > (0xffffffffLL - headerBudget) / bytesPerFrame)
        return "This render exceeds the 4 GB WAV file limit.";
    juce::TemporaryFile pending(destination);
    auto writer = openWav(pending.getFile(), format.rate, 2, format.bits,format.cues);
    if (!writer)
        return "Cannot create WAV in " + destination.getParentDirectory().getFullPathName();
    std::unique_ptr<juce::AudioFormatWriter> before;
    std::int64_t preFrames = 0, preStart = 0, preEnd = 0;
    juce::String preWriteError;
    if (preMaster != juce::File{})
    {
        const auto plan = graph.latencyReport();
        if (!plan || plan->channels.empty())
            return "Could not align the master comparison.";
        const auto delay = plan->channels.back().input;
        preStart = range.getStart() + delay;
        preEnd = range.getEnd() + delay + tailFrames;
        before = openWav(preMaster, format.rate, 2, format.bits, format.cues);
        if (!before)
            return "Cannot create the pre-master comparison WAV.";
        graph.setPreMasterSink([&](std::int64_t frame, const juce::AudioBuffer<float> &audio) {
            const auto first = std::max(frame, preStart);
            const auto end = std::min(frame + audio.getNumSamples(), preEnd);
            if (first >= end || preWriteError.isNotEmpty())
                return;
            const auto offset = int(first - frame);
            const auto count = int(end - first);
            if (!renderIntegrity::hasFiniteSamples(audio, offset, count))
            {
                preWriteError = "The pre-master comparison contains non-finite audio. Check the source audio and effects.";
                return;
            }
            if (!before->writeFromAudioSampleBuffer(audio, offset, count))
            {
                preWriteError = "Writing the pre-master comparison WAV failed. Check free disk space.";
                return;
            }
            preFrames += count;
        });
    }
    MasterFeedWriters feeds;
    if (batch)
    {
        if (auto issue = feeds.open(*batch, format.rate, format.bits, exportBlock); issue.isNotEmpty())
            return issue;
        graph.setMasterFeedSink([&feeds](int i, const juce::AudioBuffer<float> &audio, bool audible) {
            feeds.append(i, audio, audible);
        });
    }
    juce::ScopeGuard disconnect{[&] {
        if (batch)
            graph.setMasterFeedSink({});
        if (before)
            graph.setPreMasterSink({});
    }};
    float preMasterPeak = 0;
    juce::ScopedNoDenormals noDenormals;
    juce::AudioBuffer<float> buf(2, exportBlock);
    const auto delay = graph.latency();
    const auto writeStart = range.getStart() + delay, writeEnd = range.getEnd() + delay + tailFrames;
    const auto renderEnd = graph.length() + delay + tailFrames;
    // Start at the project origin to reconstruct note, automation, delay and plug-in state. Keep the
    // full bounce's block boundaries even on the final partially written block of a shorter range.
    for (std::int64_t frame = 0; frame < writeEnd;)
    {
        if ((alive && !alive->load()) || (requestActive && !requestActive->load(std::memory_order_relaxed)))
            return "Export canceled.";
        const auto n = (int)std::min<std::int64_t>(exportBlock, renderEnd - frame);
        juce::AudioBuffer<float> view(buf.getArrayOfWritePointers(), 2, n);
        const auto first = std::max(frame, writeStart), end = std::min(frame + n, writeEnd);
        const auto count = int(std::max<std::int64_t>(0, end - first));
        const int offset = count ? int(first - frame) : 0;
        if (batch)
            feeds.region(offset, count);
        graph.render(view, frame, n, true, nullptr, frame == 0);
        if (graph.latencyNeedsRefresh())
            return "A plug-in changed its reported latency while rendering. Use a fixed latency and export again.";
        if (preWriteError.isNotEmpty())
            return preWriteError;
        if (batch && count)
        {
            if (feeds.error().isNotEmpty())
                return feeds.error();
            preMasterPeak = std::max(preMasterPeak, view.getMagnitude(offset, count));
        }
        if (count > 0)
        {
            if (!renderIntegrity::hasFiniteSamples(view, offset, count))
                return "The render contains non-finite audio. Check the source audio and effects.";
            if (!writer->writeFromAudioSampleBuffer(view, offset, count))
                return "Writing the WAV failed. Check free disk space.";
        }
        frame += n;
    }
    if (batch)
        if (auto issue = feeds.finish(*batch, writeEnd - writeStart, preMasterPeak); issue.isNotEmpty())
            return issue;
    if (before && (preFrames != writeEnd - writeStart || !before->flush()))
        return "Could not finish the aligned pre-master comparison WAV.";
    if (requestActive && !requestActive->load(std::memory_order_relaxed))
        return "Export canceled.";
    if (!writer->flush())
        return "Could not flush the WAV to disk.";
    writer.reset();
    return pending.overwriteTargetFileWithTemporary() ? juce::String()
                                                      : "Could not replace the destination WAV.";
}

struct MasterComparison
{
    juce::File destination, staging;
    ~MasterComparison()
    {
        if (staging != juce::File{})
            staging.deleteRecursively();
    }
    juce::Result begin(const juce::File& target)
    {
        if (target == juce::File{} || target.exists() || target.isSymbolicLink())
            return juce::Result::fail("Choose a new folder for the master comparison.");
        if (auto r = target.getParentDirectory().createDirectory(); r.failed())
            return r;
        auto candidate = target.getSiblingFile(".pending-master-comparison-" + juce::Uuid().toString());
        if (auto r = candidate.createDirectory(); r.failed())
            return r;
        destination = target;
        staging = std::move(candidate);
        return juce::Result::ok();
    }
    juce::File before() const { return staging.getChildFile("Pre-master.wav"); }
    juce::File after() const { return staging.getChildFile("Master.wav"); }
    juce::String publish()
    {
        if (!publishNewFile(staging, destination))
            return "Could not publish the master comparison at the new path.";
        staging = juce::File{};
        return {};
    }
};
} // namespace

juce::Result Engine::renderLatencyReport(const Session& s,LatencySnapshot& snapshot)
{
    if(auto r=validateConductor(s);r.failed())return r;
    std::vector<int> order;
    if(auto r=channelRenderOrder(s,order);r.failed())return r;
    auto graph=makeExportGraph(s,false,-1,false,impl->files,impl->plugins,impl->known);
    if(graph->errors.isNotEmpty())return juce::Result::fail(graph->errors);
    snapshot=graph->latencyReport();
    return snapshot ? juce::Result::ok() : juce::Result::fail("No compensation plan was prepared.");
}

juce::String Engine::exportAudio(const Session &s, const juce::File &destination, int track, bool useLoopRange,
                                 bool masterFeed)
{
    if (auto error = validateExport(s, track, masterFeed); error.isNotEmpty())
        return error;
    const ExportFormat format{s.renderRate, s.renderBits, s.exportTailSeconds,sectionPrint::waveCues(s,useLoopRange)};
    auto graph = makeExportGraph(s, useLoopRange, track, masterFeed, impl->files, impl->plugins, impl->known);
    return writeExport(*graph, destination, useLoopRange, format);
}

void Engine::exportAsync(Session s, juce::File destination, int track, std::function<void(juce::String)> done,
                         bool useLoopRange, bool masterFeed, std::shared_ptr<const std::atomic<bool>> requestActive)
{
    startExport(std::move(s), destination, track, std::move(done), useLoopRange, masterFeed, {}, {}, {},
                std::move(requestActive));
}

juce::String Engine::exportDelivery(Session s, const juce::File& destination, bool loop,
                                   const masterDelivery::Settings& settings, masterDelivery::Receipt& receipt)
{
    if (destination == juce::File{} || destination.exists() || destination.isSymbolicLink())
        return "Choose a new file for the delivery master.";
    juce::TemporaryFile raw(destination, juce::TemporaryFile::useHiddenFile);
    auto metadata = sectionPrint::waveCues(s, loop);
    s.renderBits = 32;
    if (auto issue = exportAudio(s, raw.getFile(), -1, loop); issue.isNotEmpty())
        return issue;
    return masterDelivery::write(raw.getFile(), destination, settings, metadata, receipt).getErrorMessage();
}

void Engine::exportDeliveryAsync(Session s, const juce::File& destination, bool loop,
                                 const masterDelivery::Settings& settings,
                                 std::function<void(juce::String, const masterDelivery::Receipt&)> done)
{
    if (destination == juce::File{} || destination.exists() || destination.isSymbolicLink())
    {
        if (done) done("Choose a new file for the delivery master.", {});
        return;
    }
    auto raw = std::make_shared<juce::TemporaryFile>(destination, juce::TemporaryFile::useHiddenFile);
    auto receipt = std::make_shared<masterDelivery::Receipt>();
    auto metadata = sectionPrint::waveCues(s, loop);
    s.renderBits = 32;
    startExport(std::move(s), raw->getFile(), -1,
                [raw, receipt, done = std::move(done)](juce::String error) {
                    if (done) done(error, *receipt);
                }, loop, false, {},
                [destination, settings, metadata = std::move(metadata), receipt](const auto& file, const auto& alive) {
                    return masterDelivery::write(file, destination, settings, metadata, *receipt,
                                                 [&] { return !alive.load(); }).getErrorMessage();
                });
}

juce::String Engine::exportMasterVariants(Session s, const juce::File &destination, bool loop,
                                          const std::vector<masterDelivery::Variant> &profiles,
                                          masterDelivery::BatchReceipt &receipt)
{
    using namespace juce;
    if (auto result = masterDelivery::validateVariants(profiles); result.failed()) return result.getErrorMessage();
    if (destination == File{} || destination.exists() || destination.isSymbolicLink())
        return "Choose a new folder for the master variants.";
    if (auto result = destination.getParentDirectory().createDirectory(); result.failed()) return result.getErrorMessage();
    TemporaryFile raw(destination.getSiblingFile("Variant source.wav"), TemporaryFile::useHiddenFile);
    const auto metadata = sectionPrint::waveCues(s, loop);
    s.renderBits = 32;
    if (auto issue = exportAudio(s, raw.getFile(), -1, loop); issue.isNotEmpty()) return issue;
    return masterDelivery::writeVariants(raw.getFile(), destination, profiles, metadata, receipt).getErrorMessage();
}

void Engine::exportMasterVariantsAsync(Session s, const juce::File &destination, bool loop,
                                       std::vector<masterDelivery::Variant> profiles,
                                       std::function<void(juce::String, const masterDelivery::BatchReceipt &)> done)
{
    using namespace juce;
    auto problem = masterDelivery::validateVariants(profiles);
    if (problem.wasOk())
        problem = destination == File{} || destination.exists() || destination.isSymbolicLink()
                      ? Result::fail("Choose a new folder for the master variants.")
                      : destination.getParentDirectory().createDirectory();
    if (problem.failed())
    {
        if (done) done(problem.getErrorMessage(), {});
        return;
    }
    auto raw = std::make_shared<TemporaryFile>(destination.getSiblingFile("Variant source.wav"), TemporaryFile::useHiddenFile);
    auto receipt = std::make_shared<masterDelivery::BatchReceipt>();
    auto metadata = sectionPrint::waveCues(s, loop);
    s.renderBits = 32;
    startExport(std::move(s), raw->getFile(), -1,
                [raw, receipt, done = std::move(done)](String error) { if (done) done(error, *receipt); },
                loop, false, {},
                [destination, profiles = std::move(profiles), metadata = std::move(metadata), receipt]
                (const auto &file, const auto &alive) {
                    return masterDelivery::writeVariants(file, destination, profiles, metadata, *receipt,
                                                         [&] { return !alive.load(); }).getErrorMessage();
                });
}

juce::String Engine::exportMasterFeeds(const Session &s, StemBatch &batch, bool loop)
{
    if (auto issue = validateExport(s, -1, false); issue.isNotEmpty())
        return issue;
    auto graph = makeExportGraph(s, loop, -1, true, impl->files, impl->plugins, impl->known);
    return writeExport(*graph, batch.reference(), loop, {s.renderRate, s.renderBits, s.exportTailSeconds,sectionPrint::waveCues(s,loop)},
                       nullptr, &batch);
}

void Engine::exportStemAsync(Session s, std::shared_ptr<StemBatch> batch, int index, bool loop,
                             std::function<void(juce::String)> done)
{
    const bool masterFeeds = batch->isMasterSet();
    const auto file = masterFeeds ? batch->reference() : batch->wav(index);
    const auto track = masterFeeds ? -1 : batch->track(index);
    ExportFinish finish;
    if (masterFeeds || index + 1 == batch->size())
        finish = [batch](const auto&, const auto& alive) {
            return batch->publish([&] { return !alive.load(std::memory_order_relaxed); }).getErrorMessage();
        };
    startExport(std::move(s), file, track, std::move(done), loop, masterFeeds,
                masterFeeds ? batch : nullptr, std::move(finish));
}

juce::String Engine::exportMasterComparison(Session s, const juce::File& directory, bool loop)
{
    s.renderBits = 32;
    if (auto error = validateExport(s, -1, false); error.isNotEmpty())
        return error;
    MasterComparison pair;
    if (auto r = pair.begin(directory); r.failed())
        return r.getErrorMessage();
    auto graph = makeExportGraph(s, loop, -1, false, impl->files, impl->plugins, impl->known);
    const ExportFormat format{s.renderRate, s.renderBits, s.exportTailSeconds, sectionPrint::waveCues(s, loop)};
    if (auto error = writeExport(*graph, pair.after(), loop, format, nullptr, nullptr, pair.before());
        error.isNotEmpty())
        return error;
    return pair.publish();
}

void Engine::exportMasterComparisonAsync(Session s, const juce::File& directory, bool loop,
                                          std::function<void(juce::String)> done)
{
    auto pair = std::make_shared<MasterComparison>();
    if (auto r = pair->begin(directory); r.failed())
    {
        juce::MessageManager::callAsync([done = std::move(done), error = r.getErrorMessage()] {
            if (done)
                done(error);
        });
        return;
    }
    s.renderBits = 32;
    startExport(std::move(s), pair->after(), -1, std::move(done), loop, false, {},
                [pair](const auto &, const auto &alive) {
                    return alive.load() ? pair->publish() : juce::String("Export canceled.");
                }, pair->before());
}

void Engine::startExport(Session s, juce::File destination, int track, std::function<void(juce::String)> done,
                         bool useLoopRange, bool masterFeed, std::shared_ptr<StemBatch> simultaneous,
                         ExportFinish finish, juce::File preMaster, std::shared_ptr<const std::atomic<bool>> requestActive)
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    auto *d = impl.get();
    const auto error = requestActive && !requestActive->load(std::memory_order_relaxed) ? juce::String("Export canceled.")
                     : d->exportingGraph ? juce::String("An export is already in progress.")
                                         : validateExport(s, track, masterFeed);
    if (error.isNotEmpty())
    {
        juce::MessageManager::callAsync([alive = d->exportAlive, done = std::move(done), error] {
            if (alive->load() && done)
                done(error);
        });
        return;
    }
    const ExportFormat format{s.renderRate, s.renderBits, s.exportTailSeconds,sectionPrint::waveCues(s,useLoopRange)};
    d->exportingGraph = makeExportGraph(s, useLoopRange, track, masterFeed, d->files, d->plugins, d->known,d->stagedElastic.get());
    d->stagedElastic.reset();
    if (!d->exporter)
        d->exporter = std::make_unique<juce::ThreadPool>(1);
    auto complete = engineCompletion([d, alive = d->exportAlive, done = std::move(done)](juce::String result) {
        if (!alive->load())
            return;
        d->exportingGraph.reset();
        if (done)
            done(std::move(result));
    });
    d->exporter->addJob([d, destination, useLoopRange, format, simultaneous, preMaster, alive = d->exportAlive,
                         requestActive = std::move(requestActive),
                         complete = std::move(complete), finish = std::move(finish)] {
        auto result =
            writeExport(*d->exportingGraph, destination, useLoopRange, format, alive.get(), simultaneous.get(), preMaster,
                        requestActive.get());
        if (result.isEmpty() && finish)
            result = finish(destination, *alive);
        complete(std::move(result));
    });
}

juce::String Engine::beginMidiRecording(bool countIn) {
    auto& d = *impl;
    if (!d.manager.getCurrentAudioDevice()) return "Select an audio output device before recording MIDI.";
    MidiPerformance ready;
    ready.notes.reserve(65536);
    ready.controls.reserve(262144);
    std::vector<int> next;
    next.reserve(ready.notes.capacity());
    const juce::ScopedLock lock(d.gate);
    if (!d.graph) return "Open a project before recording MIDI.";
    if (d.capturingAudio() || d.midiRecording) return "Recording is already in progress.";
    d.endAudition();
    std::swap(d.take,ready);
    d.nextHeld.swap(next);
    for(auto& channel:d.activeNotes)channel.fill({});
    d.recordingProblem = Impl::RecordingProblem::none;
    d.midiStartBeat = d.graph->frameToBeat(d.frame);
    d.resetProgramme();
    d.receiptProblem.clear();
    d.midiRecording = true; d.startCapture(countIn, d.midiStartBeat); d.chase = true;
    return {};
}

juce::String Engine::beginMidiCycleRecording(const Session& session, const juce::String& id,
                                             const juce::File& file, bool countIn)
{
    auto& d = *impl;
    if (d.cyclesFinishing.load() >= 4)
        return "Four MIDI captures are being finalized. Their source recordings are retained.";
    const auto track =
        std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) { return t.id == id; });
    if (track == session.tracks.end() || track->type != "midi" || track->freeze)
        return "Select an available MIDI track.";
    if (!d.manager.getCurrentAudioDevice())
        return "Select an audio output device before recording MIDI.";
    auto recorder = std::make_shared<MidiCycleRecorder>(session, id, file);
    if (auto r = recorder->reserveFiles(); r.failed())
        return r.getErrorMessage();
    {
        const juce::ScopedLock lock(d.gate);
        if (!d.graph || !d.looping || !session.loopEnabled)
            return "Enable a loop before recording MIDI passes.";
        if (d.midiRecording || d.capturingAudio())
            return "Recording is already in progress.";
        const auto loop = d.graph->sampleRange(true);
        const auto beats = d.graph->beatRange(true);
        const bool relocate = !loop.contains(d.frame);
        if (relocate)
        {
            d.frame = loop.getStart();
            d.graph->reset();
        }
        const double start = d.frame == loop.getStart() ? beats.getStart() : d.graph->frameToBeat(d.frame);
        recorder->setClock(d.rate, d.frame, loop.getStart(), loop.getEnd(), start, beats.getStart(),
                           beats.getEnd());
        d.endAudition();
        d.resetProgramme();
        d.receiptProblem.clear();
        d.graph->setMidiCycleMonitor(id);
        d.recordingProblem = Impl::RecordingProblem::none;
        d.cycleMidi = recorder;
        d.midiRecording = true;
        d.chase = d.chase || !d.running || relocate;
        d.startCapture(countIn, start);
        d.updateTouchClock();
    }
    if (auto r = recorder->openJournal(); r.failed())
    {
        const juce::ScopedLock lock(d.gate);
        d.cycleMidi.reset();
        d.countIn = {};
        d.midiRecording = d.running = false;
        d.graph->setMidiCycleMonitor({});
        d.graph->reset();
        d.chase = true;
        d.updateTouchClock();
        return r.getErrorMessage();
    }
    return {};
}
juce::Result Engine::finishMidiCycleRecording(MidiCycleCapture& capture)
{
    auto& d = *impl;
    bool discardEmpty = false;
    auto recorder = d.detachCycle(discardEmpty);
    if (!recorder)
        return juce::Result::fail("No MIDI cycle recording is active.");
    auto r = recorder->finish(capture, discardEmpty);
    {
        const juce::ScopedLock lock(d.gate);
        d.receiptProblem = r.failed() ? r.getErrorMessage() : capture.warning;
    }
    return r;
}
void Engine::finishMidiCycleRecordingAsync(std::function<void(juce::Result, MidiCycleCapture)> done)
{
    auto* d = impl.get();
    bool discardEmpty = false;
    auto recorder = d->detachCycle(discardEmpty);
    auto alive = d->exportAlive;
    if (!recorder)
    {
        juce::MessageManager::callAsync(
            [alive, done = std::move(done)]
            {
                if (alive->load() && done)
                    done(juce::Result::fail("No MIDI cycle recording is active."), {});
            });
        return;
    }
    if (!d->cycleFinalizers)
        d->cycleFinalizers = std::make_unique<juce::ThreadPool>(1);
    ++d->cyclesFinishing;
    d->cycleFinalizers->addJob(
        [d, alive, recorder = std::move(recorder), done = std::move(done), discardEmpty]() mutable
        {
            MidiCycleCapture captured;
            juce::Result status = juce::Result::ok();
            try
            {
                status = recorder->finish(captured, discardEmpty);
            }
            catch (const std::exception& e)
            {
                status = juce::Result::fail("MIDI cycle finalization: " + juce::String(e.what()));
            }
            recorder.reset(); // Also release the capture's recovery lock before callback.
            if (alive->load() && done)
                juce::MessageManager::callAsync(
                    [alive, status, captured = std::move(captured), done = std::move(done)]() mutable
                    {
                        if (alive->load())
                            done(status, std::move(captured));
                    });
            --d->cyclesFinishing;
            d->cycleDrained.signal();
        });
}
std::int64_t Engine::midiCyclePass() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->cycleMidi && !impl->countIn.waiting() ? impl->cycleMidi->currentPass() : 0;
}
bool Engine::recordCountInActive() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->countIn.waiting();
}

void Engine::sendMidiInput(const juce::MidiMessage &message)
{
    if (message.getChannel() < 1 || message.getRawDataSize() > 3)
        return;
    auto stamped = message;
    if (stamped.getTimeStamp() <= 0)
        stamped.setTimeStamp(juce::Time::getMillisecondCounterHiRes() * .001);
    impl->collector.addMessageToQueue(stamped);
}

std::bitset<128> Engine::liveMidiKeys(int channel) const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->liveKeyboard.litKeys(channel);
}

MidiPerformance Engine::endMidiPerformance()
{
    auto &d = *impl;
    const juce::ScopedLock lock(d.gate);
    if (!d.midiRecording || !d.graph || d.cycleMidi)
        return {};
    d.take.startBeat = d.midiStartBeat;
    d.take.length = std::max(0., d.graph->frameToBeat(d.frame) - d.midiStartBeat);
    for (auto &channel : d.activeNotes)
        for (auto &key : channel)
            while (key.first >= 0)
                d.finishNote(key, d.take.length, 0);
    d.endWritePass();
    d.midiRecording = d.running = false;
    d.countIn = {};
    d.chase = true;
    d.graph->reset();
    d.graph->chaseParameters(d.frame);
    d.updateTouchClock();
    return std::move(d.take);
}

std::vector<Note> Engine::endMidiRecording()
{
    return endMidiPerformance().notes;
}

juce::String Engine::beginRecording(const juce::File& file, RecordingOptions options)
{
    return beginAudioCaptures({{{}, file, options.audioInput}}, options);
}

juce::String Engine::beginAudioCaptures(std::vector<AudioCaptureTarget> targets, RecordingOptions options)
{
    using namespace juce;
    auto& d = *impl;
    if (targets.empty()) return "Arm an audio track before recording.";
    if (d.capturingAudio() || d.midiRecording) return "Recording is already in progress.";
    const bool ranged = options.cycle || options.punch;
    if (options.punch && (!d.graph || d.graph->sampleRange(true).isEmpty()))
        return "Set Loop In and Out to the part you want to punch in.";
    if (!options.punch && options.cycle && (!d.graph || !d.looping)) return "Turn on Loop to record successive takes.";

    std::set<File> destinations;
    for (const auto& target : targets)
    {
        if (!target.audioInput.valid()) return "Choose a valid mono input or stereo pair.";
        const auto freePath = [&](const File& path)
        {
            return path != File{} && !path.exists() && !path.isSymbolicLink() && destinations.insert(path).second;
        };
        if (!freePath(target.file) || (ranged && !freePath(captureReceipt(target.file))))
            return "Choose a distinct new WAV for each armed track.";
    }

    auto* device = d.manager.getCurrentAudioDevice();
    if (!device) return "Select an audio device before recording.";
    const bool allAutomatic = std::all_of(targets.begin(), targets.end(), [](const auto& target) {
        return target.audioInput.automatic();
    });
    if (allAutomatic && device->getActiveInputChannels().isZero())
    {
        auto setup = d.manager.getAudioDeviceSetup();
        const auto previous = setup;
        if (setup.inputDeviceName.isEmpty())
        {
            auto* type = d.manager.getCurrentDeviceTypeObject();
            if (!type) return "An audio input device is required.";
            type->scanForDevices();
            const auto names = type->getDeviceNames(true);
            if (names.isEmpty()) return "No input device is available.";
            setup.inputDeviceName = names[jlimit(0, names.size() - 1, type->getDefaultDeviceIndex(true))];
        }
        setup.useDefaultInputChannels = false;
        setup.inputChannels.setBit(0);
        if (const auto error = d.manager.setAudioDeviceSetup(setup, true); error.isNotEmpty())
        {
            d.manager.setAudioDeviceSetup(previous, false);
            return error;
        }
        device = d.manager.getCurrentAudioDevice();
        if (!device) return "Select an audio device before recording.";
    }

    std::uint64_t generation = 0;
    double rate = 0.;
    std::int64_t deviceLatency = 0;
    BigInteger active;
    {
        const ScopedLock lock(d.gate);
        if (device != d.manager.getCurrentAudioDevice()) return "The interface changed while preparing the recording.";
        generation = d.deviceGeneration;
        rate = device->getCurrentSampleRate();
        active = device->getActiveInputChannels();
        deviceLatency = std::int64_t(jmax(0, device->getInputLatencyInSamples())) + jmax(0, device->getOutputLatencyInSamples());
    }
    if (!std::isfinite(rate) || rate <= 0. || rate > INT_MAX / 4)
        return "The input device has no supported recording clock.";

    for (const auto& target : targets)
    {
        const auto route = target.audioInput;
        if (!route.automatic() && (!active[route.left] || (route.stereo() && !active[route.right])))
            return route.label() + " is unavailable for " + target.file.getFileNameWithoutExtension() +
                ". Enable the saved channels in Audio and MIDI settings or change the track input.";
    }
    if (active.isZero()) return "Enable an input channel in Audio and MIDI settings.";
    if (!d.disk.isThreadRunning() && !d.disk.startThread()) return "Could not start the recording writer.";

    std::vector<Impl::CaptureWriter> prepared;
    std::vector<File> reserved;
    prepared.reserve(targets.size());
    reserved.reserve(targets.size() * (ranged ? 2 : 1));
    ScopeGuard rollback{[&] {
        prepared.clear();
        for (const auto& path : reserved) path.deleteFile();
    }};
    const auto reserve = [&](const File& file)
    {
        TemporaryFile reservation(file);
        if (reservation.getFile().create().failed() || !publishNewFile(reservation.getFile(), file)) return false;
        reserved.push_back(file);
        return true;
    };
    for (auto& target : targets)
    {
        if (auto result = target.file.getParentDirectory().createDirectory(); result.failed())
            return result.getErrorMessage();
        if (!reserve(target.file) || (ranged && !reserve(captureReceipt(target.file))))
            return "Could not reserve " + target.file.getFileName() + ". Choose a new filename.";
        const int channels = target.audioInput.automatic() ? jmin(2, active.countNumberOfSetBits()) :
            (target.audioInput.stereo() ? 2 : 1);
        auto wav = openWav(target.file, rate, channels);
        if (!wav) return "Could not create " + target.file.getFileName() + ".";
        auto writer = std::make_unique<AudioFormatWriter::ThreadedWriter>(wav.release(), d.disk, int(rate * 4.));
        writer->setFlushInterval(int(rate));
        prepared.push_back({std::move(target), channels, std::move(writer)});
    }

    {
        const ScopedLock lock(d.gate);
        if (generation != d.deviceGeneration || d.capturingAudio() || d.midiRecording ||
            (ranged && !d.graph) || (!options.punch && options.cycle && !d.looping))
            return "Recording setup changed while preparing the armed tracks. Try again.";
        d.endAudition();
        d.capture = {};
        d.receiptProblem.clear();
        d.capture.sampleRate = rate;
        d.capture.samplesPerBeat = d.graph ? d.graph->samplesPerBeat() : rate * .5;
        d.capture.cycle = ranged;
        d.capture.punch = options.punch;
        if (d.capture.cycle)
        {
            const auto range = d.graph->sampleRange(true);
            d.capture.loopIn = range.getStart();
            d.capture.loopOut = range.getEnd();
            if (options.punch && d.frame >= range.getStart())
            {
                d.endWritePass();
                const auto& map = d.graph->conductor();
                const int bar = map.barAt(d.graph->beatRange(true).getStart());
                d.frame = d.graph->beatToFrame(map.barStart(std::max(0, bar - 1)));
                d.graph->reset();
            }
            else if (!options.punch && !range.contains(d.frame))
            {
                d.endWritePass();
                d.frame = range.getStart();
                d.graph->reset();
            }
        }
        d.capture.startFrame = options.punch ? d.capture.loopIn : d.frame;
        if (d.graph)
        {
            d.capture.startBeat = d.graph->frameToBeat(d.capture.startFrame);
            d.capture.loopStartBeat = d.capture.cycle ? d.graph->beatRange(true).getStart() : 0.;
            if (d.capture.cycle && d.capture.startFrame == d.capture.loopIn)
                d.capture.startBeat = d.capture.loopStartBeat;
        }
        if (options.compensateLatency)
        {
            const auto latency = deviceLatency + (d.graph ? d.graph->latency() : 0) + options.extraOffsetSamples;
            d.capture.compensation = int(jlimit<std::int64_t>(0, INT_MAX, latency));
        }
        d.recorded = 0;
        d.recordingProblem = Impl::RecordingProblem::none;
        d.resetProgramme();
        d.audioWriters.swap(prepared);
        d.startCapture(options.countIn && !options.punch, d.capture.startBeat);
        d.chase = true;
        reserved.clear();
    }

    if (ranged)
    {
        auto capture = recordingProgress();
        for (const auto& entry : d.audioWriters)
        {
            capture.audioInput = entry.target.audioInput;
            if (auto receipt = writeCaptureReceipt(entry.target.file, capture, false); receipt.failed())
            {
                const ScopedLock lock(d.gate);
                if (d.receiptProblem.isEmpty()) d.receiptProblem = receipt.getErrorMessage();
            }
        }
    }
    return {};
}

AudioCapture Engine::recordingProgress() const
{
    const juce::ScopedLock lock(impl->gate);
    if (!impl->capturingAudio()) return {};
    auto current = impl->capture;
    current.frames = impl->recorded;
    if (impl->audioWriters.size() == 1)
        current.audioInput = impl->audioWriters.front().target.audioInput;
    return current;
}

bool Engine::audioPunchComplete() const
{
    const juce::ScopedLock lock(impl->gate);
    return impl->capturingAudio() && impl->capture.punch && !impl->running &&
           impl->frame >= impl->capture.loopOut + impl->capture.compensation;
}

std::vector<RecordedAudioTake> Engine::finishAudioCaptures()
{
    using namespace juce;
    auto& d = *impl;
    std::vector<Impl::CaptureWriter> writers;
    AudioCapture clock;
    std::int64_t accepted = 0;
    bool complete = false, discardEmpty = false;
    {
        const ScopedLock lock(d.gate);
        if (!d.capturingAudio()) return {};
        writers.swap(d.audioWriters);
        clock = d.capture;
        accepted = d.recorded;
        discardEmpty = d.countIn.length > 0 && accepted == 0;
        d.countIn = {};
        complete = d.recordingProblem == Impl::RecordingProblem::none && d.receiptProblem.isEmpty();
        d.endWritePass();
        d.running = false;
        d.chase = true;
        if (d.graph)
        {
            d.graph->reset();
            d.graph->chaseParameters(d.frame);
        }
        d.updateTouchClock();
    }
    if (discardEmpty)
    {
        bool removed = true;
        for (auto& writer : writers)
        {
            writer.writer.reset();
            removed = writer.target.file.deleteFile() && removed;
            if (clock.cycle) removed = captureReceipt(writer.target.file).deleteFile() && removed;
        }
        if (!removed)
        {
            const ScopedLock lock(d.gate);
            d.receiptProblem = "Could not discard the unused count-in files.";
        }
        return {};
    }
    // The recorded samples stay on disk, including any extra block accepted by
    // an earlier writer before another writer reported that its queue was full.
    std::vector<RecordedAudioTake> result;
    result.reserve(writers.size());
    std::int64_t common = accepted;
    bool diskError = false;
    for (auto& writer : writers)
    {
        writer.writer.reset();
        auto capture = clock;
        capture.audioInput = writer.target.audioInput;
        auto stream = writer.target.file.createInputStream();
        std::unique_ptr<AudioFormatReader> reader(stream ? WavAudioFormat().createReaderFor(stream.release(), true) : nullptr);
        const bool readable = reader && reader->numChannels == unsigned(writer.channels);
        capture.frames = readable ? reader->lengthInSamples : 0;
        diskError |= !readable || capture.frames < accepted;
        if (capture.frames > 0) common = std::min(common, capture.frames);
        result.push_back({writer.target.trackId, writer.target.file, capture});
    }
    String receiptWarning;
    for (auto& take : result)
    {
        if (result.size() > 1 && take.capture.frames > common)
        {
            take.capture.alignedFrames = common;
            take.capture.frames = common;
        }
        if (take.capture.cycle)
        {
            const auto receipt = writeCaptureReceipt(take.file, take.capture, complete && !diskError);
            if (receipt.failed() && receiptWarning.isEmpty()) receiptWarning = receipt.getErrorMessage();
        }
    }
    {
        const ScopedLock lock(d.gate);
        if (diskError) d.recordingProblem = Impl::RecordingProblem::diskError;
        if (receiptWarning.isNotEmpty()) d.receiptProblem = receiptWarning;
    }
    return result;
}

AudioCapture Engine::finishAudioCapture()
{
    {
        const juce::ScopedLock lock(impl->gate);
        if (impl->audioWriters.size() != 1) return {};
    }
    const auto result = finishAudioCaptures();
    return result.empty() ? AudioCapture{} : result.front().capture;
}

double Engine::endRecording()
{
    auto captured = finishAudioCapture();
    return captured.sampleRate > 0 ? captured.frames / captured.sampleRate : 0.;
}

juce::String Engine::recordingError() const
{
    const juce::ScopedLock lock(impl->gate);
    if(impl->cycleMidi)return impl->cycleMidi->problem();
    if(impl->receiptProblem.isNotEmpty())return impl->receiptProblem;
    switch (impl->recordingProblem)
    {
    case Impl::RecordingProblem::diskError:
        return "The full take could not be written. Check disk space in the project folder.";
    case Impl::RecordingProblem::tooManyControls:
        return "This take reached its 262,144-controller-event limit. Start a new take to continue recording.";
    case Impl::RecordingProblem::tooManyNotes:
        return "This take reached its 65,536-note limit. Start a new take to continue recording.";
    case Impl::RecordingProblem::overflow:
        return "The recording disk could not keep up. Audio was saved through the interruption.";
    case Impl::RecordingProblem::disconnected:
        return "The audio input was disconnected. Audio was saved through the interruption.";
    default:
        return impl->receiptProblem;
    }
}
} // namespace studio
