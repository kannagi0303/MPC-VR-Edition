// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "DecodedFrameLookahead.h"
#include "VideoRenderer.h"
#include <chrono>
#include <new>

namespace {
constexpr uint64_t MaxVideoBytes = 1024ull * 1024 * 1024;
struct ComThread {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComThread() { if (SUCCEEDED(initialized)) CoUninitialize(); }
};
}

DecodedFrameLookahead::DecodedFrameLookahead(CMpcVideoRenderer& renderer, unsigned durationMs, bool originalColor)
    : m_renderer(renderer), m_lead(int64_t(durationMs) * 10'000), m_originalColor(originalColor)
{
    try {
        m_presenter = std::thread([this] { Present(); });
        if (!m_originalColor) m_prefetcher = std::thread([this] { Prefetch(); });
    } catch (...) {
        Shutdown();
        throw;
    }
}

DecodedFrameLookahead::~DecodedFrameLookahead() { Shutdown(); }

bool DecodedFrameLookahead::Push(IMediaSample* sample, int64_t pts, uint64_t bytes, uint64_t epoch, Ticket ticket,
                                 int64_t cadencePeriod)
{
    std::unique_lock lock(m_lock);
    const auto canPush = [&] {
        if (m_stopping || Epoch() != epoch || (ticket && ticket->Cancelled()) || m_frames.empty()) return true;
        if (!m_originalColor) return m_bytes + bytes <= MaxVideoBytes && pts - m_frames.front().pts <= m_lead;
        // Ordinary color staging retains its single pending sample. For Auto,
        // count the current original exactly once, before or after dequeue.
        return cadencePeriod > 0 && m_frames.front().cadencePeriod > 0 &&
            m_frames.size() < FutureCount + (m_rendering ? 0 : 1) &&
            pts > m_frames.back().pts && pts - m_frames.front().pts <= 2'500'000;
    };
    if (!canPush()) {
        m_changed.wait(lock, canPush);
    }
    if (m_stopping || Epoch() != epoch || (ticket && ticket->Cancelled())) return false;
    m_frames.push_back({sample, pts, bytes, epoch, false, std::move(ticket), cadencePeriod});
    m_bytes += bytes;
    m_changed.notify_all();
    return true;
}

CComPtr<IMediaSample> DecodedFrameLookahead::NextOriginal(uint64_t epoch)
{
    std::lock_guard lock(m_lock);
    if (!m_originalColor || m_stopping || Epoch() != epoch || m_frames.empty()) return {};
    const auto& next = m_frames.front();
    if (next.epoch != epoch || !next.ticket || next.ticket->Cancelled()) return {};
    return next.sample;
}

DecodedFrameLookahead::FutureSamples DecodedFrameLookahead::FutureOriginals(uint64_t epoch, int64_t currentPts)
{
    FutureSamples originals{};
    std::lock_guard lock(m_lock);
    if (!m_originalColor || m_stopping || Epoch() != epoch || m_activePts != currentPts ||
        !m_activeTicket || m_activeTicket->Cancelled()) return originals;
    auto previous = currentPts;
    size_t n = 0;
    for (const auto& f : m_frames) {
        if (n == originals.size() || f.epoch != epoch || f.ticket != m_activeTicket ||
            !f.cadencePeriod || f.pts <= previous || f.pts - currentPts > 2'500'000) break;
        originals[n++] = f.sample;
        previous = f.pts;
    }
    return originals;
}

int64_t DecodedFrameLookahead::CadenceLead(uint64_t epoch, int64_t currentPts)
{
    if (!epoch || !m_originalColor) return 0;
    std::lock_guard lock(m_lock);
    if (m_stopping || Epoch() != epoch || m_activePts != currentPts ||
        !m_activeTicket || m_activeTicket->Cancelled()) return 0;
    // Reserve space inside the Completed lead rather than delaying playback.
    // Actual PTS replace estimated durations as decoded samples arrive.
    int64_t tail = currentPts;
    int64_t remaining = FutureCount;
    for (const auto& f : m_frames) {
        if (!remaining || f.ticket != m_activeTicket || !f.cadencePeriod ||
            f.pts <= tail || f.pts - currentPts > 2'500'000) break;
        tail = f.pts;
        --remaining;
    }
    return (std::min)(int64_t{2'500'000}, tail - currentPts + (m_draining ? 0 : remaining * m_activePeriod));
}

bool DecodedFrameLookahead::Idle()
{
    std::lock_guard lock(m_lock);
    return m_frames.empty() && !m_rendering;
}

void DecodedFrameLookahead::Drain()
{
    std::unique_lock lock(m_lock);
    const auto epoch = Epoch();
    ++m_draining;
    m_changed.notify_all();
    m_changed.wait(lock, [&] {
        return m_stopping || Epoch() != epoch || (m_frames.empty() && !m_rendering);
    });
    --m_draining;
}

void DecodedFrameLookahead::Cancel()
{
    if (m_originalColor) {
        // Fixed capacity permits allocation-free cancellation.
        // Release the decoder lease after publishing the new epoch and
        // after releasing the queue mutex, including Stop/Flush paths.
        std::array<Frame, FutureCount + 1> retired{};
        {
            std::lock_guard lock(m_lock);
            ++m_epoch;
            size_t n = 0;
            while (!m_frames.empty()) {
                retired[n++] = std::move(m_frames.front());
                m_frames.pop_front();
            }
            m_bytes = 0;
        }
        m_changed.notify_all();
        return;
    }
    std::deque<Frame> retired;
    {
        std::lock_guard lock(m_lock);
        ++m_epoch;
        // Release decoder-owned sample/texture COM references *outside* the
        // queue mutex. Destructors can wait for device/allocator work; holding
        // m_lock would stop other waiting threads from observing cancellation.
        retired.swap(m_frames);
        m_bytes = 0;
    }
    m_changed.notify_all();
    if (!retired.empty()) {
        retired.clear();
    }
}

void DecodedFrameLookahead::Shutdown()
{
    {
        std::lock_guard lock(m_lock);
        m_stopping = true;
    }
    Cancel();
    if (m_prefetcher.joinable()) {
        m_renderer.m_switchTrace.Mark("prefetch.join");
        m_prefetcher.join();
        m_renderer.m_switchTrace.Mark("prefetch.join.done");
    }
    if (m_presenter.joinable()) {
        m_renderer.m_switchTrace.Mark("lookahead.join");
        m_presenter.join();
        m_renderer.m_switchTrace.Mark("lookahead.join.done");
    }
}

void DecodedFrameLookahead::Present()
{
    const ComThread com;
    for (;;) {
        Frame frame{};
        {
            std::unique_lock lock(m_lock);
            m_changed.wait(lock, [&] { return m_stopping || !m_frames.empty(); });
            if (m_stopping) return;
            if (m_originalColor && m_frames.front().cadencePeriod > 0 && !m_draining) {
                // Wake on three future originals. A fourth can arrive opportunistically.
                // Never require the next decoder buffer to exist. Even a
                // single-buffer allocator can progress on the timeout. No
                // renderer or graph lock is held while allowing a short fill.
                const auto epoch = Epoch();
                m_changed.wait_for(lock, std::chrono::milliseconds(2), [&] {
                    return m_stopping || m_draining || Epoch() != epoch || m_frames.size() > PreferredFutureCount;
                });
                if (m_stopping) return;
                if (Epoch() != epoch || m_frames.empty()) continue;
            }
            frame = std::move(m_frames.front());
            m_frames.pop_front();
            m_bytes -= frame.bytes;
            m_rendering = true;
            if (frame.cadencePeriod > 0) {
                m_activePts = frame.pts;
                m_activePeriod = frame.cadencePeriod;
                m_activeTicket = frame.ticket;
            }
            m_changed.notify_all();
        }
        // Both modes share ownership and cancellation, but color originals
        // MUST go through ordinary Completed admission, never a second clock.
        HRESULT hr;
        if (m_originalColor) {
            try {
                hr = m_renderer.ReceiveLookaheadOriginal(frame.sample, frame.epoch, frame.ticket);
            } catch (const std::bad_alloc&) {
                hr = E_OUTOFMEMORY;
            } catch (...) {
                hr = E_FAIL;
            }
        } else hr = m_renderer.ReceiveScheduled(frame.sample, frame.epoch, frame.ticket);
        if (FAILED(hr) && Epoch() == frame.epoch) m_renderer.ReportLookaheadError(hr, frame.epoch);
        {
            std::lock_guard lock(m_lock);
            m_rendering = false;
            m_activePts = -1;
            m_activePeriod = 0;
            m_activeTicket.reset();
            m_changed.notify_all();
        }
    }
}

void DecodedFrameLookahead::Prefetch()
{
    const ComThread com;
    for (;;) {
        Frame frame{};
        {
            std::unique_lock lock(m_lock);
            auto next = [&] {
                return std::find_if(m_frames.begin(), m_frames.end(), [](const Frame& f) { return !f.depthSubmitted; });
            };
            m_changed.wait(lock, [&] { return m_stopping || next() != m_frames.end(); });
            if (m_stopping) return;
            frame = *next();
        }
        const bool done = m_renderer.PrefetchDepth(frame.sample, frame.pts, frame.epoch);
        std::unique_lock lock(m_lock);
        if (done) {
            const auto frameIt = std::find_if(m_frames.begin(), m_frames.end(), [&](const Frame& candidate) {
                return candidate.sample.p == frame.sample.p;
            });
            if (frameIt != m_frames.end()) frameIt->depthSubmitted = true;
        } else {
            m_changed.wait_for(lock, std::chrono::milliseconds(2));
        }
    }
}
