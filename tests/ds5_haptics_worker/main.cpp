// Compile the production worker with fake endpoint/SDL boundaries, not a second pump.
#define SDL_MAIN_HANDLED
#include "SDL_compat.h"
#include "streaming/audio/dualsensehapticsbt.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
namespace {
enum class WriteResult;
struct Packet;
class MockEndpoint
{
public:
    bool threadInit() { return true; }
    void threadCleanup() {}
    bool open()
    {
        m_Open = true;
        return true;
    }
    void close()
    {
        reset();
        m_Open = false;
    }
    bool isOpen() const { return m_Open; }
    bool isStarted() const { return m_Started; }
    unsigned bufferFrames() const;
    unsigned maxQueuedPackets() const { return 0; }
    bool start();
    void reset();
    bool finishStream();
    WriteResult tryWrite(const Packet& packet);

private:
    bool m_Open = false, m_Started = false;
};

struct Event
{
    char kind;
    int joystick = -1;
    std::array<std::uint8_t, 47> effect{};
    std::uint8_t channels = 0;
    std::vector<std::int16_t> pcm{};
};
struct Device
{
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Event> events;
    unsigned frames = 0, attempts = 0, failures = 0;
    bool block = false, entered = false, resume = false;
    // Bluetooth mode: PCM goes through the production report assembler, the
    // way BtHidHapticsEndpoint uses it, and the finished 0x34 reports are kept.
    bool bluetooth = false;
    // Runs once on the worker thread when it sizes the prebuffer for new PCM.
    std::function<void()> onPrebuffer;
    // Runs once after PCM reaches the endpoint, before the worker can go idle.
    std::function<void()> onWrite;
    dualsense_haptics::bt::ReportAssembler assembler;
    std::vector<std::vector<std::uint8_t>> reports;
} device;

bool captureReport(const std::uint8_t* report)
{
    device.reports.emplace_back(report, report + dualsense_haptics::bt::ReportLength);
    device.changed.notify_all();
    return true;
}

SDL_GameController* mockController(SDL_JoystickID id)
{
    return id < 0 ? nullptr : reinterpret_cast<SDL_GameController*>(uintptr_t(id + 1));
}
SDL_bool attached(SDL_GameController*)
{
    return SDL_TRUE;
}
SDL_GameControllerType controllerType(SDL_GameController*)
{
    return SDL_CONTROLLER_TYPE_PS5;
}
void lockJoysticks() {}
void unlockJoysticks() {}
int rumble(SDL_GameController*, Uint16, Uint16, Uint32)
{
    return 0;
}
int sendEffect(SDL_GameController* pad, const void* bytes, int size)
{
    std::unique_lock lock(device.mutex);
    ++device.attempts;
    const bool fail = device.failures != 0;
    if (fail)
        --device.failures;
    if (device.block) {
        device.entered = true;
        device.changed.notify_all();
        if (!device.changed.wait_for(lock, 3s, [] { return device.resume; }))
            throw std::runtime_error("blocked HID not released");
    }
    if (fail) {
        device.changed.notify_all();
        return -1;
    }
    if (size != 47)
        throw std::runtime_error("wrong effect size");
    Event event{ 'H', int(reinterpret_cast<uintptr_t>(pad)) - 1 };
    std::copy_n(static_cast<const std::uint8_t*>(bytes), size, event.effect.begin());
    device.events.push_back(event);
    device.changed.notify_all();
    return 0;
}
}

#define HAVE_PHYSICAL_DS5_HAPTICS
#define MOONLIGHT_DS5_TEST_ENDPOINT MockEndpoint
#define SDL_GameControllerFromInstanceID mockController
#define SDL_GameControllerGetAttached attached
#define SDL_GameControllerGetType controllerType
#define SDL_LockJoysticks lockJoysticks
#define SDL_UnlockJoysticks unlockJoysticks
#define SDL_GameControllerRumble rumble
#define SDL_GameControllerSendEffect sendEffect
#include "streaming/audio/dualsensehaptics.cpp"

