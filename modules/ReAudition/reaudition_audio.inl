struct Audio
{
    std::vector<float> pcm, routedPcm;
    String routeName;
    float inputPan = 0;
    std::vector<std::array<float, 32>> spectrum;
    int rate = 0, channels = 0;
    std::vector<std::array<float, 2>> stereoPeaks;
    float length = 0, maximum = 0;
    float interpolatedPeak = 0, integrated = -100;
    std::vector<float> shortTerm;
    void addSample(size_t frame, int ch, float sample)
    {
        pcm[frame] += sample / channels;
        if (channels == 2)
        {
            auto &value = stereoPeaks[frame / 32][ch];
            value = std::max(value, std::abs(sample));
        }
    }
    void measure()
    {
        // K weighting on the mono analysis signal. ITU-R BS.1770 specifies the shelf and
        // high-pass coefficients below at 48 kHz, so the signal is resampled to that rate.
        constexpr double kWeightingRate = 48000;
        struct Stage
        {
            double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
            double process(double x)
            {
                double out = b0 * x + z1;
                z1 = b1 * x - a1 * out + z2;
                z2 = b2 * x - a2 * out;
                return out;
            }
        };
        Stage shelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, .73248077421585};
        Stage highPass{1, -2, 1, -1.99004745483398, .99007225036621};
        auto loudness = [](double energy) {
            return float(-.691 + 10 * std::log10(std::max(1e-10, energy)));
        };
        // Each call measures the whole signal afresh; a repeated call must not append a second history.
        shortTerm.clear();
        interpolatedPeak = maximum;
        integrated = -100;
        if (pcm.empty() || rate <= 0)
            return;
        std::vector<double> sums{0}, windows;
        double energy = 0;
        const auto frames = std::max<std::int64_t>(1, std::int64_t(double(length) * kWeightingRate));
        for (std::int64_t i = 0; i < frames; ++i)
        {
            double index = double(i) * rate / kWeightingRate;
            size_t k = std::min(pcm.size() - 1, size_t(index));
            double x = std::lerp(double(pcm[k]), double(pcm[std::min(k + 1, pcm.size() - 1)]), index - k);
            double y = highPass.process(shelf.process(x));
            energy += y * y;
            if ((i + 1) % 4800 && i + 1 != frames)
                continue;
            sums.push_back(energy);
            const auto n = std::int64_t(sums.size()) - 1;
            const auto first = std::max<std::int64_t>(0, n - 30);
            shortTerm.push_back(loudness((energy - sums[size_t(first)]) / double(i + 1 - first * 4800)));
            if (n >= 4 || frames < 19200 && i + 1 == frames)
            {
                const auto start = std::max<std::int64_t>(0, n - 4);
                double e = (energy - sums[size_t(start)]) / double(i + 1 - start * 4800);
                if (loudness(e) > -70)
                    windows.push_back(e);
            }
        }
        auto average = [&](double cutoff) {
            double total = 0;
            int n = 0;
            for (double value : windows)
                if (value >= cutoff)
                {
                    total += value;
                    ++n;
                }
            return total / std::max(n, 1);
        };
        integrated = loudness(average(average(0) * .1));
        for (size_t i = 1; i + 2 < pcm.size(); i++)
        {
            float a = pcm[i - 1], b = pcm[i], c = pcm[i + 1], d = pcm[i + 2];
            for (float t : {.25f, .5f, .75f})
            {
                float v = b + .5f * t * ((c - a) + t * ((2 * a - 5 * b + 4 * c - d) + t * (3 * (b - c) + d - a)));
                interpolatedPeak = std::max(interpolatedPeak, std::abs(v));
            }
        }
    }
    String error;
    float sample(float time) const
    {
        if (time < 0 || time >= length)
            return 0;
        return pcm[std::min(pcm.size() - 1, size_t(time * rate))];
    }
    float crossing(float time) const
    {
        if (pcm.empty())
            return time;
        int center = int(std::clamp(time, 0.f, length) * rate);
        for (int j = 0; j < rate / 100; j++)
            for (int k : {center - j, center + j})
                if (k > 0 && k < int(pcm.size()) && pcm[k - 1] * pcm[k] <= 0)
                    return float(k) / rate;
        return time;
    }
    void analyse()
    {
        length = float(pcm.size()) / rate;
        for (float v : pcm)
            maximum = std::max(maximum, std::abs(v));
        measure();
        spectrum.resize(std::clamp(int(length * 220), 16, 1024));
        // Goertzel coefficients depend only on the bin and rate, so they are computed once, not per column.
        std::array<float, 32> coefficients{};
        for (int bin = 0; bin < 32; bin++)
        {
            float freq = 40 * std::pow((rate * .48f) / 40, bin / 31.f);
            float step = 6.2831853f * freq / rate;
            coefficients[bin] = 2 * std::cos(step);
        }
        // Columns are independent, so they are analysed concurrently with identical results.
        rsr::map::map_parallel_for(spectrum.size(), {}, [&](size_t col) {
            const auto offset = std::int64_t(pcm.size() * col / spectrum.size());
            for (int bin = 0; bin < 32; bin++)
            {
                float coeff = coefficients[bin], a = 0, b = 0;
                for (int i = 0; i < 512; i++)
                {
                    const std::int64_t k = offset + i - 256;
                    float value = k >= 0 && k < std::int64_t(pcm.size()) ? pcm[size_t(k)] : 0;
                    float y = value * (1 - std::abs(i - 256) / 256.f) + coeff * a - b;
                    b = a;
                    a = y;
                }
                float power = std::max(.000001f, a * a + b * b - coeff * a * b);
                spectrum[col][bin] = std::clamp((10 * std::log10(power) - 42 + 80) / 80, 0.f, 1.f);
            }
        });
    }
    static Audio read(const String &filename)
    {
        Audio result;
        try
        {
            std::ifstream input(fs::u8path(filename), std::ios::binary);
            input.exceptions(std::ios::failbit | std::ios::badbit);
            auto word = [&](int size = 4) {
                uint32_t val = 0;
                input.read(reinterpret_cast<char *>(&val), size);
                return val;
            };
            if (word() != 0x46464952)
                throw Error("Expected RIFF WAV");
            word();
            if (word() != 0x45564157)
                throw Error("Expected WAVE");
            // Walk every chunk until the data chunk; the end of the file ends the walk.
            while (input.peek() != std::char_traits<char>::eof())
            {
                auto id = word(), size = word();
                if (id == 0x20746d66)
                {
                    const auto format = word(2);
                    if (size < 16 || (format != 1 && format != 0xFFFE))
                        throw Error("Preview supports 16 bit PCM WAV");
                    result.channels = int(word(2));
                    result.rate = int(word());
                    word();
                    word(2);
                    if (word(2) != 16 || result.channels < 1 || result.rate < 1)
                        throw Error("Preview supports 16 bit PCM WAV with a sample rate and channels");
                    size -= 16;
                    // WAVE_FORMAT_EXTENSIBLE carries the real format in its sub-format GUID.
                    if (format == 0xFFFE)
                    {
                        if (size < 24)
                            throw Error("WAV extensible format header is truncated");
                        word(2);
                        word(2);
                        word();
                        if (word(2) != 1)
                            throw Error("Preview supports 16 bit PCM WAV");
                        size -= 10;
                    }
                }
                else if (id == 0x61746164 && result.channels)
                {
                    size_t frames = size / (2 * result.channels);
                    if (!frames)
                        throw Error("Preview needs a nonempty WAV");
                    result.pcm.resize(frames);
                    if (result.channels == 2)
                        result.stereoPeaks.resize((frames + 31) / 32);
                    std::vector<short> block(size_t(result.channels) * 4096);
                    for (size_t start = 0; start < frames;)
                    {
                        size_t n = std::min(frames - start, block.size() / result.channels);
                        input.read(reinterpret_cast<char *>(block.data()), n * result.channels * 2);
                        for (size_t j = 0; j < n; j++)
                            for (int ch = 0; ch < result.channels; ch++)
                                result.addSample(start + j, ch, block[j * result.channels + ch] / 32768.f);
                        start += n;
                    }
                    result.analyse();
                    return result;
                }
                input.seekg(static_cast<std::streamoff>(size) + (size & 1), std::ios::cur);
            }
            throw Error("WAV data missing");
        }
        catch (const std::exception &e)
        {
            result = Audio{};
            result.error = e.what();
        }
        return result;
    }
};
Audio audio;
// Rate of the loaded audio; the Miles bank mix rate when nothing is loaded yet.
int audioRate() const
{
    return audio.rate ? audio.rate : int(rsr::MilesBankProfile::mix_rate);
}
struct Bank
{
    std::vector<String> names;
    std::vector<size_t> ids;
    std::vector<Clip> sounds;
    std::function<Audio(size_t)> decode;
    // Keep a small waveform for previously auditioned sources when the decoder changes clips.
    struct Overview
    {
        float seconds;
        float maximum = 0, integrated = -100;
        std::array<float, 1024> peaks{};
    };
    std::map<size_t, Overview> overviews;
    std::vector<size_t> overviewOrder;
    std::set<size_t> unavailable;
    void remember(size_t id, const Audio &signal)
    {
        if (signal.pcm.empty() || overviews.contains(id))
            return;
        if (overviewOrder.size() >= 128)
        {
            overviews.erase(overviewOrder.front());
            overviewOrder.erase(overviewOrder.begin());
        }
        overviewOrder.push_back(id);
        unavailable.erase(id);
        auto &overview = overviews[id];
        overview.seconds = signal.length;
        overview.maximum = signal.maximum;
        overview.integrated = signal.integrated;
        for (size_t j = 0; j < signal.pcm.size(); ++j)
        {
            auto &v = overview.peaks[j * overview.peaks.size() / signal.pcm.size()];
            v = std::max(v, std::abs(signal.pcm[j]));
        }
    }
} native;
Bank (*bankReader)(const String &) = nullptr;
std::future<Bank> opening;
std::future<Audio> decoding;
String openingFile;
bool bankSidecar = false;                    // native read runs beside the Miles service open
std::vector<std::future<Bank>> retiredBanks; // superseded reads finish off the UI thread
void retireBank()
{
    if (opening.valid())
        retiredBanks.push_back(std::move(opening));
}
void readBank(const String &file, bool sidecar)
{
    retireBank();
    bankSidecar = sidecar;
    openingFile = file;
    opening = std::async(std::launch::async, [read = bankReader, file] {
        return rsr::job_log::run("audio", "read " + file, nullptr, [&] {
            return rsr::job_log::item("bank", file, [&] { return read(file); }, false);
        });
    });
}
bool eventPreview = false, playDecoded = false;
size_t requested = SIZE_MAX, decodingId = SIZE_MAX, decodedId = SIZE_MAX;
unsigned decodeGeneration = 0;
Clip eventClip;
Clip &previewClip()
{
    return native.decode && eventPreview ? eventClip : clips[clip];
}
// A decoded length completes the clip. It is not an edit.
void settleLength(Clip &it, float length)
{
    const bool settled = baseline == studioState(true);
    it.end = length;
    if (settled)
        baseline = studioState(true);
}
void selectBankAudio(bool start)
{
    missingEvent = false;
    stop();
    playDecoded = start;
    if (!eventPreview && !stock)
    {
        auto &route = sourceRoutes[clips.at(clip).file];
        for (int i = 0; i < int(buses.size()); ++i)
            if (buses[i].first == route)
                busIndex = i;
    }
    size_t id = eventPreview ? native.ids.at(selected) : clips.at(clip).asset;
    if (id == decodedId && !audio.pcm.empty())
    {
        if (previewClip().end <= previewClip().start)
            settleLength(previewClip(), audio.length);
        if (start)
            startPreview(0);
        return;
    }
    requested = id;
    notice.clear();
    audio = {};
    processed = {};
    readyKey.clear();
    submitted.clear();
    markIn = markOut = duration = 0;
    message = "Decoding";
}
// Use the same decoder slot as playback. Only visible batch rows request
// analysis and completing one never changes the audition selection or cursor.
bool overviewOnly = false;
void requestOverview(size_t id)
{
    if (!native.decode || id == SIZE_MAX || requested != SIZE_MAX || decoding.valid() || opening.valid() ||
        native.overviews.contains(id) || native.unavailable.contains(id))
        return;
    decodingId = id;
    decodeGeneration = generation;
    overviewOnly = true;
    decoding = std::async(std::launch::async, native.decode, id);
}
void pollBank()
{
    using namespace std::chrono;
    std::erase_if(retiredBanks, [](auto &f) { return f.wait_for(seconds(0)) == std::future_status::ready; });
    // A sidecar read waits for the service's open reply so the session it joins is known.
    if (opening.valid() && !(bankSidecar && busy == "open") &&
        opening.wait_for(seconds(0)) == std::future_status::ready)
    {
        const bool sidecar = std::exchange(bankSidecar, false);
        if (!sidecar)
            busy.clear();
        try
        {
            auto result = opening.get();
            std::error_code same;
            if (sidecar && stock && !events.empty() && !source.empty() &&
                fs::equivalent(fs::u8path(source), fs::u8path(openingFile), same))
            {
                native = std::move(result);
                native.names.clear();
                native.ids.clear();
                clips = std::move(native.sounds);
                if (!clips.empty())
                    clips.front().chosen = true;
                clip = 0;
                readStudio(); // saved edits of this bank's sounds need the decoded asset ids
                if (!running && !clips.empty())
                    selectBankAudio(false);
                return;
            }
            if (sidecar && !events.empty())
                return; // the service session moved on to another source
            resetStudio();
            native = std::move(result);
            source = projectFile = bank = openingFile;
            rememberFolder(openingFile);
            stock = true;
            events = std::move(native.names);
            clips = std::move(native.sounds);
            buses = {{"", 0.f}};
            status = "Read only";
            destination.clear();
            eventPreview = clips.empty();
            if (!clips.empty())
                clips.front().chosen = true;
            left = eventPreview ? 1 : 0;
            tab = eventPreview ? 0 : 1;
            mix = false;
            audio = {};
            readStudio();
            selectBankAudio(false);
        }
        catch (const std::exception &e)
        {
            notice = e.what();
        }
    }
    if (decoding.valid() && decoding.wait_for(seconds(0)) == std::future_status::ready)
    {
        bool current = decodeGeneration == generation && requested == decodingId;
        try
        {
            auto data = decoding.get();
            if (overviewOnly && decodeGeneration == generation && !current)
            {
                native.remember(decodingId, data);
                if (data.pcm.empty())
                    native.unavailable.insert(decodingId);
            }
            if (current)
            {
                decodedId = requested;
                requested = SIZE_MAX;
                audio = std::move(data);
                native.remember(decodedId, audio);
                duration = markOut = audio.length;
                if (eventPreview)
                {
                    eventClip = {events[selected], 0, duration};
                    eventClip.asset = decodedId;
                }
                auto &it = previewClip();
                if (it.end <= it.start)
                    settleLength(it, duration);
                message = it.name;
                if (playDecoded)
                    startPreview(0);
            }
        }
        catch (const std::exception &e)
        {
            if (overviewOnly && decodeGeneration == generation)
                native.unavailable.insert(decodingId);
            if (current)
            {
                notice = e.what();
                requested = SIZE_MAX;
                message.clear();
            }
        }
    }
    if (native.decode && !decoding.valid() && requested != SIZE_MAX)
    {
        decodeGeneration = generation;
        decodingId = requested;
        overviewOnly = false;
        decoding = std::async(std::launch::async, native.decode, requested);
    }
}
std::future<Audio> analysis;
String analysedFile;
void readWave()
{
    if (!analysis.valid() && !path.empty())
    {
        analysedFile = path;
        analysis = std::async(std::launch::async, Audio::read, path);
    }
}
void pollWave()
{
    if (!analysis.valid() || analysis.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    auto result = analysis.get();
    if (analysedFile != path)
        return;
    if (!result.error.empty())
    {
        notice = result.error;
        return;
    }
    stop();
    resetStudio();
    events.clear();
    stock = false;
    source = projectFile = analysedFile;
    bank.clear();
    destination.clear();
    status.clear();
    notice.clear();
    buses = {{"", 0.f}};
    audio = std::move(result);
    duration = markOut = audio.length;
    markIn = cursor = 0;
    zoom = 1;
    undo.clear();
    auto display = analysedFile.substr(analysedFile.find_last_of("/\\") + 1);
    clips = {{display, 0, duration}};
    clips.front().chosen = true;
    clip = 0;
    tab = 1;
    left = 0;
    lanes = mix = false;
    clips.front().file = analysedFile;
    readStudio();
    message = "WAV preview";
}
float amplitude(const Clip &it, float t, float pixels) const
{
    float time = it.start + it.slip + t * (it.end - it.start);
    if (it.asset != decodedId && (native.decode || native.overviews.contains(it.asset)))
    {
        auto found = native.overviews.find(it.asset);
        if (found == native.overviews.end() || time < 0 || time >= found->second.seconds)
            return 0;
        const auto &peaks = found->second.peaks;
        auto index = std::min(peaks.size() - 1, size_t(time / found->second.seconds * peaks.size()));
        return std::min(peaks[index] * linear(it.gain), 1.f);
    }
    if (audio.pcm.empty() || (!native.decode && it.file != projectFile))
        return 0;
    float window = (it.end - it.start) / std::max(1.f, pixels);
    float v = 0;
    for (int j = 0; j < 24; ++j)
        v = std::max(v, std::abs(audio.sample(time + (j - 12) * window / 24)));
    return std::min(v * std::pow(10.f, it.gain / 20), 1.f);
}
void spectrumStrip(const Clip &it, ImVec2 p, float w, float h, float start = 0, float finish = 1) const
{
    if (w <= 0 || h <= 0 || audio.spectrum.empty() || (native.decode ? it.asset != decodedId : it.file != projectFile))
        return;
    auto d = ImGui::GetWindowDrawList();
    const int bins = int(audio.spectrum.front().size());
    const int frames = int(audio.spectrum.size());
    const float step = std::max(2.f, std::ceil(w / 640));
    for (float j = 0; j < w; j += step)
    {
        float t = std::lerp(start, finish, j / w);
        float time = it.start + it.slip + (it.reverse ? 1 - t : t) * (it.end - it.start);
        if (time < 0 || time >= audio.length)
            continue;
        auto &frame = audio.spectrum[std::min(frames - 1, int(time / audio.length * frames))];
        for (int k = 0; k < bins; ++k)
        {
            // Spread the resolved midrange across the strip. A 512-sample analysis
            // window cannot separate the lowest logarithmic bins.
            auto boundary = [&](int index) {
                return int(std::lerp(float(index), bins * std::sqrt(float(index) / bins), .42f));
            };
            int first = boundary(k);
            int last = std::max(first + 1, boundary(k + 1));
            float energy = *std::max_element(frame.begin() + first, frame.begin() + last);
            float v = std::clamp(energy + it.gain / 80, 0.f, 1.f);
            int level = int(235 * v * v * v);
            d->AddRectFilled({p.x + j, p.y + h * (bins - k - 1) / bins},
                             {p.x + std::min(w, j + step), p.y + h * (bins - k) / bins},
                             IM_COL32(13 + level, 11 + level * 3 / 4, 9 + level / 4, 255));
        }
    }
}
void waveStrip(const Clip &it, ImVec2 p, float w, float h) const
{
    auto d = ImGui::GetWindowDrawList();
    float mid = p.y + h * .5f;
    for (int j = 0; j < int(w); ++j)
    {
        float t = j / w;
        float r = amplitude(it, it.reverse ? 1 - t : t, w) * h * .49f;
        if (r > 0)
            d->AddRectFilled({p.x + j, mid - r}, {p.x + j + 1, mid + r}, gold);
    }
}
