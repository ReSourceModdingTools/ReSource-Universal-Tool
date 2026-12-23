#include "formats/audio.hpp"
#include "formats/scratch.hpp"
#include <bit>
#include <fstream>
namespace rsr
{
void test_audio()
{
    auto need = [](bool ok) {
        if (!ok)
            throw Error("audio fixture mismatch");
    };
    auto put = [](Bytes &b, std::size_t p, std::uint64_t value, unsigned n = 4) {
        for (unsigned i = 0; i < n; ++i)
            b.at(p + i) = static_cast<std::uint8_t>(value >> (i * 8));
    };
    AudioClip c;
    c.name = "test.wav";
    c.sample_rate = 8000;
    c.channels = 2;
    c.samples = {-32768, 32767, 0, 1234};
    auto wav = encode_wav(c);
    auto d = decode_wav(wav);
    need(d.samples == c.samples && d.channels == 2 && d.duration() == 2.0 / 8000);
    need(export_audio(c, "audio/test").files[0].path == "audio/test.wav");
    auto reject = [&](const Bytes &b) {
        bool failed = false;
        try
        {
            (void)decode_wav(b);
        }
        catch (const Error &)
        {
            failed = true;
        }
        need(failed);
    };
    auto make = [&](unsigned tag, unsigned bits, const Bytes &data) {
        auto b = wav;
        b.resize(44 + data.size() + (data.size() & 1));
        put(b, 4, b.size() - 8);
        put(b, 20, tag, 2);
        put(b, 22, 1, 2);
        put(b, 28, 8000 * bits / 8);
        put(b, 32, bits / 8, 2);
        put(b, 34, bits, 2);
        put(b, 40, data.size());
        std::copy(data.begin(), data.end(), b.begin() + 44);
        return b;
    };
    need(decode_wav(make(1, 8, {0, 128, 255})).samples == std::vector<std::int16_t>{-32768, 0, 32512});
    need(decode_wav(make(1, 24, {0, 0, 128, 0, 0, 0, 255, 255, 127})).samples ==
         std::vector<std::int16_t>{-32768, 0, 32767});
    Bytes floats(12);
    put(floats, 0, std::bit_cast<std::uint32_t>(-1.f));
    put(floats, 4, std::bit_cast<std::uint32_t>(0.5f));
    put(floats, 8, std::bit_cast<std::uint32_t>(2.f));
    need(decode_wav(make(3, 32, floats)).samples == std::vector<std::int16_t>{-32768, 16384, 32767});
    put(floats, 0, 0x7fc00000);
    reject(make(3, 32, floats));
    reject(make(2, 16, {0, 0}));
    auto short_wav = wav;
    short_wav.pop_back();
    reject(short_wav);
    auto bad = wav;
    put(bad, 32, 1, 2);
    reject(bad);
    const auto dir = new_scratch_folder("rsr-original-audio-fixtures");
    struct Remove
    {
        const fs::path &path;
        ~Remove()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } remove{dir};
    const auto path = dir / "pcm.wav", bankpath = dir / "bank.mbnk";
    {
        auto root = dir / "discovery";
        auto bank = root / "audio" / "ship" / "general.mbnk";
        fs::create_directories(bank.parent_path());
        auto fake = root / "binkawin64.dll";
        {
            std::ofstream file(fake, std::ios::binary);
            file << "unverified codec must never be loaded";
        }
        // With an installed game its own decoder serves the bank; the unverified file beside the bank never does.
        const auto codec = find_audio_codec(bank);
        need(codec.empty() || !fs::equivalent(codec, fake));
        fs::remove(fake);
        fs::remove(bank.parent_path());
        fs::remove(root / "audio");
        fs::remove(root);
    }
    auto write = [](const fs::path &p, const Bytes &b) {
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
        if (!f)
            throw Error("audio fixture write failed");
    };
    try
    {
        write(path, wav);
        auto p = open_audio_package(path);
        need(p.assets.size() == 1 && audio_clip(p, p.assets[0]).samples == c.samples);
        need(export_audio_asset(p, p.assets[0], true).files[0].bytes == wav);
        Bytes bank(280);
        put(bank, 0, 0x43424e4b);
        put(bank, 4, 40);
        put(bank, 0x68, 200, 8);
        put(bank, 0x70, 240, 8);
        put(bank, 0x80, 216, 8);
        put(bank, 0xb0, 1);
        bank[216] = 't';
        bank[217] = 'e';
        bank[218] = 's';
        bank[219] = 't';
        put(bank, 240, 4, 2);
        put(bank, 242, 4, 2);
        bank[244] = 29;
        put(bank, 246, 1, 2);
        write(bankpath, bank);
        auto b = open_audio_package(bankpath);
        need(b.assets.size() == 1 && b.assets[0].name == "test");
        need(export_audio_asset(b, b.assets[0]).files[0].path == "test.event.json");
        bool blocked = false;
        try
        {
            (void)audio_clip(b, b.assets[0]);
        }
        catch (const Error &)
        {
            blocked = true;
        }
        need(blocked);
        // v40 Play action (shared selector walk): group table -> group -> layer -> selector root -> source.
        const std::size_t play = 244, play_bytes = 256;
        bank.assign(play + play_bytes, 0);
        put(bank, 0, 0x43424e4b);
        put(bank, 4, 40);
        put(bank, 0x68, 200, 8);
        put(bank, 0x70, 240, 8);
        put(bank, 0x80, 216, 8);
        put(bank, 0xb0, 1);
        bank[216] = 't';
        bank[217] = 'e';
        bank[218] = 's';
        bank[219] = 't';
        put(bank, 240, play_bytes, 2);
        put(bank, 242, play_bytes, 2);
        bank[play] = 16;
        put(bank, play + 2, play_bytes / 4, 2);
        bank[play + 0x61] = 1;                  // group count
        put(bank, play + 0x72, 0x80 / 4, 2);    // group base
        put(bank, play + 0x74, 0xd8 / 4, 2);    // layer base
        put(bank, play + 0x76, 0x20 / 4, 2);    // selector tree base
        put(bank, play + 0x7a, 0xfc / 4, 2);    // group table (entry 0 -> group base)
        bank[play + 0x80 + 4] = 1;              // group: 1 layer starting at layer base
        put(bank, play + 0xd8, 0);              // layer selector root = tree base
        put(bank, play + 0x20 + 4, 88);         // source node (mode 0) at the tree base
        write(bankpath, bank);
        auto playbank = open_audio_package(bankpath);
        // Opening picks a decoder of the installed game; without one the event is exported as its settings.
        const auto decoder = audio_codec_path();
        set_audio_codec_path({});
        auto report = export_audio_asset(playbank, playbank.assets[0]).files[0].bytes;
        set_audio_codec_path(decoder);
        need(std::string(report.begin(), report.end()).find("\"source_id\":88") != std::string::npos);
        fs::remove(path);
        fs::remove(bankpath);
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove(bankpath, ec);
        throw;
    }
}
}
