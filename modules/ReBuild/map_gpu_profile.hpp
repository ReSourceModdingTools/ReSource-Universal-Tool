#pragma once
// RSR_GPU_PROFILE=1: per-pass D3D11 timestamp queries plus CPU submission time between the same marks.
// A frame is opened by frame(); mark(label) starts a segment that ends at the next mark (or the next frame()).
// Results are read back a few frames late (no stall) and summarised to the load trace (RUT_LOADTIME_LOG) and
// stderr every RSR_GPU_PROFILE_FRAMES (default 120) frames; frames over 16 ms log their three largest segments.
#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <d3d11.h>
#include <wrl/client.h>
#include "foundation/load_trace.hpp"
#include "foundation/runtime_settings.hpp"

namespace rsr::map_profile
{
// Background writer for profiler reports: formatting and load-trace file I/O (one fopen per line) stay off the frame.
struct ReportQueue
{
    std::mutex m;
    std::condition_variable wake, idle;
    std::deque<std::function<void()>> jobs;
    bool stop = false, running = false;
    std::thread worker;
    void push(std::function<void()> job)
    {
        std::lock_guard lock(m);
        if (!worker.joinable())
            worker = std::thread([this] { run(); });
        jobs.push_back(std::move(job));
        wake.notify_one();
    }
    void run()
    {
        std::unique_lock lock(m);
        for (;;)
        {
            wake.wait(lock, [&] { return stop || !jobs.empty(); });
            if (jobs.empty())
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            running = true;
            lock.unlock();
            job();
            lock.lock();
            running = false;
            if (jobs.empty())
                idle.notify_all();
        }
    }
    void flush()
    {
        std::unique_lock lock(m);
        idle.wait(lock, [&] { return jobs.empty() && !running; });
    }
    ~ReportQueue()
    {
        {
            std::lock_guard lock(m);
            stop = true;
        }
        wake.notify_all();
        if (worker.joinable())
            worker.join();
    }
};
inline ReportQueue &reports()
{
    static ReportQueue queue;
    return queue;
}
struct GpuProfiler
{
    struct Mark
    {
        std::string label;
        Microsoft::WRL::ComPtr<ID3D11Query> query;
        double cpu{};
    };
    struct Frame
    {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
        std::vector<Mark> marks;
        std::string note;
        bool open{}, pending{};
        std::uint64_t seq{}, gen{};
    };
    struct Stat
    {
        std::string label;
        double gpu{}, cpu{}, gpu_max{}, cpu_max{};
        unsigned n{};
    };
    bool enabled = [] {
        const char *v = rsr::env_setting("RSR_GPU_PROFILE");
        return v && v[0] && v[0] != '0';
    }();
    unsigned window = [] {
        const char *v = rsr::env_setting("RSR_GPU_PROFILE_FRAMES");
        return v && std::atoi(v) > 0 ? unsigned(std::atoi(v)) : 120u;
    }();
    // Ring of in-flight frames, grown on demand (never spin on GetData): a frame is read back once its disjoint query
    // is ready; reset() bumps the generation so frames recorded before it never reach the statistics.
    std::vector<Frame> frames = std::vector<Frame>(6);
    std::size_t current = 0;
    std::uint64_t seq = 0, generation = 0;
    std::vector<Stat> stats;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Query>> pool;
    struct Segment
    {
        double key, g, c;
        std::size_t mark;
    };
    std::vector<Segment> segments;
    std::vector<double> totals_gpu, totals_cpu;
    unsigned spikes_logged = 0;
    std::string note;
    bool serialize = [] {
        const char *v = rsr::env_setting("RSR_GPU_PROFILE");
        return v && v[0] == '2';
    }();
    Microsoft::WRL::ComPtr<ID3D11Query> drain;
    const std::chrono::steady_clock::time_point origin = std::chrono::steady_clock::now();
    double now() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - origin).count();
    }
    Microsoft::WRL::ComPtr<ID3D11Query> take(ID3D11Device *device, D3D11_QUERY kind)
    {
        if (kind == D3D11_QUERY_TIMESTAMP && !pool.empty())
        {
            auto q = std::move(pool.back());
            pool.pop_back();
            return q;
        }
        D3D11_QUERY_DESC d{kind, 0};
        Microsoft::WRL::ComPtr<ID3D11Query> q;
        if (FAILED(device->CreateQuery(&d, &q)))
            q.Reset();
        return q;
    }
    void mark(ID3D11DeviceContext *context, const char *tag, const char *label)
    {
        if (!enabled)
            return;
        auto &f = frames[current];
        if (!f.open)
            return;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        // RSR_GPU_PROFILE=2: drain the GPU at every mark so each segment's GPU time is its own (timestamps are
        // otherwise
        // taken when the command front end reaches them, attributing a pass's tail to later segments). Slows the frame.
        if (serialize)
        {
            if (!drain)
                drain = take(device.Get(), D3D11_QUERY_EVENT);
            if (drain)
            {
                context->End(drain.Get());
                BOOL done = FALSE;
                while (context->GetData(drain.Get(), &done, sizeof done, 0) == S_FALSE || !done)
                {
                }
            }
        }
        auto q = take(device.Get(), D3D11_QUERY_TIMESTAMP);
        if (!q)
            return;
        context->End(q.Get());
        f.marks.push_back({std::string(tag ? tag : "") + label, std::move(q), now()});
    }
    // Closes the open frame without opening the next: call right after a frame's last GPU work so the idle gap until
    // the next frame() (fence wait, next frame's CPU preamble, deferred driver flush) is not reported as GPU time.
    void close(ID3D11DeviceContext *context)
    {
        if (!enabled)
            return;
        if (auto &f = frames[current]; f.open)
        {
            mark(context, "", "end");
            context->End(f.disjoint.Get());
            f.open = false;
            f.pending = true;
            f.note = std::move(note);
            note.clear();
        }
    }
    // Closes the open frame (if still open) and opens the next one.
    void frame(ID3D11DeviceContext *context)
    {
        if (!enabled)
            return;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        close(context);
        poll(context, false);
        std::size_t slot = frames.size();
        for (std::size_t i = 0; i < frames.size(); ++i)
            if (!frames[i].open && !frames[i].pending)
            {
                slot = i;
                break;
            }
        if (slot == frames.size())
        {
            if (frames.size() < 64)
                frames.emplace_back();
            else
            {
                poll(context, true);
                slot = oldest();
            }
        }
        current = slot;
        auto &f = frames[current];
        if (!f.disjoint)
            f.disjoint = take(device.Get(), D3D11_QUERY_TIMESTAMP_DISJOINT);
        if (!f.disjoint)
            return;
        f.seq = ++seq;
        f.gen = generation;
        context->Begin(f.disjoint.Get());
        f.open = true;
        mark(context, "", "frame");
    }
    std::size_t oldest() const
    {
        std::size_t best = frames.size();
        for (std::size_t i = 0; i < frames.size(); ++i)
            if (frames[i].pending && (best == frames.size() || frames[i].seq < frames[best].seq))
                best = i;
        return best;
    }
    // Reads back finished frames oldest first. Non-blocking (DONOTFLUSH, stops at the first unfinished frame) unless
    // block.
    void poll(ID3D11DeviceContext *context, bool block)
    {
        for (std::size_t i = oldest(); i < frames.size(); i = oldest())
            if (!resolve(context, frames[i], block))
                break;
    }
    bool resolve(ID3D11DeviceContext *context, Frame &f, bool block = true)
    {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        const UINT flags = block ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH;
        for (;;)
        {
            const auto r = context->GetData(f.disjoint.Get(), &dj, sizeof dj, flags);
            if (r == S_OK)
                break;
            if (r != S_FALSE || !block)
            {
                if (r == S_FALSE)
                    return false;
                dj.Disjoint = TRUE;
                break;
            }
        }
        std::vector<UINT64> t(f.marks.size());
        bool ok = !dj.Disjoint && dj.Frequency && f.gen == generation;
        for (std::size_t i = 0; i < f.marks.size() && ok; ++i)
            for (;;)
            {
                const auto r = context->GetData(f.marks[i].query.Get(), &t[i], sizeof(UINT64), flags);
                if (r == S_OK)
                    break;
                if (r == S_FALSE && !block)
                    return false;
                if (r != S_FALSE)
                {
                    ok = false;
                    break;
                }
            }
        f.pending = false;
        if (ok && f.marks.size() >= 2)
        {
            segments.clear();
            for (std::size_t i = 0; i + 1 < f.marks.size(); ++i)
            {
                const double g = double(t[i + 1] - t[i]) * 1000. / double(dj.Frequency),
                             c = f.marks[i + 1].cpu - f.marks[i].cpu;
                auto it = std::find_if(stats.begin(), stats.end(),
                                       [&](const Stat &s) { return s.label == f.marks[i].label; });
                if (it == stats.end())
                {
                    stats.push_back({f.marks[i].label});
                    it = stats.end() - 1;
                }
                it->gpu += g;
                it->cpu += c;
                it->gpu_max = std::max(it->gpu_max, g);
                it->cpu_max = std::max(it->cpu_max, c);
                ++it->n;
                segments.push_back({std::max(g, c), g, c, i});
            }
            const double gpu = double(t.back() - t.front()) * 1000. / double(dj.Frequency),
                         cpu = f.marks.back().cpu - f.marks.front().cpu;
            totals_gpu.push_back(gpu);
            totals_cpu.push_back(cpu);
            static const double spike_ms = [] {
                const char *v = rsr::env_setting("RSR_GPU_SPIKE_MS");
                return v ? std::atof(v) : 16.;
            }();
            if ((gpu > spike_ms || cpu > spike_ms) && spikes_logged < 64)
            {
                ++spikes_logged;
                std::partial_sort(segments.begin(), segments.begin() + std::min<std::size_t>(4, segments.size()),
                                  segments.end(), [](const auto &x, const auto &y) { return x.key > y.key; });
                struct Top
                {
                    std::string label;
                    double g, c;
                };
                std::vector<Top> top;
                for (std::size_t i = 0; i < segments.size() && i < 4; ++i)
                    top.push_back({f.marks[segments[i].mark].label, segments[i].g, segments[i].c});
                reports().push([gpu, cpu, top = std::move(top), note = f.note] {
                    std::string line =
                        "gpuprof spike: gpu " + std::to_string(gpu) + " cpu " + std::to_string(cpu) + " |";
                    for (const auto &x : top)
                        line += " " + x.label + " g" + std::to_string(int(x.g * 100) / 100.) + " c" +
                                std::to_string(int(x.c * 100) / 100.) + ";";
                    if (!note.empty())
                        line += " | " + note;
                    rsr::load_trace(line);
                });
            }
            if (totals_gpu.size() >= window)
                report(f.note);
        }
        for (auto &m : f.marks)
            pool.push_back(std::move(m.query));
        f.marks.clear();
        return true;
    }
    // Hands the window's raw numbers to the report worker: no sorting, formatting or file I/O on the render thread.
    void report(const std::string &last_note)
    {
        reports().push([stats = std::move(stats), tg = std::move(totals_gpu), tc = std::move(totals_cpu), last_note] {
            auto med = [](std::vector<double> v) {
                std::sort(v.begin(), v.end());
                return v.empty() ? 0. : v[v.size() / 2];
            };
            auto mx = [](const std::vector<double> &v) {
                return v.empty() ? 0. : *std::max_element(v.begin(), v.end());
            };
            const auto n = double(tg.size());
            double sg = 0, sc = 0;
            for (double v : tg)
                sg += v;
            for (double v : tc)
                sc += v;
            char line[512];
            std::string out;
            std::snprintf(
                line, sizeof line,
                "gpuprof: %u frames | frame gpu avg %.2f med %.2f max %.2f | cpu(submit, between marks) avg %.2f med "
                "%.2f max %.2f | %s",
                unsigned(n), sg / n, med(tg), mx(tg), sc / n, med(tc), mx(tc), last_note.c_str());
            rsr::load_trace(line);
            out += line;
            out += '\n';
            for (const auto &s : stats)
            {
                if (!s.n)
                    continue;
                std::snprintf(line, sizeof line,
                              "gpuprof:   %-28s gpu avg %6.3f max %6.2f | cpu avg %6.3f max %6.2f | x%.2f/frame",
                              s.label.c_str(), s.gpu / n, s.gpu_max, s.cpu / n, s.cpu_max, s.n / n);
                rsr::load_trace(line);
                out += line;
                out += '\n';
            }
            std::fputs(out.c_str(), stderr);
        });
        stats.clear();
        totals_gpu.clear();
        totals_cpu.clear();
        totals_gpu.reserve(window);
        totals_cpu.reserve(window);
    }
    // Waits until every queued report has been written (call after measuring, before printing results).
    void flush_reports() { reports().flush(); }
    void reset()
    {
        stats.clear();
        totals_gpu.clear();
        totals_cpu.clear();
        spikes_logged = 0;
        ++generation;
    }
};
// Whole-frame GPU span for benchmarks: one disjoint + two timestamps per frame in a 16-slot ring, read back with
// DONOTFLUSH several frames later; never waits during measured frames (a slot still pending when reused is counted
// as dropped). The span runs from the first to the last GPU command of the frame, so it includes bubbles where the
// GPU waited for CPU submission inside the frame: it is an upper bound on GPU busy, equal to it when GPU-bound.
struct GpuFrameTimer
{
    struct Slot
    {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint, begin, end;
        bool pending{};
        unsigned frame{};
    };
    std::array<Slot, 16> slots;
    unsigned next = 0, dropped = 0;
    bool ok = false, open = false;
    std::vector<std::pair<unsigned, double>> samples;
    bool init(ID3D11Device *device)
    {
        ok = true;
        for (auto &s : slots)
        {
            D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, t{D3D11_QUERY_TIMESTAMP, 0};
            ok = ok && SUCCEEDED(device->CreateQuery(&d, &s.disjoint)) &&
                 SUCCEEDED(device->CreateQuery(&t, &s.begin)) && SUCCEEDED(device->CreateQuery(&t, &s.end));
        }
        return ok;
    }
    void begin(ID3D11DeviceContext *context, unsigned frame)
    {
        if (!ok)
            return;
        poll(context);
        auto &s = slots[next];
        if (s.pending)
        {
            ++dropped;
            s.pending = false;
        }
        s.frame = frame;
        context->Begin(s.disjoint.Get());
        context->End(s.begin.Get());
        open = true;
    }
    void end(ID3D11DeviceContext *context)
    {
        if (!ok || !open)
            return;
        auto &s = slots[next];
        context->End(s.end.Get());
        context->End(s.disjoint.Get());
        s.pending = true;
        open = false;
        next = (next + 1) % unsigned(slots.size());
    }
    // Oldest first; stops at the first frame the GPU has not finished (frames complete in submission order).
    bool poll(ID3D11DeviceContext *context, UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH)
    {
        for (unsigned k = 0; k < slots.size(); ++k)
        {
            auto &s = slots[(next + k) % slots.size()];
            if (!s.pending)
                continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
            UINT64 a = 0, b = 0;
            const auto r = context->GetData(s.disjoint.Get(), &dj, sizeof dj, flags);
            if (r == S_FALSE)
                return false;
            if (r == S_OK && context->GetData(s.begin.Get(), &a, sizeof a, flags) == S_OK &&
                context->GetData(s.end.Get(), &b, sizeof b, flags) == S_OK && !dj.Disjoint && dj.Frequency && b >= a)
                samples.push_back({s.frame, double(b - a) * 1000. / double(dj.Frequency)});
            s.pending = false;
        }
        return true;
    }
    // After the measured frames only: wait for the remaining readbacks. poll() returns
    // false only while a query is still pending (S_FALSE); a removed device returns an
    // error from GetData and ends the wait, so no wall-clock cap is needed.
    void finish(ID3D11DeviceContext *context)
    {
        context->Flush();
        while (!poll(context, 0))
            SwitchToThread();
    }
};
inline GpuProfiler &profiler()
{
    static GpuProfiler p;
    return p;
}
}
