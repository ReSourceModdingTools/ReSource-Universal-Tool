// ReAudition page and the embedded map editor host, compiled as their own translation unit.
#define RUT_UNIVERSAL_TU_AUDIO
#include "foundation/dialogs.hpp"
#include "app/universal_internal.hpp"
#include "foundation/job_log.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "foundation/spawn.hpp"
namespace rsr
{
namespace universal_internal
{
#include "universal_reaudition.inl"
ReAudition::Page::Bank readPreviewBank(const std::string &filename)
{
    using Page = ReAudition::Page;
    auto file = fs::u8path(filename);
    auto package = std::make_shared<Package>(open_audio_package(file));
    Page::Bank result;
    for (auto &asset : package->assets)
    {
        if (asset.type == "miles_event")
        {
            result.names.push_back(asset.name);
            result.ids.push_back(asset.index);
        }
        else if (asset.type == "miles_source")
        {
            Page::Clip item{asset.name};
            item.asset = asset.index;
            result.sounds.push_back(std::move(item));
        }
    }
    if (result.names.empty() && result.sounds.empty())
        throw Error("No supported Miles events or sources");
    result.decode = [package](size_t index) {
        auto &asset = package->assets.at(index);
        auto decoded =
            asset.type == "miles_source" ? decode_miles_source(*package, asset) : decode_miles_event(*package, asset);
        Page::Audio signal;
        signal.rate = decoded.sample_rate;
        signal.channels = decoded.channels;
        if (!signal.channels || signal.rate < 8000 || signal.rate > 192000 || decoded.samples.empty() ||
            decoded.samples.size() % signal.channels)
            throw Error("Preview requires a nonempty sound");
        signal.pcm.resize(decoded.samples.size() / signal.channels);
        if (signal.channels == 2)
            signal.stereoPeaks.resize((signal.pcm.size() + 31) / 32);
        for (size_t i = 0; i < decoded.samples.size(); ++i)
            signal.addSample(i / signal.channels, int(i % signal.channels), decoded.samples[i] / 32768.f);
        signal.analyse();
        return signal;
    };
    return result;
}
#include "universal_embedded_editor.inl"

bool reaudition_capture_loading()
{
    return ReAudition::page().captureLoading();
}

void reaudition_park(bool parked)
{
    ReAudition::service().park(parked);
}

void reaudition_capture_view(const char *view)
{
    if (!ReAudition::page().captureOpen(view) && view[0])
        ReAudition::page().captureFixture(view);
}

void reaudition_wait_discovery()
{
    auto &audio = ReAudition::page();
    audio.pollDiscovery();
    if (audio.scanning.valid())
        audio.scanning.wait_for(std::chrono::seconds(10));
}

void reaudition_draw(State &s)
{
    ReAudition::service().configure(fs::u8path(s.python).wstring());
    ReAudition::page().bankReader = readPreviewBank;
    ReAudition::page().draw(s.dropped[AudioPage]);
}

bool reaudition_confirm_close(HWND owner)
{
    if (ReAudition::page().confirmReplace(owner))
        return true;
    state().page = AudioPage;
    state().workspace = true;
    return false;
}

void map_editor_draw(bool live)
{
    map_editor().draw(live);
}
} // namespace universal_internal

bool universal_reaudition_status()
{
    auto &s = state();
    if (!s.workspace || s.page != AudioPage)
        return false;
    ReAudition::page().statusRow();
    return true;
}

bool universal_editor_timer(UINT_PTR timer)
{
    if (timer != editorCloseTimer)
        return false;
    poll_embedded_editor_close();
    return true;
}

void universal_capture_reverb_input(unsigned frame)
{
    ReAudition::page().captureDrawerInput(frame);
}
} // namespace rsr