namespace {
bool MockEndpoint::start()
{
    std::lock_guard lock(device.mutex);
    m_Started = true;
    device.events.push_back({ 'S' });
    device.changed.notify_all();
    return true;
}
unsigned MockEndpoint::bufferFrames() const
{
    std::function<void()> hook;
    unsigned frames;
    {
        std::lock_guard lock(device.mutex);
        hook = std::exchange(device.onPrebuffer, nullptr);
        frames = device.bluetooth ? 9600 : 2400;
    }
    if (hook)
        hook();
    return frames;
}
bool MockEndpoint::finishStream()
{
    std::lock_guard lock(device.mutex);
    return !device.bluetooth || device.assembler.flush(captureReport);
}
void MockEndpoint::reset()
{
    std::lock_guard lock(device.mutex);
    m_Started = false;
    device.assembler.reset();
    device.events.push_back({ 'R' });
    device.changed.notify_all();
}
WriteResult MockEndpoint::tryWrite(const Packet& packet)
{
    std::unique_lock lock(device.mutex);
    if (packet.pcm.size() != packet.frameCount * packet.channelCount * 2u)
        throw std::runtime_error("PCM payload changed");
    device.frames += packet.frameCount;
    Event event{ 'P' };
    event.channels = packet.channelCount;
    event.pcm.resize(packet.frameCount * 4u);
    dualsense_haptics::writePcmChannels(event.pcm.data(), pcmSamples(packet), packet.frameCount,
                                        packet.channelCount, [](std::int16_t s) { return s; });
    device.events.push_back(std::move(event));
    device.changed.notify_all();
    if (device.bluetooth && !device.assembler.push(pcmSamples(packet), packet.frameCount,
                                                   packet.channelCount, captureReport))
        return WriteResult::Failed;
    auto hook = std::exchange(device.onWrite, nullptr);
    lock.unlock();
    if (hook)
        hook();
    return WriteResult::Ok;
}

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c))                                                                                  \
            throw std::runtime_error("check failed at line " + std::to_string(__LINE__));          \
    } while (false)
template <class Predicate> void await(Predicate predicate)
{
    std::unique_lock lock(device.mutex);
    CHECK(device.changed.wait_for(lock, 2s, predicate));
}
void clear()
{
    std::lock_guard lock(device.mutex);
    device.events.clear();
    device.frames = device.attempts = device.failures = 0;
    device.block = device.entered = device.resume = false;
    device.bluetooth = false;
    device.assembler.reset();
    device.reports.clear();
    device.onPrebuffer = nullptr;
    device.onWrite = nullptr;
}
std::vector<Event> snapshot()
{
    std::lock_guard lock(device.mutex);
    return device.events;
}
LI_DS5_HAPTICS_PCM_FRAME frame(std::uint8_t flags, unsigned sequence = 0)
{
    static const std::array<std::uint8_t, 960> samples = [] {
        std::array<std::uint8_t, 960> p{};
        p.fill(0x31);
        return p;
    }();
    LI_DS5_HAPTICS_PCM_FRAME pcm{};
    pcm.flags = flags;
    pcm.sequenceNumber = sequence;
    pcm.sampleRate = 48000;
    pcm.channelCount = 2;
    pcm.bitsPerSample = 16;
    pcm.frameCount = 240;
    pcm.pcmData = samples.data();
    pcm.pcmDataLength = static_cast<std::uint32_t>(samples.size());
    return pcm;
}

// Bluetooth tails through the real worker and report assembler.
namespace bt = dualsense_haptics::bt;

LI_DS5_HAPTICS_PCM_FRAME pcmFrame(std::uint8_t flags, unsigned sequence,
                                  const std::vector<std::int16_t>& samples, unsigned channels)
{
    auto pcm = frame(flags, sequence);
    pcm.channelCount = static_cast<std::uint8_t>(channels);
    pcm.frameCount = static_cast<std::uint16_t>(samples.size() / channels);
    pcm.pcmData = reinterpret_cast<const std::uint8_t*>(samples.data());
    pcm.pcmDataLength = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
    return pcm;
}

// Output frames in a report whose haptics are not silent.
std::size_t audibleFrames(const std::vector<std::uint8_t>& report)
{
    std::size_t audible = 0;
    for (std::size_t i = 0; i < bt::FramesPerReport; i++)
        audible += report[bt::AudioOffset + i * 2] != 0 || report[bt::AudioOffset + i * 2 + 1] != 0;
    return audible;
}

std::vector<std::vector<std::uint8_t>> btReports()
{
    std::lock_guard lock(device.mutex);
    return device.reports;
}

