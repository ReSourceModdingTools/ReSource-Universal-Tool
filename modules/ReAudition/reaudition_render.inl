// Preview uses the mono WAV analysis stream. Render on a worker, then hand a
// stable PCM buffer to WinMM. The UI reads the device position, not frame time.
struct OutputDevice
{
    HWAVEOUT handle = nullptr;
    WAVEHDR header{};
    std::vector<short> samples;
    float offset = 0;
    ~OutputDevice() { close(); }
    void close()
    {
        if (!handle)
            return;
        waveOutReset(handle);
        waveOutUnprepareHeader(handle, &header, sizeof header);
        waveOutClose(handle);
        handle = nullptr;
        header = {};
    }
    void pause(bool paused)
    {
        if (paused)
            waveOutPause(handle);
        else
            waveOutRestart(handle);
    }
    bool play(const Audio &signal, float from, float to, float pan, float gain = 1.f)
    {
        close();
        int rate = signal.rate;
        int first = std::clamp(int(from * rate), 0, int(signal.pcm.size()));
        int end = std::clamp(int(to * rate), first, int(signal.pcm.size()));
        if (end == first)
            return false;
        offset = float(first) / rate;
        samples.resize(2 * (end - first));
        for (int i = first; i < end; ++i)
        {
            float x = std::clamp(signal.pcm[i] * gain, -1.f, 1.f) * 32767;
            samples[2 * (i - first)] = short(x * std::min(1.f, 1 - pan));
            samples[2 * (i - first) + 1] = short(x * std::min(1.f, 1 + pan));
        }
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM, 2, DWORD(rate), DWORD(rate * 4), 4, 16, 0};
        if (waveOutOpen(&handle, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
        {
            handle = nullptr;
            return false;
        }
        header.lpData = reinterpret_cast<char *>(samples.data());
        header.dwBufferLength = DWORD(samples.size() * 2);
        if (waveOutPrepareHeader(handle, &header, sizeof header) || waveOutWrite(handle, &header, sizeof header))
        {
            close();
            return false;
        }
        return true;
    }
} device;
static float linear(float db)
{
    return std::pow(10.f, db / 20);
}
struct Filter
{
    double b0, b1, b2, a1, a2;
    Filter(Band b, int rate)
    {
        double angle = 6.28318530718 * std::min(.49, double(b.hz) / rate);
        double c = std::cos(angle), alpha = std::sin(angle) / (2 * (b.type == 3 ? double(b.hz) / b.width : b.q));
        double amp = b.type ? 1 : std::pow(10., b.gain / 40.);
        double norm = 1 + alpha / amp;
        a1 = -2 * c / norm;
        a2 = (1 - alpha / amp) / norm;
        b0 = (1 + alpha * amp) / norm;
        b1 = a1;
        b2 = (1 - alpha * amp) / norm;
        if (b.type == 1 || b.type == 2)
        {
            b0 = b2 = (1 + (b.type == 1 ? c : -c)) / (2 * norm);
            b1 = (b.type == 1 ? -2 : 2) * b0;
        }
        else if (b.type == 3)
        {
            b0 = alpha / norm;
            b1 = 0;
            b2 = -b0;
        }
    }
    void apply(std::vector<float> &pcm) const
    {
        double z1 = 0, z2 = 0;
        for (float &x : pcm)
        {
            double y = x * b0 + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            x = float(y);
        }
    }
    float magnitude(float hz, int rate) const
    {
        double t = 6.28318530718 * std::min(.5, double(hz) / rate);
        auto power = [&](double a, double b, double c) {
            double re = b + (a + c) * std::cos(t), im = (a - c) * std::sin(t);
            return std::max(1e-24, re * re + im * im);
        };
        return float(10 * std::log10(power(b0, b1, b2) / power(1, a1, a2)));
    }
};
// Radix-2 FFT on split real/imaginary arrays with a per-size twiddle table, used for linear convolution.
struct Fft
{
    std::vector<double> cosine, sine;
    explicit Fft(size_t n) : cosine(n / 2), sine(n / 2)
    {
        for (size_t k = 0; k < cosine.size(); ++k)
        {
            const double angle = -2 * std::numbers::pi * double(k) / double(n);
            cosine[k] = std::cos(angle);
            sine[k] = std::sin(angle);
        }
    }
    void run(std::vector<double> &re, std::vector<double> &im, bool inverse) const
    {
        const size_t n = re.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
            {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        const double direction = inverse ? -1 : 1;
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const size_t half = len / 2, stride = n / len;
            for (size_t i = 0; i < n; i += len)
                for (size_t k = 0; k < half; ++k)
                {
                    const double wr = cosine[k * stride], wi = direction * sine[k * stride];
                    const size_t a = i + k, b = a + half;
                    const double vr = re[b] * wr - im[b] * wi, vi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - vr;
                    im[b] = im[a] - vi;
                    re[a] += vr;
                    im[a] += vi;
                }
        }
        if (inverse)
            for (size_t i = 0; i < n; ++i)
            {
                re[i] /= double(n);
                im[i] /= double(n);
            }
    }
};
// Causal convolution of x with an impulse response, truncated to x's length (overlap-add).
static void convolve(std::vector<float> &x, const std::vector<float> &ir)
{
    if (x.empty() || ir.empty())
        return;
    const size_t taps = ir.size(), size = std::bit_ceil(2 * taps), hop = size - taps + 1;
    const Fft fft(size);
    std::vector<double> responseRe(size), responseIm(size), re(size), im(size);
    std::copy(ir.begin(), ir.end(), responseRe.begin());
    fft.run(responseRe, responseIm, false);
    std::vector<double> out(x.size());
    for (size_t start = 0; start < x.size(); start += hop)
    {
        const size_t count = std::min(hop, x.size() - start);
        std::fill(re.begin(), re.end(), 0.0);
        std::fill(im.begin(), im.end(), 0.0);
        std::copy_n(x.begin() + std::ptrdiff_t(start), count, re.begin());
        fft.run(re, im, false);
        for (size_t k = 0; k < size; ++k)
        {
            const double r = re[k] * responseRe[k] - im[k] * responseIm[k];
            im[k] = re[k] * responseIm[k] + im[k] * responseRe[k];
            re[k] = r;
        }
        fft.run(re, im, true);
        const size_t end = std::min(size, x.size() - start);
        for (size_t k = 0; k < end; ++k)
            out[start + k] += re[k];
    }
    std::transform(out.begin(), out.end(), x.begin(), [](double v) { return float(v); });
}
static void processEffect(std::vector<float> &x, int rate, const Effect &fx, const std::vector<float> &dry)
{
    if (fx.bypass)
        return;
    auto p = [&](int i) {
        return fx.params[i].value;
    };
    const auto &name = fx.name;
    if (name == "EQ")
    {
        for (auto b : fx.curve().bands)
            Filter(b, rate).apply(x);
    }
    else if (name == "GainBlock")
    {
        float gain = linear(p(0));
        for (float &v : x)
            v *= gain;
    }
    else if (name == "Highpass" || name == "Lowpass" || name == "Bandpass" || name == "LFE Lowpass")
    {
        int type = name == "Highpass" ? 1 : name == "Bandpass" ? 3 : 2;
        Filter filter({p(0), 0, .7071f, type == 3 ? p(1) : 1.f, type}, rate);
        for (int j = 0; j < (name == "LFE Lowpass" ? int(std::round(p(1))) : 1); ++j)
            filter.apply(x);
    }
    else if (name == "Compress" || name == "Gate")
    {
        bool gate = name == "Gate", open = false;
        auto smooth = [&](float ms) {
            return ms > 0 ? std::exp(-1000.f / (rate * ms)) : 0.f;
        };
        float attack = smooth(p(gate ? 4 : 2)), release = smooth(p(gate ? 6 : 3));
        float gain = gate ? p(2) : 0, targetDb = gain;
        int hold = 0, look = gate ? 0 : int(rate * p(6) / 1000);
        for (size_t i = 0; i < x.size(); ++i)
        {
            float key = (fx.side ? dry : x)[std::min(i + look, x.size() - 1)];
            float db = 20 * std::log10(std::max(1e-8f, std::abs(key)));
            open = db >= p(0) + (gate && open ? p(1) : 0);
            float wanted = gate ? p(open ? 3 : 2) : std::max(p(5), -std::max(0.f, db - p(0)) * (1 - 1 / p(1)));
            bool engage = gate ? open : wanted <= targetDb;
            if (engage)
                hold = int(p(gate ? 5 : 4) * rate / 1000);
            if (engage || hold <= 0)
                targetDb = wanted;
            else
                --hold;
            float k = (gate ? targetDb > gain : targetDb < gain) ? attack : release;
            gain = targetDb + k * (gain - targetDb);
            x[i] *= linear(gain);
        }
    }
    else if (name == "Waveshaper")
    {
        for (auto &v : x)
        {
            float a = std::min(1.f, std::abs(v));
            float y = a < p(0) ? std::lerp(linear(p(3)), linear(p(2)), a / p(0))
                               : std::lerp(linear(p(2)), p(1), (a - p(0)) / std::max(.00001f, 1 - p(0)));
            v *= fx.negative ? -y : y;
        }
    }
    else if (name == "Convolver")
    {
        auto ir = Audio::read(fx.impulse);
        if (ir.rate != rate || ir.pcm.empty())
            throw Error("Choose an impulse WAV with the source sample rate");
        convolve(x, ir.pcm);
    }
    else
    {
        std::vector<float> delay(x.size());
        auto reverbInput = name == "Reverb" ? x : std::vector<float>{};
        float damp = 0;
        for (int i = 0; i < int(x.size()); ++i)
        {
            float seconds, feedback, mix;
            if (name == "Delay")
            {
                seconds = p(0) / 1000;
                feedback = p(1);
                mix = p(2);
            }
            else if (name == "Reverb")
            {
                seconds = .037f;
                feedback = std::pow(.001f, seconds / std::max(.001f, p(1)));
                mix = 1;
            }
            else
            {
                bool chorus = name == "Chorus";
                float phase = 6.2831853f * i * (chorus ? p(1) : p(0)) / rate;
                seconds = (chorus ? p(0) * .001f : .005f) * (1 + (chorus ? p(2) : p(1)) * std::sin(phase));
                feedback = chorus ? 0 : p(2);
                mix = .5f;
            }
            int j = i - std::max(1, int(rate * seconds));
            float wet = j < 0 ? 0 : delay[j];
            if (name == "Reverb")
            {
                damp = std::lerp(wet, damp, p(2));
                int start = i - int(rate * p(0));
                delay[i] = (start < 0 ? 0 : reverbInput[start]) + feedback * damp;
                wet = damp;
            }
            else
                delay[i] = x[i] + feedback * wet;
            x[i] += mix * wet;
        }
    }
}
static Audio render(const Audio &input, Clip it, Channel bus, float gain, bool normalize)
{
    Audio result;
    result.rate = input.rate;
    result.channels = 1;
    int rate = input.rate;
    float speed = std::exp2(it.pitch / 12) / it.stretch;
    // Sizes are 64-bit so long selections and many repeats cannot wrap; only addressable memory bounds them.
    const auto n = std::int64_t(std::round(std::max(0.f, (it.end - it.start) / speed) * rate));
    const auto delay = std::max<std::int64_t>(0, std::int64_t(double(it.delay) * rate));
    const auto overlap = std::min(n / 2, std::int64_t(double(it.overlap) * rate));
    const auto stride = std::max<std::int64_t>(1, n - overlap);
    const std::int64_t repeats = std::max(it.loops, 1);
    if (!n || !std::isfinite(speed) || speed <= 0)
        throw Error("Preview requires a nonempty selection");
    const auto maxFrames = std::int64_t(std::min<std::uint64_t>(std::vector<float>().max_size(), INT64_MAX));
    if (repeats - 1 > (maxFrames - delay - n) / stride)
        throw Error("Preview selection exceeds addressable memory");
    std::vector<float> dry(size_t(delay + n + (repeats - 1) * stride));
    float scale = linear(it.gain);
    for (std::int64_t i = 0; i < n; ++i)
    {
        float t = float(i) / rate;
        float fade = std::min({1.f, t / std::max(1.f / rate, it.fadeIn) + float(it.fadeIn == 0),
                               float(n - i) / std::max(1.f, rate * it.fadeOut)});
        double pos = std::round(double(it.start + it.slip) * rate) + (it.reverse ? n - 1 - i : i) * double(speed);
        float sample = 0;
        if (pos >= 0 && pos < input.pcm.size())
        {
            size_t k = size_t(pos);
            sample = std::lerp(input.pcm[k], input.pcm[std::min(k + 1, input.pcm.size() - 1)], float(pos - k));
        }
        sample *= scale * Clip::fadeGain(it.shape, fade);
        for (std::int64_t j = 0; j < repeats; ++j)
        {
            float weight = 1;
            if (j > 0 && i < overlap)
                weight = float(i) / float(overlap);
            if (j + 1 < repeats && i >= stride)
                weight = float(n - i) / float(overlap);
            dry[size_t(delay + i + j * stride)] += sample * weight;
        }
    }
    if (it.highpass > 0)
        Filter({it.highpass, 0, .7071f, 1, 1}, rate).apply(dry);
    if (normalize)
    {
        float maximum = 0;
        for (float x : dry)
            maximum = std::max(maximum, std::abs(x));
        if (maximum > 0)
            for (float &x : dry)
                x /= maximum;
    }
    result.pcm.resize(dry.size());
    if (!bus.mute && !bus.paths.empty())
    {
        // Parallel paths are independent effect chains; render them concurrently and sum in path order
        // so the result is identical to a serial render.
        std::vector<std::vector<float>> wets(bus.paths.size());
        rsr::map::map_parallel_for(wets.size(), {}, [&](size_t k) {
            wets[k] = dry;
            for (auto &fx : bus.paths[k].fx)
                processEffect(wets[k], rate, fx, dry);
        });
        for (size_t k = 0; k < wets.size(); ++k)
        {
            float level = linear(gain + bus.route + bus.paths[k].gain);
            for (size_t i = 0; i < wets[k].size(); ++i)
                result.pcm[i] += wets[k][i] * level;
        }
    }
    for (auto &v : result.pcm)
        v = std::clamp(v, -1.f, 1.f);
    result.analyse();
    return result;
}
struct MixPlan
{
    Channel input, master;
    float gain = 0, masterGain = 0;
    bool routed = false;
    String id;
    float pan() const { return std::clamp(input.pan + (routed ? master.pan : 0.f), -1.f, 1.f); }
    Audio apply(const Audio &source, Clip item, bool norm) const
    {
        auto result = render(source, item, input, gain, norm);
        if (routed)
        {
            auto finalSignal = render(result, Clip{item.name, 0, result.length}, master, masterGain, false);
            finalSignal.routedPcm = std::move(result.pcm);
            finalSignal.routeName = id;
            finalSignal.inputPan = input.pan;
            return finalSignal;
        }
        return result;
    }
};
static MixPlan plan(const String &key, std::map<String, Channel> &layout, std::map<String, float> &gains)
{
    MixPlan result{layout[key], layout[""], gains[key], gains[""], !key.empty(), key};
    if (result.routed && !result.input.solo)
        for (auto &[id, c] : layout)
            if (!id.empty() && c.solo)
                result.input.mute = true;
    return result;
}
MixPlan previewPlan()
{
    std::map<String, float> gains(buses.begin(), buses.end());
    return plan(sourceRoutes[previewClip().file], channels, gains);
}
Audio processed;
std::future<Audio> rendering;
String submitted, readyKey;
unsigned generation = 0;
bool localPreview() const
{
    return !audio.pcm.empty() && (!clips.empty() || (native.decode && eventPreview)) && !buses.empty();
}
void resetStudio()
{
    ++generation;
    native = {};
    eventPreview = playDecoded = false;
    requested = decodedId = SIZE_MAX;
    device.close();
    missingEvent = sheet = curves = mix = lanes = false;
    processed = {};
    submitted.clear();
    readyKey.clear();
    sourceGroups.clear();
    sourcesOpen = true;
    sourceRoutes.clear();
    channels.clear();
    presets.clear();
    favourites.clear();
    sheetEffects.clear();
    presetName.clear();
    savedName.clear();
    profile.clear();
    mappings.clear();
    projectFile.clear();
    recent.clear();
    actions.clear();
    undo.clear();
    normalize = infinite = emitter = shuffle = transitions = false;
    voice.clear();
    formatName.clear();
    transitionTo.clear();
    output.clear();
    message.clear();
    search.clear();
    running = paused = false;
    peak = 0;
    tick = 0;
    serviceLevels.clear();
    std::fill_n(history, 160, 0.f);
    busIndex = clip = selected = actionIndex = band = 0;
}
String previewKey()
{
    const auto &it = previewClip();
    auto route = previewPlan();
    auto &c = route.input;
    String key = std::to_string(generation) + ":" + std::to_string(decodedId) + ":" + serializeChain(c.paths);
    if (route.routed)
        key += serializeChain(route.master.paths);
    for (float v : {it.start,
                    it.end,
                    it.fadeIn,
                    it.fadeOut,
                    it.gain,
                    it.pitch,
                    it.delay,
                    it.overlap,
                    it.slip,
                    it.stretch,
                    it.highpass,
                    float(it.loops),
                    float(it.shape),
                    float(it.reverse),
                    float(normalize),
                    c.route,
                    route.pan(),
                    float(c.mute),
                    route.gain,
                    route.masterGain,
                    route.master.route,
                    float(route.master.mute)})
        key.append(reinterpret_cast<const char *>(&v), sizeof v);
    return key;
}
// Audition level and normalize apply to every preview path: the played range is
// scaled to the level (normalize) or by the level (off), boosts included.
float auditionGain(float from, float to) const
{
    float gain = std::pow(10.f, auditionLevel / 20);
    if (!auditionNormalize)
        return gain;
    int rate = processed.rate, first = std::clamp(int(from * rate), 0, int(processed.pcm.size())),
        end = std::clamp(int(to * rate), first, int(processed.pcm.size()));
    float top = 0;
    for (int i = first; i < end; ++i)
        if (std::isfinite(processed.pcm[i]))
            top = std::max(top, std::fabs(processed.pcm[i]));
    return top > 1e-6f ? gain / top : gain;
}
void startPreview(float from)
{
    if (!localPreview())
        return;
    if (!rendering.valid() && readyKey != previewKey())
        submitted.clear();
    cursor = from;
    running = true;
    paused = false;
    if (readyKey != previewKey())
    {
        device.close();
        return;
    }
    if (!device.play(processed, from, range ? markOut : processed.length, previewPlan().pan(),
                     auditionGain(from, range ? markOut : processed.length)))
    {
        running = false;
        notice = "Cannot play the selection. Check that it is not empty and that a sound output is connected.";
    }
}
float masterLevels[2]{}, routeLevels[2]{};
std::map<String, float> serviceLevels; // Miles worker bus peaks keyed by the service's bus labels
float meterLevel(const String &key, int ch) const
{
    if (auto it = captureLevels.find(key); it != captureLevels.end())
        return it->second[ch];
    if (!device.handle || paused)
    {
        if (localPreview() && !monitoring)
            return 0.f;
        if (key.empty())
            return peak;
        auto it = serviceLevels.find(key);
        return it == serviceLevels.end() ? 0.f : it->second;
    }
    if (key.empty())
        return masterLevels[ch];
    return processed.routeName == key ? routeLevels[ch] : 0.f;
}
void updatePreview()
{
    if (!captureLevels.empty())
        return;
    if (rendering.valid() && rendering.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto result = rendering.get();
            if (localPreview() && submitted == previewKey())
            {
                processed = std::move(result);
                readyKey = submitted;
                if (running && !paused)
                    startPreview(cursor < processed.length ? cursor : 0);
            }
        }
        catch (const std::exception &e)
        {
            if (localPreview() && submitted == previewKey())
            {
                notice = e.what();
                stop();
            }
        }
    }
    if (!localPreview())
        return;
    if (!rendering.valid())
    {
        auto key = previewKey();
        if (key != submitted && key == readyKey)
            submitted = key;
        if (key != submitted)
        {
            submitted = key;
            rendering = std::async(std::launch::async, &MixPlan::apply, previewPlan(), audio, previewClip(), normalize);
        }
    }
    peak = 0;
    if (!device.handle || paused)
        return;
    MMTIME time{};
    time.wType = TIME_SAMPLES;
    if (!waveOutGetPosition(device.handle, &time, sizeof time))
    {
        float offset = time.wType == TIME_SAMPLES ? float(time.u.sample) / processed.rate
                       : time.wType == TIME_BYTES ? float(time.u.cb) / (4 * processed.rate)
                                                  : time.u.ms * .001f;
        cursor = device.offset + offset;
        int end = std::min(int(processed.pcm.size()), int(cursor * processed.rate));
        int start = std::max({0, int(device.offset * processed.rate), end - processed.rate / 30});
        for (int ch = 0; ch < 2; ++ch)
        {
            masterLevels[ch] = routeLevels[ch] = 0;
            for (int i = start; i < end; ++i)
            {
                size_t sample = 2 * size_t(i - int(device.offset * processed.rate)) + ch;
                if (sample < device.samples.size())
                    masterLevels[ch] = std::max(masterLevels[ch], std::abs(device.samples[sample] / 32768.f));
                if (i < int(processed.routedPcm.size()))
                    routeLevels[ch] =
                        std::max(routeLevels[ch], std::abs(processed.routedPcm[i]) *
                                                      std::min(1.f, 1 + (ch ? 1 : -1) * processed.inputPan));
            }
            peak = std::max(peak, masterLevels[ch]);
        }
    }
    if (device.header.dwFlags & WHDR_DONE)
    {
        device.close();
        running = false;
        if (loop || infinite)
            startPreview(range ? markIn : 0);
    }
}