void blockedControl()
{
    clear();
    auto renderer =
        std::make_unique<DualSenseHapticsRenderer>(DualSenseHapticsRenderer::Mode::Physical);
    renderer->setControllerTarget(0, 7);
    {
        std::lock_guard lock(device.mutex);
        device.block = true;
    }
    const std::uint8_t native[] = { 0, 0, 0x62, 0, 0, 0, 0, 1 };
    renderer->updateControl(0, native);
    await([] { return device.entered; });
    auto receive = std::async(std::launch::async, [&] {
        const std::uint8_t v2[] = { 2, 4, 0x62, 0, 0, 0x10, 0x23, 1 };
        renderer->updateControl(0, v2);
        LI_DS5_OUTPUT_EXTENSION audio{};
        audio.validMask = LI_DS5_OUT_SPEAKER_VOLUME | LI_DS5_OUT_AUDIO_ROUTING;
        audio.speakerVolume = 100;
        audio.audioRouting = 0x30;
        renderer->updateOutput(audio);
        dualsense_haptics::ControlState::Effect led{};
        led[1] = 4;
        led[44] = 99;
        CHECK(renderer->submitEffect(0, led.data(), led.size()));
        renderer->submit(frame(3));
    });
    const auto accepted = receive.wait_for(100ms) == std::future_status::ready;
    {
        std::lock_guard lock(device.mutex);
        device.resume = true;
        device.changed.notify_all();
    }
    receive.get();
    CHECK(accepted);
    await([] { return device.frames == 240; });
    auto events = snapshot();
    const auto pcm =
        std::find_if(events.begin(), events.end(), [](const auto& e) { return e.kind == 'P'; });
    CHECK(pcm != events.end() && pcm != events.begin());
    const auto previous = std::find_if(std::make_reverse_iterator(pcm), events.rend(),
                                       [](const auto& e) { return e.kind == 'H'; });
    CHECK(previous != events.rend());
    const auto& beforePcm = *previous;
    CHECK(beforePcm.kind == 'H' && beforePcm.joystick == 7);
    CHECK(beforePcm.effect[0] == 0xa2 && beforePcm.effect[38] == 4 && beforePcm.effect[2] == 0);
    CHECK(beforePcm.effect[5] == 100 && beforePcm.effect[7] == 0x30);
    CHECK(beforePcm.effect[1] == 0x66 && beforePcm.effect[9] == 0x10 &&
          beforePcm.effect[36] == 0x23);
    CHECK(beforePcm.effect[39] == 1 && beforePcm.effect[44] == 99);
    renderer->setControllerTarget(0, 8);
    await([] {
        return !device.events.empty() && device.events.back().kind == 'H' &&
               device.events.back().joystick == 8;
    });
    renderer->reset();
    CHECK(!renderer->hasControl(0));
    await([] { return device.events.back().kind == 'H' && device.events.back().effect[0] == 15; });
    {
        std::lock_guard lock(device.mutex);
        device.resume = device.entered = false;
    }
    renderer->updateControl(0, native);
    await([] { return device.entered; });
    auto stopping =
        std::async(std::launch::async, [owned = std::move(renderer)]() mutable { owned.reset(); });
    const auto waited = stopping.wait_for(50ms) == std::future_status::timeout;
    {
        std::lock_guard lock(device.mutex);
        device.resume = true;
        device.changed.notify_all();
    }
    stopping.get();
    CHECK(waited); // Stop cannot finish while a HID callback still owns the controller.
    const auto final = snapshot().back();
    CHECK(final.kind == 'H' && final.joystick == 8 && final.effect[0] == 15 &&
          final.effect[2] == 0);
    CHECK(final.effect[10] == 5 && final.effect[21] == 5);
}

void shortEffects(bool bluetooth)
{
    for (int kind = 0; kind < 3; ++kind) {
        clear();
        {
            // Bluetooth holds partial reports back, so tails are observable.
            std::lock_guard lock(device.mutex);
            device.bluetooth = bluetooth;
        }
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        renderer.submit(frame(kind == 0 ? 3 : 1));
        if (kind == 1) {
            auto end = frame(2, 1);
            end.frameCount = 0;
            end.pcmDataLength = 0;
            renderer.submit(end);
        }
        // kind 2 deliberately omits END, exercising idle prebuffer flushing and
        // the idle tail flush on Bluetooth.
        await([bluetooth] {
            if (bluetooth)
                return !device.reports.empty();
            return std::any_of(device.events.begin(), device.events.end(),
                               [](const auto& e) { return e.kind == 'S'; });
        });
        const auto events = snapshot();
        auto first =
            std::find_if(events.begin(), events.end(), [](const auto& e) { return e.kind == 'P'; });
        CHECK(first != events.end());
        CHECK(std::none_of(first, events.end(), [](const auto& e) { return e.kind == 'R'; }));
        // The 240-frame Bluetooth effect reaches the controller as one padded report.
        if (bluetooth)
            CHECK(btReports().size() == 1);
        CHECK(!renderer.hasControl(0)); // Old hosts keep the SDL compatibility path.
    }
}

void fourChannelPlayback()
{
    for (bool speakerOnly : { false, true }) {
        clear();
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        const std::array<std::int16_t, 8> samples = {
            100,
            -200,
            static_cast<std::int16_t>(speakerOnly ? 0 : 300),
            static_cast<std::int16_t>(speakerOnly ? 0 : -400),
            500,
            -600,
            0,
            0
        };
        auto pcm = frame(3);
        pcm.frameCount = 2;
        pcm.channelCount = 4;
        pcm.pcmData = reinterpret_cast<const std::uint8_t*>(samples.data());
        pcm.pcmDataLength = sizeof(samples);

        auto invalid = pcm;
        invalid.pcmDataLength -= 4;
        renderer.submit(invalid);
        invalid.channelCount = 3;
        renderer.submit(invalid);
        invalid = pcm;
        invalid.controllerNumber = 1;
        renderer.submit(invalid);
        renderer.submit(pcm);
        await([] { return device.frames == 2; });

        const auto events = snapshot();
        CHECK(std::count_if(events.begin(), events.end(),
                            [](const auto& e) { return e.kind == 'P'; }) == 1);
        const auto played =
            std::find_if(events.begin(), events.end(), [](const auto& e) { return e.kind == 'P'; });
        CHECK(played != events.end() && played->channels == 4);
        CHECK(played->pcm == std::vector<std::int16_t>(samples.begin(), samples.end()));
    }
}

void bluetoothTails()
{
    const std::vector<std::int16_t> haptics(240 * 2, 12000);
    std::vector<std::int16_t> speakerOnly(240 * 4, 0);
    for (std::size_t i = 0; i < 240; i++)
        speakerOnly[i * 4] = speakerOnly[i * 4 + 1] = 12000;

    // A 5 ms effect with END, a 5 ms effect without END (released after the
    // idle delay), and four-channel speaker audio that must not become haptics.
    for (int kind = 0; kind < 3; ++kind) {
        clear();
        {
            std::lock_guard lock(device.mutex);
            device.bluetooth = true;
        }
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        const auto started = std::chrono::steady_clock::now();
        if (kind == 2)
            renderer.submit(pcmFrame(3, 0, speakerOnly, 4));
        else
            renderer.submit(pcmFrame(kind == 0 ? 3 : 1, 0, haptics, 2));
        await([] { return !device.reports.empty(); });
        const auto elapsed = std::chrono::steady_clock::now() - started;
        std::this_thread::sleep_for(100ms); // Nothing else may follow.
        const auto reports = btReports();
        CHECK(reports.size() == 1);
        CHECK(bt::outputReportCrc(reports[0].data(), bt::CrcOffset) ==
              (reports[0][bt::CrcOffset] | reports[0][bt::CrcOffset + 1] << 8 |
               reports[0][bt::CrcOffset + 2] << 16 |
               static_cast<std::uint32_t>(reports[0][bt::CrcOffset + 3]) << 24));
        // 240 frames at 48 kHz are ~10 of the report's 63 output frames.
        const auto audible = audibleFrames(reports[0]);
        if (kind == 2)
            CHECK(audible == 0);
        else
            CHECK(audible >= 8 && audible <= 13);
        if (kind == 1)
            CHECK(elapsed >= 45ms); // Released by the idle delay, not right away.
    }

    // Start with a short prebuffer that must drain on idle. Queue the remaining
    // contiguous PCM from the first write, before the worker can go idle again.
    // The prebuffer drain must not pad a report, nor may pending PCM be padded
    // while the worker has queued input. The final idle tail is tested below.
    clear();
    {
        std::lock_guard lock(device.mutex);
        device.bluetooth = true;
    }
    {
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        {
            std::lock_guard lock(device.mutex);
            device.onWrite = [&] {
                for (unsigned i = 1; i < 16; ++i)
                    renderer.submit(pcmFrame(0, i, haptics, 2));
            };
        }
        renderer.submit(pcmFrame(1, 0, haptics, 2));
        await([] { return device.reports.size() >= 3; }); // 3840 frames: 2 full + tail.
        std::this_thread::sleep_for(100ms);
        const auto reports = btReports();
        CHECK(reports.size() == 3);
        CHECK(audibleFrames(reports[1]) == bt::FramesPerReport);
        CHECK(audibleFrames(reports[2]) < bt::FramesPerReport);
    }

    // A new stream discards the old stream's partial report instead of replaying it.
    clear();
    {
        std::lock_guard lock(device.mutex);
        device.bluetooth = true;
    }
    {
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        {
            std::lock_guard lock(device.mutex);
            device.onWrite = [&] {
                renderer.submit(pcmFrame(3, 1, haptics, 2));
            };
        }
        renderer.submit(pcmFrame(1, 0, haptics, 2));
        await([] { return !device.reports.empty(); });
        std::this_thread::sleep_for(100ms);
        const auto reports = btReports();
        CHECK(reports.size() == 1);
        CHECK(audibleFrames(reports[0]) <= 13);
    }

    // A control update that keeps failing does not hold back the tail of PCM
    // that already reached the endpoint.
    clear();
    {
        std::lock_guard lock(device.mutex);
        device.bluetooth = true;
    }
    {
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        const std::uint8_t state[8] = {};
        {
            std::lock_guard lock(device.mutex);
            device.onWrite = [&] {
                {
                    std::lock_guard lock(device.mutex);
                    device.failures = 1000;
                }
                renderer.updateControl(0, state);
            };
        }
        renderer.submit(pcmFrame(1, 0, haptics, 2));
        await([] { return device.attempts >= 2; }); // Still retrying the control update.
        await([] { return !device.reports.empty(); });
        const auto reports = btReports();
        CHECK(reports.size() == 1);
        CHECK(audibleFrames(reports[0]) >= 8);
    }

    // The tail expires during control retries while the PCM is still in the
    // prebuffer; once control recovers, the started stream gets its own idle flush.
    clear();
    {
        std::lock_guard lock(device.mutex);
        device.bluetooth = true;
        device.failures = 1000;
    }
    {
        DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
        renderer.setControllerTarget(0, 7);
        const std::uint8_t state[8] = {};
        // The control change arrives while the worker is buffering the PCM, so
        // it fails before the 8 ms prebuffer flush.
        {
            std::lock_guard lock(device.mutex);
            device.onPrebuffer = [&] {
                renderer.updateControl(0, state);
            };
        }
        renderer.submit(pcmFrame(1, 0, haptics, 2));
        await([] { return device.attempts >= 3; }); // Past the tail delay.
        {
            std::lock_guard lock(device.mutex);
            device.failures = 0;
            device.changed.notify_all();
        }
        await([] { return device.frames == 240; });
        await([] { return !device.reports.empty(); });
        const auto reports = btReports();
        CHECK(reports.size() == 1);
        CHECK(audibleFrames(reports[0]) >= 8);
    }
}

void audioControlsWaitForNativeState()
{
    clear();
    DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
    renderer.setControllerTarget(0, 7);
    LI_DS5_OUTPUT_EXTENSION audio{};
    audio.validMask = LI_DS5_OUT_SPEAKER_VOLUME | LI_DS5_OUT_AUDIO_ROUTING;
    audio.speakerVolume = 100;
    audio.audioRouting = 0x30;
    renderer.updateOutput(audio);
    renderer.submit(frame(3));
    await([] { return device.frames == 240; });
    auto events = snapshot();
    CHECK(std::none_of(events.begin(), events.end(), [](const auto& e) { return e.kind == 'H'; }));
    CHECK(!renderer.hasControl(0));

    const std::uint8_t native[] = { 0, 0, 0x62, 0, 0, 0, 0, 1 };
    renderer.updateControl(0, native);
    await([] { return device.events.back().kind == 'H'; });
    CHECK(renderer.hasControl(0));
    CHECK(snapshot().back().effect[5] == 100 && snapshot().back().effect[7] == 0x30);

    audio.controllerNumber = 1;
    audio.audioRouting = 0;
    renderer.updateOutput(audio);
    audio.controllerNumber = 0;
    audio.validMask = LI_DS5_OUT_SPEAKER_VOLUME;
    audio.speakerVolume = 65;
    renderer.updateOutput(audio);
    await([] { return device.events.back().effect[5] == 65; });
    CHECK(snapshot().back().effect[7] == 0x30);

    renderer.reset();
    renderer.updateControl(0, native);
    await([] {
        const auto& event = device.events.back();
        return event.kind == 'H' && event.effect[0] == 0 && event.effect[5] == 0;
    });
    CHECK(snapshot().back().effect[7] == 0);
}

void failedControlRetriesBeforePcm()
{
    clear();
    DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
    renderer.setControllerTarget(0, 7);
    {
        std::lock_guard lock(device.mutex);
        device.block = true;
    }
    const std::uint8_t state[] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    renderer.updateControl(0, state);
    await([] { return device.entered; });
    // Hold the first successful write so the next iteration sees BOTH state and
    // PCM before its control send fails. No further input drives recovery.
    renderer.updateControl(0, state);
    renderer.submit(frame(3));
    {
        std::lock_guard lock(device.mutex);
        device.failures = 1;
        device.resume = true;
        device.changed.notify_all();
    }
    await([] { return device.frames == 240; });
    const auto events = snapshot();
    auto pcm =
        std::find_if(events.begin(), events.end(), [](const auto& e) { return e.kind == 'P'; });
    CHECK(pcm != events.end());
    CHECK(std::count_if(events.begin(), pcm, [](const auto& e) { return e.kind == 'H'; }) == 2);
}

void failedStopRetriesWithoutResettingAudio()
{
    clear();
    DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
    renderer.setControllerTarget(0, 7);
    const std::uint8_t active[] = { 3, 0, 0, 33, 44, 0, 0, 0 };
    renderer.updateControl(0, active);
    renderer.submit(frame(3));
    await([] { return device.frames == 240; });
    const auto beforeStop = snapshot().size();
    {
        std::lock_guard lock(device.mutex);
        device.failures = 1;
    }
    const std::uint8_t stop[] = { 3, 0, 0, 0, 0, 0, 0, 0 };
    renderer.updateControl(0, stop);
    await([] { return device.attempts == 3; });
    const auto events = snapshot();
    CHECK(events.back().kind == 'H' && events.back().effect[0] == 3);
    CHECK(events.back().effect[2] == 0 && events.back().effect[3] == 0);
    CHECK(std::none_of(events.begin() + beforeStop, events.end(),
                       [](const auto& e) { return e.kind == 'R'; }));
    CHECK(
        renderer.hasControl(0)); // A failed native write does not release ownership to SDL rumble.
}

void resetCancelsControlRetry()
{
    clear();
    DualSenseHapticsRenderer renderer(DualSenseHapticsRenderer::Mode::Physical);
    renderer.setControllerTarget(0, 7);
    {
        std::lock_guard lock(device.mutex);
        device.failures = 100;
        device.block = true;
    }
    const std::uint8_t state[8] = {};
    renderer.updateControl(0, state);
    await([] { return device.entered; });
    renderer.submit(frame(3));
    renderer.reset();
    auto fresh = frame(3);
    fresh.frameCount = 120;
    fresh.pcmDataLength = 480;
    renderer.submit(fresh);
    {
        std::lock_guard lock(device.mutex);
        device.resume = true;
        device.changed.notify_all();
    }
    await([] { return device.frames == 120; });
    CHECK(!renderer.hasControl(0));
    {
        std::lock_guard lock(device.mutex);
        CHECK(device.attempts == 1);
    }
}
}

int main()
{
    try {
        blockedControl();
        shortEffects(false);
        shortEffects(true);
        fourChannelPlayback();
        bluetoothTails();
        audioControlsWaitForNativeState();
        failedControlRetriesBeforePcm();
        failedStopRetriesWithoutResettingAudio();
        resetCancelsControlRetry();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "DS5 worker ordering, nonblocking acceptance, routing, release, PCM and Bluetooth "
                 "tails passed\n";
    return 0;
}
